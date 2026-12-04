#!/usr/bin/env python3
"""Compile the non-Chromium AOT inputs for a WebKit Linux image."""

import argparse
import json
from pathlib import Path
import subprocess
import sys


PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / "upstream/kernarium/tools/aot"))
import linux_artifact


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("chromium_aot", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--dump-erofs", required=True)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    image = args.image.resolve(strict=True)
    dump = args.dump_erofs
    backend = subprocess.check_output(
        [dump, "--path=/usr/local/share/dsh-sandbox/browser-backend", "--cat", str(image)]
    ).strip()
    if backend != b"webkit":
        parser.error("expected an image built with DSH_BROWSER_BACKEND=webkit")

    baseline = linux_artifact.verify(args.chromium_aot)
    omitted = (
        "/usr/local/bin/dsh-browser-gtk", "/usr/lib/libfreeblpriv3.so", "/usr/lib/libnspr4.so",
        "/usr/lib/libnss3.so", "/usr/lib/libnssutil3.so", "/usr/lib/libsoftokn3.so",
        "/usr/lib/chromium/", "/opt/dsh-chromium-media/",
    )
    paths = [path for path in baseline["libraries"]["library"]
             if path != "/usr/local/bin/dsh-player" and not path.startswith(omitted)]
    notices = json.loads((PROJECT / "sandbox/image/aot-local-notices.json").read_text())["libraries"]
    local = [notice for notice in notices if notice["path"] in paths]
    result = linux_artifact.build(image, dump, paths, args.output, max(1, args.jobs), local_notices=local)
    print(f"WebKit AOT verified: {len(paths)} ELF files, {result['blob']['bytes']} bytes")


if __name__ == "__main__":
    main()
