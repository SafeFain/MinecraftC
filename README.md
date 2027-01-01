# MinecraftC

A C++20 voxel sandbox built with SDL3 and Vulkan for Linux, Windows, macOS,
Android and iOS (MoltenVK on Apple platforms).

- Seeded infinite terrain, biomes, caves and structures, with asynchronous
  streaming, greedy meshing and independent distant-terrain LOD.
- Creative, Survival and Spectator modes; crafting, farming, fishing, combat,
  villagers, weather and persistent worlds.
- LAN cooperative play for 2–8 players, configurable controls and ten UI languages.
- A built-in Nether, optional Heaven, directional redstone, pistons and
  scheduled block updates on a 20 Hz host simulation.
- Data packages and native plugins with a versioned C SDK.
- Local frame captures, worker traces and repeatable single-player benchmarks.
- Default-enabled optional original 16×16 **Natural Pixels** block/item textures:
  disable on the Plugins page and restart to restore the base textures.

## Quick start

For a downloaded build, follow the [package instructions](packaging/README-release.md).
For a source build, install CMake 3.28+, Git, a C++20 toolchain and Vulkan
development/runtime support. Linux needs X11/Wayland development headers.
The commands below fetch SDL 3.4.10 and GLM 1.0.1 on Linux and Windows.
Apple builds also need the [MoltenVK configuration](docs/building.md#macos).

```sh
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release -DMINECRAFTC_FETCH_DEPENDENCIES=ON
cmake --build build-local --config Release --parallel 2
```

From the repository root, launch `./build-local/minecraftc` on Linux or
`.\build-local\Release\minecraftc.exe` with Visual Studio.
For macOS use the [application bundle](docs/building.md#macos).
All platforms require Vulkan. See [asset lookup and data paths](docs/building.md#assets-and-user-data)
if the game cannot find its resources or worlds.

Move with WASD, look with the mouse, jump with Space, open inventory with E,
and pause with Esc. Bindings are configurable; see [controls](docs/controls.md).

## Documentation

| Topic | Guide |
|---|---|
| Performance | [Capture, benchmark and compare runs](docs/performance.md) |
| Build and install | [Desktop and mobile setup](docs/building.md) |
| Gameplay | [Features](docs/project-features.md), [Nether](docs/nether.md), [experience](docs/experience.md), [enchanting](docs/enchanting.md) |
| Worlds | [Commands and saves](docs/saves-and-commands.md), [game rules](docs/game-rules.md), [block updates](docs/block-updates.md), [redstone](docs/redstone.md) |
| Graphics | [Quality presets](docs/visual-quality.md), [Natural Pixels](docs/natural-pixels.md) |
| Engine | [Runtime architecture](docs/runtime.md), [module boundaries](docs/modularization.md), [testing](docs/testing.md) |
| Multiplayer | [LAN setup and compatibility](docs/lan-multiplayer.md) |
| Plugins | [Install and manage](docs/plugins.md), [create a content package](docs/content-packages.md), [SDK development](docs/plugin-development.md) |
| Contributing | [Development and validation](docs/development.md), [asset authoring](ASSET_PIPELINE.md) |
| Releases | [Versioning and packaging](docs/releasing.md) |

[All documentation](docs/README.md)

## World compatibility

Opening a world requires save format **v27** and global generation **v23**
(native Nether **v1**, optional Heaven **v9**). Older/future versions remain listed as incompatible. Gameplay
plugin changes require review and explicit local recovery; a full backup is
retained by default, and entering without one permanently discards removed content.
LAN requires matching gameplay plugins and protocol v12. Guest profiles write v7 and accept v5–v7. See [compatibility and recovery](docs/saves-and-commands.md).

## Versioning and releases

Each PR to `main` must increase [VERSION](VERSION). Merging a stable
`-release` bump from this repository publishes the tested PR packages under
`v<VERSION>`. Alpha, beta and rc builds are available as CI artifacts only.
Manual builds never publish. Branch and tag pushes do not trigger builds.
Windows packages are available separately for x86-64 and ARM64.
See [version and release rules](docs/releasing.md).

## License

[GPL-3.0-only](LICENSE), with separately licensed dependencies and assets.
See [third-party licenses](docs/licenses.md) and [asset provenance](ASSET_SOURCES.md).
