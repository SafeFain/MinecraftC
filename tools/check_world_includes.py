"""Follow project includes from the independent targets and their link tests."""

from pathlib import Path
import re
import sys


def check(manifest, *, simulation=False, root=Path(__file__).resolve().parents[1]):
    source = root / "src"
    seen = set()
    forbidden = ("app/", "renderer/", "ui/", "audio/", "network/", "platform/sdl/",
                 "plugins/Runtime.h", "plugins/PluginManager.h", "SDL3/", "vulkan/")
    if simulation:
        forbidden += ("world/SurfaceClimate.h", "entity/EntityRecord.h", "game/ChunkSaveData.h", "world/WorldStorage.h",
                      "platform/", "threading/", "debug/Log.h", "game/SaveStore.h",
                      "world/WorldRuntime.h", "world/ChunkStreamer.h",
                      "world/ChunkMesh", "world/MeshDevice.h", "world/LodTerrainSystem.h")
    directive = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)

    def visit(path, chain):
        path = path.resolve()
        if path in seen:
            return
        seen.add(path)
        chain = (*chain, str(path.relative_to(root)))
        for name in directive.findall(path.read_text(encoding="utf-8")):
            if name.startswith(forbidden):
                raise SystemExit("Forbidden dependency: " + " -> ".join((*chain, name)))
            for folder in (path.parent, source, root / "sdk"):
                header = (folder / name).resolve()
                if not header.is_file() or not header.is_relative_to(root):
                    continue
                key = header.relative_to(source).as_posix() if header.is_relative_to(source) else name
                if key.startswith(forbidden):
                    raise SystemExit("Forbidden dependency: " + " -> ".join((*chain, key)))
                visit(header, chain)
                break

    for name in Path(manifest).read_text(encoding="utf-8").splitlines():
        visit(root / name, ())
    print(f"Checked {len(seen)} project files")


if __name__ == "__main__":
    check(sys.argv[1], simulation="--simulation" in sys.argv[2:])
