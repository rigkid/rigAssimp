#include "AssimpIO.h"

#include "CAssetRef.h"
#include "CMesh.h"
#include "CRelationship.h"
#include "CTransform.h"
#include "rig/create.h"

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace rigkit {
namespace assimp {
namespace {

glm::vec4 diffuseColor(const aiMaterial* mat) {
	if (!mat) {
		return {1.f, 1.f, 1.f, 1.f};
	}
	aiColor4D c(1.f, 1.f, 1.f, 1.f);
	if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, c) != AI_SUCCESS) {
		return {1.f, 1.f, 1.f, 1.f};
	}
	return {c.r, c.g, c.b, c.a};
}

bool writeBytes(const std::filesystem::path& path, const void* data, size_t bytes) {
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream out(path, std::ios::binary);
	if (!out) {
		return false;
	}
	out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(bytes));
	return static_cast<bool>(out);
}

bool writeTgaRgba(const std::filesystem::path& path, int w, int h, const aiTexel* texels) {
	if (w <= 0 || h <= 0 || !texels) {
		return false;
	}
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream out(path, std::ios::binary);
	if (!out) {
		return false;
	}
	unsigned char hdr[18] = {};
	hdr[2] = 2; // uncompressed true-color
	hdr[12] = static_cast<unsigned char>(w & 0xff);
	hdr[13] = static_cast<unsigned char>((w >> 8) & 0xff);
	hdr[14] = static_cast<unsigned char>(h & 0xff);
	hdr[15] = static_cast<unsigned char>((h >> 8) & 0xff);
	hdr[16] = 32;
	hdr[17] = 0x28; // origin top-left, 8-bit alpha
	out.write(reinterpret_cast<const char*>(hdr), 18);
	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	for (size_t i = 0; i < n; ++i) {
		const aiTexel& t = texels[i];
		const unsigned char bgra[4] = {t.b, t.g, t.r, t.a};
		out.write(reinterpret_cast<const char*>(bgra), 4);
	}
	return static_cast<bool>(out);
}

std::string extractEmbedded(const aiScene* scene, const std::filesystem::path& modelFile,
							const std::string& raw) {
	if (!scene || raw.empty() || raw.front() != '*') {
		return {};
	}
	char* end = nullptr;
	const long idx = std::strtol(raw.c_str() + 1, &end, 10);
	if (end == raw.c_str() + 1 || idx < 0 || static_cast<unsigned>(idx) >= scene->mNumTextures) {
		return {};
	}
	const aiTexture* tex = scene->mTextures[idx];
	if (!tex) {
		return {};
	}

	std::string ext = "tga";
	if (tex->mHeight == 0 && tex->achFormatHint[0] != '\0') {
		ext.clear();
		for (int i = 0; i < 8 && tex->achFormatHint[i] != '\0'; ++i) {
			ext.push_back(
				static_cast<char>(std::tolower(static_cast<unsigned char>(tex->achFormatHint[i]))));
		}
		if (ext.empty()) {
			ext = "bin";
		}
	}
	const std::filesystem::path outPath =
		modelFile.parent_path() / ".rigkit-assimp" / ("emb-" + std::to_string(idx) + "." + ext);
	if (std::filesystem::exists(outPath)) {
		return outPath.lexically_normal().string();
	}
	bool ok = false;
	if (tex->mHeight == 0) {
		ok = writeBytes(outPath, tex->pcData, static_cast<size_t>(tex->mWidth));
	} else {
		ok = writeTgaRgba(outPath, static_cast<int>(tex->mWidth), static_cast<int>(tex->mHeight),
						  tex->pcData);
	}
	if (!ok) {
		return {};
	}
	return outPath.lexically_normal().string();
}

