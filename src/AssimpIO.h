#pragma once

/**
 * @file
 * @brief Import an Assimp-supported mesh file as a triangle `CMesh` or as a new mesh entity.
 * @details Which formats work depends on the Assimp build. Leaf pack - nothing else depends on
 * it, so an app opts in when it wants the extra formats.
 */

#include <string>
#include <vector>

#include "ecs/MEcs.h"
#include "CDrawStyle.h"
#include "CMesh.h"
#include "CRenderMaterial.h"

namespace rigkit {
namespace assimp {

struct IoResult {
	bool ok = false;
	std::string error;
	std::string warning;
};

/**
 * @brief Factors read from one Assimp / glTF material.
 * @details `present` is false when the file has no color, metal, roughness, or
 * texture key. Map paths are empty when missing. Embedded `*N` textures are
 * extracted beside the model under `.rigkit-assimp/`.
 */
struct MaterialFile {
	bool present = false;
	rigkit::ecs::CRenderMaterial material;
	std::string albedoPath;
	std::string normalPath;
	std::string metallicRoughnessPath;
	std::string occlusionPath;
	std::string emissivePath;
};

/** @brief One triangulated mesh part plus its material (multi-material files). */
struct MeshPart {
	rigkit::ecs::CMesh mesh;
	MaterialFile material;
};

/**
 * @brief Load every triangle mesh as its own part (keeps per-mesh materials).
 * @details Triangulates, smooth-normals, tangent space, and bakes node
 * transforms. Formats depend on the Assimp build.
 */
IoResult loadParts(const std::string& path, std::vector<MeshPart>& outParts);

/**
 * @brief Load a mesh file via Assimp into one merged triangle `CMesh`.
 * @details Same post-process as `loadParts`, then concatenates parts. When
 * @p outMaterial is set, the first shaded material is copied there.
 */
IoResult load(const std::string& path, rigkit::ecs::CMesh& outMesh,
			  MaterialFile* outMaterial = nullptr);

/**
 * @brief Extensions this Assimp build can import, lowercase, no dot (`stl`, `obj`).
 * @details Comes from Assimp (`GetExtensionList`), so a system Assimp with more
 * importers reports more than the FetchContent default (OBJ / FBX / glTF /
 * COLLADA / STL / PLY). CAD STEP (`.stp` / `.step`) is not a real Assimp path.
 */
std::vector<std::string> supportedExtensions();

/** @brief True when this Assimp build lists the path's extension. */
bool isSupportedPath(const std::string& path);

/**
 * @brief Load via Assimp and spawn mesh entities.
 * @details One material => one `CTransform` + `CMesh` + `CDrawStyle` (+ maps).
 * Several materials => a `CGroup` root named @p name and one child mesh per
 * part (`name-0`, …). External and extracted embedded images become
 * `CAssetRef` entities.
 * @return Root entity id, or `entt::null` on failure (see `outResult`).
 */
entt::entity makeMeshFromFile(rigkit::MEcs& ecs, const std::string& path,
							  const rigkit::ecs::CDrawStyle& style = {},
							  const std::string& name = {}, IoResult* outResult = nullptr);

/**
 * @brief Load a model file and make every part a child mesh of an existing entity.
 * @details @p body keeps its own `CTransform`; each part is a mesh entity under it via
 * `CRelationship` (`<body name>-0`, ...). Use it when the pose lives on a document
 * entity and the file is only the shape.
 * @return True when at least one part was attached (see `outResult`).
 */
bool attachModel(rigkit::MEcs& ecs, entt::entity body, const std::string& path,
				 IoResult* outResult = nullptr);

/**
 * @brief Attach the model file of every `CAssetRef` (`Kind::Model`) entity.
 * @details Call once after a `.rig` import. A relative path resolves against
 * @p dataDir (the document's `data/` folder); an absolute path is used as is.
 * An entity that already has a mesh child is skipped, so a second call after
 * another import dresses only the new bodies. Does not read formats Assimp cannot (STEP).
 * @param errors When set, receives one line per file that failed.
 * @return How many entities received meshes.
 */
int resolveModelRefs(rigkit::MEcs& ecs, const std::string& dataDir,
					 std::vector<std::string>* errors = nullptr);

} // namespace assimp
} // namespace rigkit
