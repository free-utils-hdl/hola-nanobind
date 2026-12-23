#!/bin/bash
#
# setup.sh - Initialize the pinned adaptagrams submodule.
# CMake builds it automatically during the normal project build.
#
set -e  # Exit on error

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
git -C "${ROOT}" submodule update --init --recursive
echo "adaptagrams submodule is ready; CMake will build it automatically."
