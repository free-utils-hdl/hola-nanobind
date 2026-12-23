#!/usr/bin/env python3
"""Create a user-side CycloneDX SBOM from the active Python environment."""

from __future__ import annotations

import argparse
import json
import re
import subprocess
from importlib.metadata import distributions
from pathlib import Path

PROJECT = "hola-nano"
ROOT = Path(__file__).resolve().parent.parent
ADAPTAGRAMS = ROOT / "third-party" / "adaptagrams"


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate a CycloneDX 1.6 JSON SBOM for hola-nano and its environment."
    )
    parser.add_argument(
        "version",
        nargs="?",
        help="Project version (defaults to the installed hola-nano distribution)",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=Path("hola-nano-sbom.cdx.json"),
        help="Output file path (default: %(default)s)",
    )
    return parser.parse_args()


def normalize_name(name: str) -> str:
    return re.sub(r"[-_.]+", "-", name).lower()


def pypi_purl(name: str, version: str) -> str:
    return f"pkg:pypi/{normalize_name(name)}@{version}"


def installed_project_version() -> str:
    for dist in distributions():
        if normalize_name(dist.metadata.get("Name", "")) == PROJECT:
            return dist.version
    return "<version>"


def adaptagrams_commit() -> str | None:
    try:
        return subprocess.check_output(
            ["git", "-C", str(ADAPTAGRAMS), "rev-parse", "--short", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def build_components() -> list[dict[str, object]]:
    components: list[dict[str, object]] = []
    seen: set[str] = set()
    for dist in distributions():
        name = dist.metadata.get("Name")
        if not name:
            continue
        normalized = normalize_name(name)
        if normalized == PROJECT or normalized in seen:
            continue
        seen.add(normalized)
        component: dict[str, object] = {
            "type": "library",
            "name": name,
            "version": dist.version,
            "purl": pypi_purl(name, dist.version),
        }
        expression = dist.metadata.get("License-Expression")
        if expression:
            component["licenses"] = [{"expression": expression}]
        components.append(component)

    adaptagrams: dict[str, object] = {
        "type": "library",
        "name": "adaptagrams",
        "licenses": [{"license": {"id": "LGPL-2.1-or-later"}}],
        "externalReferences": [
            {"type": "vcs", "url": "https://github.com/free-utils-hdl/adaptagrams"}
        ],
    }
    commit = adaptagrams_commit()
    if commit:
        adaptagrams["version"] = commit
    components.append(adaptagrams)
    return components


def build_bom(version: str) -> dict[str, object]:
    return {
        "bomFormat": "CycloneDX",
        "specVersion": "1.6",
        "version": 1,
        "metadata": {
            "component": {
                "type": "library",
                "name": PROJECT,
                "version": version,
                "licenses": [{"expression": "AGPL-3.0-or-later"}],
                "externalReferences": [
                    {
                        "type": "vcs",
                        "url": "https://github.com/free-utils-hdl/hola-nanobind",
                    }
                ],
            }
        },
        "components": build_components(),
    }


def main() -> None:
    args = parse_args()
    version = args.version or installed_project_version()
    bom = build_bom(version)
    args.output.write_text(json.dumps(bom, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {args.output} (hola-nano {version})")


if __name__ == "__main__":
    main()