std::string resolveTexturePath(const aiScene* scene, const std::filesystem::path& file,
							   const aiString& tex) {
	const std::string raw = tex.C_Str();
	if (raw.empty()) {
		return {};
	}
	if (raw.front() == '*') {
		return extractEmbedded(scene, file, raw);
	}
	std::filesystem::path image(raw);
	if (image.is_relative()) {
		image = file.parent_path() / image;
	}
	return image.lexically_normal().string();
}

bool tryTexture(const aiScene* scene, const aiMaterial* mat, const std::filesystem::path& file,
				aiTextureType type, std::string& outPath) {
	aiString tex;
	if (!mat || mat->GetTexture(type, 0, &tex) != AI_SUCCESS || tex.length == 0) {
		return false;
	}
	outPath = resolveTexturePath(scene, file, tex);
	return !outPath.empty();
}

void readMaterial(const aiScene* scene, const aiMaterial* mat, const std::filesystem::path& file,
				  MaterialFile& out) {
	out = {};
	if (!mat) {
		return;
	}
	bool gotAlbedo = false;
#ifdef AI_MATKEY_BASE_COLOR
	aiColor4D base(1.f, 1.f, 1.f, 1.f);
	if (mat->Get(AI_MATKEY_BASE_COLOR, base) == AI_SUCCESS) {
		out.material.albedoR = base.r;
		out.material.albedoG = base.g;
		out.material.albedoB = base.b;
		out.material.alpha = base.a;
		out.present = true;
		gotAlbedo = true;
	}
#endif
	if (!gotAlbedo) {
		aiColor4D diffuse(1.f, 1.f, 1.f, 1.f);
		if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
			out.material.albedoR = diffuse.r;
			out.material.albedoG = diffuse.g;
			out.material.albedoB = diffuse.b;
			out.material.alpha = diffuse.a;
			out.present = true;
		}
	}
#ifdef AI_MATKEY_METALLIC_FACTOR
	float metal = 0.f;
	if (mat->Get(AI_MATKEY_METALLIC_FACTOR, metal) == AI_SUCCESS) {
		out.material.metallic = metal;
		out.present = true;
	}
#endif
#ifdef AI_MATKEY_ROUGHNESS_FACTOR
	float rough = 1.f;
	if (mat->Get(AI_MATKEY_ROUGHNESS_FACTOR, rough) == AI_SUCCESS) {
		out.material.roughness = rough;
		out.present = true;
	}
#endif
	aiColor3D emissive(0.f, 0.f, 0.f);
	if (mat->Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS &&
		(emissive.r > 1e-4f || emissive.g > 1e-4f || emissive.b > 1e-4f)) {
		out.material.emissiveR = emissive.r;
		out.material.emissiveG = emissive.g;
		out.material.emissiveB = emissive.b;
		out.present = true;
	}

	float opacity = 1.f;
	if (mat->Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS && opacity < 0.999f) {
		out.material.alpha = opacity;
		out.material.alphaMode = rigkit::ecs::CRenderMaterial::AlphaMode::Blend;
		out.present = true;
	}
#ifdef AI_MATKEY_GLTF_ALPHAMODE
	aiString alphaMode;
	if (mat->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS) {
		const std::string mode = alphaMode.C_Str();
		if (mode == "MASK") {
			out.material.alphaMode = rigkit::ecs::CRenderMaterial::AlphaMode::Mask;
			out.present = true;
		} else if (mode == "BLEND") {
			out.material.alphaMode = rigkit::ecs::CRenderMaterial::AlphaMode::Blend;
			out.present = true;
		}
	}
#endif
#ifdef AI_MATKEY_GLTF_ALPHACUTOFF
	float cutoff = 0.5f;
	if (mat->Get(AI_MATKEY_GLTF_ALPHACUTOFF, cutoff) == AI_SUCCESS) {
		out.material.alphaCutoff = cutoff;
		out.present = true;
	}
