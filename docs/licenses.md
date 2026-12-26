# Licenses and third-party components

MinecraftC is licensed under the [GNU GPL v3.0 only](../LICENSE), except for
third-party components and assets that retain their own licenses.

| Component or asset | License | Location |
| --- | --- | --- |
| SDL 3.4.10 | Zlib | CMake FetchContent build directory |
| GLM 1.0.1 | MIT | System package or CMake FetchContent build directory |
| Vulkan Headers | Apache-2.0 OR MIT | Vulkan SDK, Android NDK or Apple Vulkan headers |
| Vulkan Loader | Apache-2.0 | Windows and Linux Vulkan runtime, Android system Vulkan library |
| MoltenVK 1.4.1 | Apache-2.0 | Bundled on macOS, linked statically on iOS. See [upstream record](../packaging/MOLTENVK-UPSTREAM.md). |
| Vulkan Memory Allocator 3.3.0 | MIT | `external/VulkanMemoryAllocator/` |
| FastNoiseLite pinned snapshot | MIT | `external/FastNoiseLite/` |
| cgltf 1.15 | MIT | `external/cgltf/` |
| mjansson/mdns pinned snapshot | Unlicense/public domain | `external/mdns/` |
| nlohmann/json 3.12.0 | MIT | `external/nlohmann/` |
| stb_image 2.30 | MIT or public domain (MIT used) | `external/stb/stb_image.h` |
| stb_truetype 1.26 | MIT | `external/stb/stb_truetype.h` |
| Noto Sans CJK SC Regular | SIL OFL 1.1 | `assets/fonts/noto/` |
| Noto Naskh Arabic Regular | SIL OFL 1.1 | `assets/fonts/noto/` |

## Checking the inventory

Start with [CMake dependencies](../CMakeLists.txt), [target include and link
settings](../cmake/MinecraftCTargets.cmake) and platform packaging. Compare
direct dependencies and font credits with `THIRD_PARTY_CREDITS` in
[Menu.cpp](../src/ui/Menu.cpp). Keep each component's upstream link and
license there when adding a library. The SDL and GLM versions above are
the fetched versions. System packages can differ.

The Vulkan UI and profiling code use the existing renderer and platform
adapters. Perfetto is an optional viewer for exported traces. The game uses
SDL audio and Vulkan graphics. The legacy `external/miniaudio/` and
`external/glad/` trees are outside the active build.

See the upstream records in `external/`, [asset sources](../ASSET_SOURCES.md)
and [texture provenance](../assets/textures/LICENSE.md).

Paths in the component table refer to the source checkout or dependency build.
Release packages retain available runtime/asset notices beside their files;
source dependencies are not all bundled as source in binary packages.
