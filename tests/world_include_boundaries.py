"""Check that indirect dependencies fail with the offending include chain."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from check_world_includes import check


with TemporaryDirectory() as folder:
    root = Path(folder).resolve()
    source = root / "src"
    source.mkdir()
    manifest = root / "sources.txt"
    manifest.write_text("src/Simulation.cpp", encoding="utf-8")
    (source / "Simulation.cpp").write_text('#include "Bridge.h"', encoding="utf-8")
    for header in ("world/ChunkMesh.h", "game/SaveStore.h", "plugins/Runtime.h",
                   "world/WorldStorage.h", "world/SurfaceClimate.h", "entity/EntityRecord.h"):
        (source / "Bridge.h").write_text(f'#include "{header}"', encoding="utf-8")
        try:
            check(manifest, simulation=True, root=root)
        except SystemExit as error:
            if not str(error).endswith(f"Bridge.h -> {header}"):
                raise
        else:
            raise AssertionError(f"Simulation accepted {header}")