#endif
	int twoSided = 0;
	if (mat->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS && twoSided != 0) {
		out.material.doubleSided = true;
		out.present = true;
	}

	if (tryTexture(scene, mat, file, aiTextureType_BASE_COLOR, out.albedoPath) ||
		tryTexture(scene, mat, file, aiTextureType_DIFFUSE, out.albedoPath)) {
		out.present = true;
	}
	if (tryTexture(scene, mat, file, aiTextureType_NORMALS, out.normalPath) ||
		tryTexture(scene, mat, file, aiTextureType_HEIGHT, out.normalPath)) {
		out.present = true;
	}
	if (tryTexture(scene, mat, file, aiTextureType_METALNESS, out.metallicRoughnessPath) ||
#ifdef aiTextureType_DIFFUSE_ROUGHNESS
		tryTexture(scene, mat, file, aiTextureType_DIFFUSE_ROUGHNESS, out.metallicRoughnessPath) ||
#endif
		tryTexture(scene, mat, file, aiTextureType_UNKNOWN, out.metallicRoughnessPath)) {
		out.present = true;
	}
	if (tryTexture(scene, mat, file, aiTextureType_LIGHTMAP, out.occlusionPath)
#ifdef aiTextureType_AMBIENT_OCCLUSION
		|| tryTexture(scene, mat, file, aiTextureType_AMBIENT_OCCLUSION, out.occlusionPath)
#endif
	) {
		out.present = true;
	}
	if (tryTexture(scene, mat, file, aiTextureType_EMISSIVE, out.emissivePath)) {
		out.present = true;
	}
}

void appendMeshPart(const aiMesh* mesh, const aiMaterial* mat, const aiScene* scene,
					const std::filesystem::path& filePath, MeshPart& part, bool& anyUv,
					bool& anyColor, bool& anyNormal, bool& anyTangent) {
	part = {};
	part.mesh.mode = rigkit::ecs::CMesh::Mode::Triangles;
	readMaterial(scene, mat, filePath, part.material);
	const glm::vec4 faceCol = diffuseColor(mat);
	aiColor4D probe(1.f, 1.f, 1.f, 1.f);
	if (mat && mat->Get(AI_MATKEY_COLOR_DIFFUSE, probe) == AI_SUCCESS) {
		anyColor = true;
	}

	const bool hasUv = mesh->HasTextureCoords(0);
	const bool hasN = mesh->HasNormals();
	const bool hasT = mesh->HasTangentsAndBitangents();

	for (unsigned fi = 0; fi < mesh->mNumFaces; ++fi) {
		const aiFace& face = mesh->mFaces[fi];
		if (face.mNumIndices != 3) {
			continue;
		}
		part.mesh.faceColors.push_back(faceCol);
		for (unsigned v = 0; v < 3; ++v) {
			const unsigned idx = face.mIndices[v];
			if (idx >= mesh->mNumVertices) {
				continue;
			}
			const aiVector3D& p = mesh->mVertices[idx];
			part.mesh.positions.push_back({p.x, p.y, p.z});
			if (hasUv) {
				const aiVector3D& uv = mesh->mTextureCoords[0][idx];
				part.mesh.texcoords.push_back({uv.x, uv.y});
				anyUv = true;
			} else {
				part.mesh.texcoords.push_back({0.f, 0.f});
			}
			if (hasN) {
				const aiVector3D& n = mesh->mNormals[idx];
				part.mesh.normals.push_back({n.x, n.y, n.z});
				anyNormal = true;
			} else {
				part.mesh.normals.push_back({0.f, 1.f, 0.f});
			}
			if (hasT) {
				const aiVector3D& t = mesh->mTangents[idx];
				const aiVector3D& b = mesh->mBitangents[idx];
				const aiVector3D& n = hasN ? mesh->mNormals[idx] : aiVector3D(0.f, 1.f, 0.f);
				const glm::vec3 nn{n.x, n.y, n.z};
				const glm::vec3 tt{t.x, t.y, t.z};
				const glm::vec3 bb{b.x, b.y, b.z};
				const float hand = glm::dot(glm::cross(nn, tt), bb) < 0.f ? -1.f : 1.f;
				part.mesh.tangents.push_back({t.x, t.y, t.z, hand});
				anyTangent = true;
			} else {
				part.mesh.tangents.push_back({1.f, 0.f, 0.f, 1.f});
			}
		}
	}

	if (!anyUv) {
		part.mesh.texcoords.clear();
	}
	if (!anyNormal) {
		part.mesh.normals.clear();
	}
	if (!anyTangent) {
		part.mesh.tangents.clear();
	}
	if (!anyColor) {
		part.mesh.faceColors.clear();
	}
}

