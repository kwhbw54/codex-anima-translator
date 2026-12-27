#!/usr/bin/env python3
"""Download exactly reviewed source archives for redistribution beside binaries."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import urllib.request


def collect(manifest: Path, destination: Path) -> None:
    sources = json.loads(manifest.read_text(encoding="utf-8"))["sources"]
    if not sources:
        raise ValueError("Empty source manifest")
    destination.mkdir(parents=True, exist_ok=True)
    names = set()
    for source in sources:
        url, digest = source["url"], source["sha256"]
        match = re.fullmatch(
            r"https://repo\.msys2\.org/mingw/sources/([A-Za-z0-9.+_-]+\.src\.tar\.zst)",
            url,
        )
        if not match or not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise ValueError("Unreviewed source URL or digest")
        name = match[1]
        if name in names:
            raise ValueError("Duplicate source archive")
        names.add(name)
        path = destination / name
        partial = path.with_suffix(path.suffix + ".part")
        sha = hashlib.sha256()
        try:
            with urllib.request.urlopen(url, timeout=90) as response, partial.open("xb") as output:
                while chunk := response.read(1024 * 1024):
                    sha.update(chunk)
                    output.write(chunk)
            if sha.hexdigest() != digest:
                raise ValueError(f"Source checksum mismatch: {name}")
            partial.replace(path)
        finally:
            partial.unlink(missing_ok=True)
        print(f"Verified {name}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    collect(args.manifest, args.destination)
