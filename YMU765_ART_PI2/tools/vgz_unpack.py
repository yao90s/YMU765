"""Prepare gzip-compressed VGM tracks for the ART-Pi2 TF player."""

import argparse
import gzip
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="VGZ file or directory")
    parser.add_argument("destination", type=Path, help="Output directory")
    args = parser.parse_args()
    if args.source.is_dir():
        base = args.source
        tracks = sorted(p for p in base.rglob("*") if p.is_file() and p.suffix.lower() == ".vgz")
    else:
        base = args.source.parent
        tracks = [args.source] if args.source.is_file() and args.source.suffix.lower() == ".vgz" else []
    if not tracks:
        parser.error(f"no VGZ tracks at {args.source}")

    for track in tracks:
        with gzip.open(track, "rb") as stream:
            data = stream.read()
        if len(data) < 0x40 or not data.startswith(b"Vgm "):
            raise SystemExit(f"Invalid VGM payload: {track}")

        output = args.destination / track.relative_to(base).with_suffix(".vgm")
        if output.exists():
            if output.read_bytes() != data:
                raise SystemExit(f"Existing destination differs: {output}")
            continue
        output.parent.mkdir(parents=True, exist_ok=True)
        with output.open("xb") as handle:
            handle.write(data)
    print(f"{len(tracks)} VGM tracks ready in {args.destination}")


if __name__ == "__main__":
    main()