entt::entity attachMap(rigkit::MEcs& ecs, const std::string& path, const std::string& imageName) {
	if (path.empty()) {
		return entt::null;
	}
	auto image = ecs.createEntity(imageName);
	rigkit::ecs::CAssetRef ref;
	ref.kind = rigkit::ecs::CAssetRef::Kind::Image;
	ref.path = path;
	ecs.addComponent(image, ref);
	return image;
}

void applyMaterialMaps(rigkit::MEcs& ecs, entt::entity meshEntity, MaterialFile& materialFile,
					   const std::string& name) {
	if (!materialFile.present) {
		return;
	}
	const std::string base = name.empty() ? "map" : name;
	materialFile.material.albedoMap = attachMap(ecs, materialFile.albedoPath, base + "-albedo");
	materialFile.material.normalMap = attachMap(ecs, materialFile.normalPath, base + "-normal");
	materialFile.material.metallicRoughnessMap =
		attachMap(ecs, materialFile.metallicRoughnessPath, base + "-mr");
	materialFile.material.occlusionMap = attachMap(ecs, materialFile.occlusionPath, base + "-ao");
	materialFile.material.emissiveMap =
		attachMap(ecs, materialFile.emissivePath, base + "-emissive");
	ecs.addComponent(meshEntity, materialFile.material);
}

} // namespace

IoResult loadParts(const std::string& path, std::vector<MeshPart>& outParts) {
	IoResult result;
	outParts.clear();

	Assimp::Importer importer;
	const unsigned flags = aiProcess_Triangulate | aiProcess_PreTransformVertices |
						   aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality |
						   aiProcess_GenSmoothNormals | aiProcess_CalcTangentSpace |
						   aiProcess_GenUVCoords;
	const aiScene* scene = importer.ReadFile(path, flags);
	if (!scene || !scene->mRootNode || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0 ||
		!scene->HasMeshes()) {
		result.error = importer.GetErrorString();
		if (result.error.empty()) {
			result.error = "Assimp failed to load mesh";
		}
		return result;
	}

	const std::filesystem::path filePath(path);
	unsigned usedMeshes = 0;
	unsigned skippedMeshes = 0;

	for (unsigned mi = 0; mi < scene->mNumMeshes; ++mi) {
		const aiMesh* mesh = scene->mMeshes[mi];
		if (!mesh || (mesh->mPrimitiveTypes & aiPrimitiveType_TRIANGLE) == 0) {
			++skippedMeshes;
			continue;
		}

		const aiMaterial* mat = nullptr;
		if (scene->HasMaterials() && mesh->mMaterialIndex < scene->mNumMaterials) {
			mat = scene->mMaterials[mesh->mMaterialIndex];
		}

		MeshPart part;
		bool anyUv = false;
		bool anyColor = false;
		bool anyNormal = false;
		bool anyTangent = false;
		appendMeshPart(mesh, mat, scene, filePath, part, anyUv, anyColor, anyNormal, anyTangent);
		if (part.mesh.positions.empty()) {
			++skippedMeshes;
			continue;
		}
		outParts.push_back(std::move(part));
		++usedMeshes;
	}

	if (outParts.empty()) {
		result.error = "Assimp scene contained no triangle faces";
		return result;
	}

	result.ok = true;
	if (skippedMeshes > 0) {
		char buf[128];
		std::snprintf(buf, sizeof(buf), "used %u mesh(es), skipped %u non-triangle mesh(es)",
					  usedMeshes, skippedMeshes);
		result.warning = buf;
	}
	return result;
}

