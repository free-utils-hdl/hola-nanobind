#!/usr/bin/env python3
"""Verify a downloaded hola-nano file against the PyPI JSON API."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
import urllib.request
from pathlib import Path

PACKAGE = "hola-nano"


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Compare a downloaded file's SHA-256 with PyPI metadata."
    )
    parser.add_argument("version", help="Released PyPI version, e.g. 0.0.4")
    parser.add_argument("file", type=Path, help="Downloaded sdist or wheel")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    if not args.file.is_file():
        print(f"file not found: {args.file}", file=sys.stderr)
        return 2

    url = f"https://pypi.org/pypi/{PACKAGE}/{args.version}/json"
    request = urllib.request.Request(
        url, headers={"User-Agent": f"{PACKAGE}-hash-verifier/1.0"}
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        metadata = json.load(response)

    expected = {
        item["filename"]: item["digests"]["sha256"] for item in metadata["urls"]
    }
    actual = hashlib.sha256(args.file.read_bytes()).hexdigest()
    wanted = expected.get(args.file.name)

    print(f"file:     {args.file}")
    print(f"sha256:   {actual}")
    print(f"expected: {wanted}")
    if wanted is None:
        print(
            f"file is not listed in PyPI metadata for {PACKAGE} {args.version}",
            file=sys.stderr,
        )
        return 1
    return 0 if wanted == actual else 1


if __name__ == "__main__":
    raise SystemExit(main())
