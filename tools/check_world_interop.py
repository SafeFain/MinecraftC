"""Round-trip the same v27 files through two independently linked executables."""

import argparse
from pathlib import Path
import subprocess
import tempfile


def exercise(writer: Path, reader: Path, root: Path) -> None:
    def run(exe, operation):
        subprocess.run([exe, operation, root], check=True)

    run(writer, "write")
    run(reader, "read")
    before = {p: p.read_bytes() for p in root.rglob("*") if p.is_file()}
    run(reader, "missing")
    if before != {p: p.read_bytes() for p in root.rglob("*") if p.is_file()}:
        raise RuntimeError("A rejected read changed the world")
    run(reader, "update")
    run(writer, "verify")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("standalone", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        exercise(args.client.resolve(), args.standalone.resolve(), Path(directory) / "client")
        exercise(args.standalone.resolve(), args.client.resolve(), Path(directory) / "standalone")
    print("Both v27 round trips passed")