IoResult load(const std::string& path, rigkit::ecs::CMesh& outMesh, MaterialFile* outMaterial) {
	outMesh = {};
	outMesh.mode = rigkit::ecs::CMesh::Mode::Triangles;
	if (outMaterial) {
		*outMaterial = {};
	}

	std::vector<MeshPart> parts;
	IoResult result = loadParts(path, parts);
	if (!result.ok) {
		return result;
	}

	bool anyUv = false;
	bool anyColor = false;
	bool anyNormal = false;
	bool anyTangent = false;
	bool haveMaterial = false;
	MaterialFile firstMaterial;

	for (auto& part : parts) {
		if (!haveMaterial && part.material.present) {
			firstMaterial = part.material;
			haveMaterial = true;
		}
		if (!part.mesh.texcoords.empty()) {
			anyUv = true;
		}
		if (!part.mesh.faceColors.empty()) {
			anyColor = true;
		}
		if (!part.mesh.normals.empty()) {
			anyNormal = true;
		}
		if (!part.mesh.tangents.empty()) {
			anyTangent = true;
		}
	}

	for (auto& part : parts) {
		const size_t base = outMesh.positions.size();
		outMesh.positions.insert(outMesh.positions.end(), part.mesh.positions.begin(),
								 part.mesh.positions.end());
		if (anyUv) {
			if (part.mesh.texcoords.empty()) {
				outMesh.texcoords.resize(outMesh.positions.size(), {0.f, 0.f});
			} else {
				outMesh.texcoords.insert(outMesh.texcoords.end(), part.mesh.texcoords.begin(),
										 part.mesh.texcoords.end());
			}
		}
		if (anyNormal) {
			if (part.mesh.normals.empty()) {
				outMesh.normals.resize(outMesh.positions.size(), {0.f, 1.f, 0.f});
			} else {
				outMesh.normals.insert(outMesh.normals.end(), part.mesh.normals.begin(),
									   part.mesh.normals.end());
			}
		}
		if (anyTangent) {
			if (part.mesh.tangents.empty()) {
				outMesh.tangents.resize(outMesh.positions.size(), {1.f, 0.f, 0.f, 1.f});
			} else {
				outMesh.tangents.insert(outMesh.tangents.end(), part.mesh.tangents.begin(),
										part.mesh.tangents.end());
			}
		}
		if (anyColor) {
			outMesh.faceColors.insert(outMesh.faceColors.end(), part.mesh.faceColors.begin(),
									  part.mesh.faceColors.end());
		}
		(void)base;
	}

	if (outMaterial && haveMaterial) {
		*outMaterial = std::move(firstMaterial);
	}
	return result;
}

std::vector<std::string> supportedExtensions() {
	Assimp::Importer importer;
	aiString list;
	importer.GetExtensionList(list);
	std::vector<std::string> out;
	const std::string raw = list.C_Str();
	size_t start = 0;
	while (start < raw.size()) {
		size_t end = raw.find(';', start);
		if (end == std::string::npos) {
			end = raw.size();
		}
		std::string token = raw.substr(start, end - start);
		while (!token.empty() && (token.front() == ' ' || token.front() == '*')) {
			token.erase(token.begin());
		}
		while (!token.empty() && token.front() == '.') {
			token.erase(token.begin());
		}
		for (char& c : token) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		if (!token.empty()) {
			out.push_back(std::move(token));
		}
		start = end + 1;
	}
	return out;
}

bool isSupportedPath(const std::string& path) {
	const auto ext = std::filesystem::path(path).extension().string();
	if (ext.empty()) {
		return false;
	}
	Assimp::Importer importer;
	return importer.IsExtensionSupported(ext.c_str());
}

