# rigAssimp

![preview](examples/load/img/preview.png)

Optional **Assimp** multi-format load into [rigComponent](https://github.com/rigkid/rigComponent) `CMesh`. Code / IO only - no systems.

**Leaf pack.** Nothing in RigKit core or other packs depends on this. Apps that want FBX / glTF / COLLADA / STL / PLY (and more with a system Assimp) opt in via `app.json`. Wavefront-only and Pi-default paths stay on **rigObj**.


## API

```cpp
#include "AssimpIO.h"

rigkit::ecs::CMesh mesh;
auto r = rigkit::assimp::load("model.fbx", mesh);
auto e = rigkit::assimp::makeMeshFromFile(ecs, "model.gltf", rig::fill(1,1,1), "thing");
if (rigkit::assimp::isSupportedPath(path)) { /* drop / open */ }
```

Triangulates, smooth-normals, tangent space, and bakes node transforms. Fills `texcoords` / `normals` / `tangents` when present. glTF PBR factors and map paths (albedo, normal, metallic-roughness, occlusion, emissive) land on `MaterialFile`; embedded `*N` textures extract beside the model under `.rigkit-assimp/`. Multi-material files become a `CGroup` root with one child mesh per part via `makeMeshFromFile`. Diffuse face colours still fill `CMesh::faceColors` when set. Skipped non-triangle meshes are reported in `IoResult::warning`.

`attachModel(ecs, body, path)` loads a file and parents every part under an existing entity (the body keeps its own pose). After a `.rig` import, `resolveModelRefs(ecs, dataDir)` does that for every `CAssetRef` of kind Model: a relative path resolves against `dataDir`, an absolute path is used as is. An entity that already has a mesh child is skipped, so call it again after each import.

Default FetchContent importers: OBJ, FBX, glTF, COLLADA, STL, PLY. Prefer a system / vcpkg Assimp when present (`find_package(assimp CONFIG)` / `libassimp-dev`).

## Opt in

```json
{
  "name": "rigAssimp",
  "url": "https://github.com/rigkid/rigAssimp.git",
  "ref": "main"
}
```

```cpp
packs->registerPack(std::make_shared<rigkit::rigAssimp>());
```


## Pi / rebuild

Assimp is heavy. Do not add this pack to install apps that only need OBJ. Compiling Assimp on arm64 is a coffee-break risk - keep it out of the default Kit graph. CI uses `libassimp-dev` so the example does not FetchContent-compile Assimp.

## Style

Format first-party `src/` and `examples/` with clang-format before commit (never `third_party/`).

```bash
./tools/format.sh
./tools/install-hooks.sh    # once per clone - pre-commit formats staged C/C++
```

Hooks only look for `clang-format` on PATH and warn, without formatting, when it is missing. Put it on PATH:

- **Windows:** install [LLVM](https://github.com/llvm/llvm-project/releases) (enable "Add LLVM to the system PATH"), or `winget install LLVM.LLVM`, then open a new shell. Confirm: `clang-format --version`.
- **macOS:** `brew install clang-format`
- **Linux:** `sudo apt install clang-format`

From a RigKit host checkout, `./tools/install-hooks.sh` wires every pack repo. Full policy: [RigKit packs Style](https://github.com/rigkid/RigKit/blob/main/packs/README.md#style).

[API/docs](https://rigkid.github.io/rigAssimp/)