entt::entity makeMeshFromFile(rigkit::MEcs& ecs, const std::string& path,
							  const rigkit::ecs::CDrawStyle& style, const std::string& name,
							  IoResult* outResult) {
	std::vector<MeshPart> parts;
	IoResult loaded = loadParts(path, parts);
	if (outResult) {
		*outResult = loaded;
	}
	if (!loaded.ok || parts.empty()) {
		return entt::null;
	}

	rigkit::ecs::CDrawStyle draw = style;
	if (!draw.hasFill && !draw.hasStroke) {
		draw = rig::fill(1.f, 1.f, 1.f);
	}

	auto spawnOne = [&](MeshPart& part, const std::string& entityName) {
		auto e = rig::makeMesh(ecs, std::move(part.mesh), draw, entityName);
		applyMaterialMaps(ecs, e, part.material, entityName);
		return e;
	};

	if (parts.size() == 1) {
		return spawnOne(parts[0], name);
	}

	auto root = rig::makeGroup(ecs, {0.f, 0.f, 0.f}, name.empty() ? "mesh" : name);
	for (size_t i = 0; i < parts.size(); ++i) {
		const std::string childName = (name.empty() ? "mesh" : name) + "-" + std::to_string(i);
		auto child = spawnOne(parts[i], childName);
		rig::parentTo(ecs, child, root);
	}
	return root;
}

bool attachModel(rigkit::MEcs& ecs, entt::entity body, const std::string& path,
				 IoResult* outResult) {
	std::vector<MeshPart> parts;
	IoResult loaded = loadParts(path, parts);
	if (outResult) {
		*outResult = loaded;
	}
	if (!loaded.ok || parts.empty() || !ecs.registry().valid(body)) {
		return false;
	}
	const rigkit::ecs::CDrawStyle draw = rig::fill(1.f, 1.f, 1.f);
	const std::string base = ecs.entityName(body).empty() ? "mesh" : ecs.entityName(body);
	for (size_t i = 0; i < parts.size(); ++i) {
		const std::string childName = base + "-" + std::to_string(i);
		auto child = rig::makeMesh(ecs, std::move(parts[i].mesh), draw, childName);
		applyMaterialMaps(ecs, child, parts[i].material, childName);
		rig::parentTo(ecs, child, body);
	}
	return true;
}

int resolveModelRefs(rigkit::MEcs& ecs, const std::string& dataDir,
					 std::vector<std::string>* errors) {
	// Collect first: attaching spawns entities, which must not run inside a live view.
	std::vector<std::pair<entt::entity, std::string>> pending;
	std::unordered_set<entt::entity> dressed;
	for (auto mesh : ecs.view<rigkit::ecs::CMesh, rigkit::ecs::CRelationship>()) {
		dressed.insert(ecs.getComponent<rigkit::ecs::CRelationship>(mesh).parent);
	}
	for (auto entity : ecs.view<rigkit::ecs::CAssetRef>()) {
		const auto& ref = ecs.getComponent<rigkit::ecs::CAssetRef>(entity);
		if (ref.kind != rigkit::ecs::CAssetRef::Kind::Model || ref.path.empty() ||
			dressed.count(entity)) {
			continue;
		}
		std::filesystem::path p(ref.path);
		if (p.is_relative() && !dataDir.empty()) {
			p = std::filesystem::path(dataDir) / p;
		}
		pending.emplace_back(entity, p.string());
	}
	int attached = 0;
	for (const auto& [entity, path] : pending) {
		IoResult result;
		if (attachModel(ecs, entity, path, &result)) {
			++attached;
		} else if (errors) {
			errors->push_back(path + ": " +
							  (result.error.empty() ? "no mesh parts" : result.error));
		}
	}
	return attached;
}

} // namespace assimp
} // namespace rigkit
