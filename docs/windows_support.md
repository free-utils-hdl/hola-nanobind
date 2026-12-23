# Windows Support Status

**Current Status:** Stable-ABI split mode (`cp310-abi3`) is the default for
MSVC x64 (and all non-exception targets). Two exceptions use the opt-in
version-specific linked build (`HOLA_NANO_LINKED=ON`): native Windows ARM64
with Python 3.10, and explicitly selected MinGW/UCRT64 source builds.
Native Windows ARM64 Python 3.11+ also uses stable-ABI split mode (with a
`cp311` floor).

Windows wheel builds and wheel tests are enabled in
`.github/workflows/build-wheels.yml` (`windows-latest`, x86_64); Windows source
builds run in `.github/workflows/ci.yml`. The local source build steps below
remain available for development.

## Requirements

- Visual Studio Build Tools 2022 or 2026 with the C++ workload (MSVC) and the
  Windows SDK (`rc.exe` and the SDK headers/libraries).
- Python 3.10+ x64 built with MSVC (conda or python.org).
- Git.
- CMake 3.26+ and Ninja. Both are included with Visual Studio Build Tools.
  CMake 3.26+ is required for the `Development.SABIModule` component used by
  the stable-ABI extension.

Open **x64 Native Tools Command Prompt for VS 2026** (or run `vcvars64.bat`)
and activate the Python environment before building.

For native Windows ARM64, use the ARM64 MSVC toolchain (`vcvarsall.bat arm64`
or ARM64 Native Tools Prompt) and an ARM64 Python interpreter. Native ARM64
Python 3.10 uses the linked build described below; Python 3.11+ can use split
mode with `wheel.py-api=cp311`.

## Build and test

The top-level CMake configuration builds the pinned adaptagrams git
submodule at `third-party/adaptagrams` automatically, installs static
libraries and headers into `build/adaptagrams-install`, and keeps its
build tree in `build/adaptagrams-build`. Initialize the submodule first
with `git submodule update --init --recursive`. To rebuild adaptagrams
manually with MSVC, use:

```cmd
cmake -S third-party\adaptagrams\cola -B build\adaptagrams-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_INCLUDEDIR=include
cmake --build build\adaptagrams-build --config Release
cmake --install build\adaptagrams-build --config Release --prefix "%CD%\build\adaptagrams-install"
```

This installs MSVC static libraries named `avoid.lib`, `cola.lib`,
`dialect.lib`, `topology.lib` and `vpsc.lib` under `lib\`, with headers under
`include\`.

Then build and test hola-nano:

```cmd
python -m pip install delvewheel nanobind nanobind-backend scikit-build-core pytest networkx matplotlib
python -m pip install . --no-build-isolation
python -m pytest tests -q -o pythonpath=
```

To build a wheel directly:

```cmd
python -m build --wheel --no-isolation
```

The result is `dist\hola_nano-<version>-cp310-abi3-win_amd64.whl`, compatible
with CPython 3.10-3.15.

Windows wheel builds always run `delvewheel repair` through the project's
PEP 517 backend wrapper (`scripts/build_backend.py`; `delvewheel` is in
`build-system.requires` and the dev dependency group). The resulting wheel
bundles a hash-named `msvcp140-*.dll` under `hola_nano.libs/` and adds the
loader patch to `hola_nano/__init__.py`, so users do not need the VC++
Redistributable. Cibuildwheel's own Windows repair command is disabled in
`pyproject.toml` (`repair-wheel-command = ""`) to avoid running delvewheel
twice.

## Stable-ABI / split-mode requirements

- The extension is built with `nanobind_add_module(_core BACKEND_MODULE
  nanobind_backend ...)` and `tool.scikit-build.wheel.py-api = "cp310"`.
- It imports `python3.dll` (the Windows stable-ABI Python DLL) and the
  `nanobind_backend` Python module at runtime. The `hola-nano` package declares
  `nanobind-backend>=1.0.0` as a runtime dependency, so pip installs the
  matching backend wheel automatically.
- The backend module must serve the same compiler ABI tag as the extension.
  Official `nanobind-backend` Windows wheels are built with MSVC
  (`nanobind_msvc_md_mscver19`), so Windows extensions must also be built with
  MSVC.
- A MinGW/UCRT64 build produces a different ABI tag
  (`nanobind_mingw_libstdcpp_gxx_...`) and cannot load the official
  `nanobind-backend` wheel, so the default stable-ABI build rejects MinGW with
  a CMake error. Use MSVC x64 for the stable-ABI wheel, or build the optional
  linked wheel described below.
- The MSVC-built `_core.pyd` imports `python3.dll` (the stable-ABI Python
  DLL provided by CPython), `KERNEL32.dll`, UCRT, the CPython-provided
  `VCRUNTIME140.dll`/`VCRUNTIME140_1.dll`, and `MSVCP140.dll`. Windows wheel
  builds automatically run `delvewheel repair` via `scripts/build_backend.py` to
  bundle `MSVCP140.dll` into `hola_nano.libs` and patch the DLL load path.
- MSVC builds compile with `/Gy /Gw` and link with `/OPT:REF /OPT:ICF`; the
  resulting abi3 extension has no debug/symbol sections and exports only
  `PyInit__core`. A static MSVC runtime (`/MT`) cannot be used because the
  official `nanobind-backend` ABI tag requires the dynamic CRT (`/MD`).
- Target systems: Windows 10/11 x64 (UCRT is built into Windows 10/11).

## Native Windows ARM64

Official `nanobind-backend` has no `cp310-win_arm64` wheel and no sdist;
ARM64 wheels exist only for Python 3.11-3.15. The project handles this by
excluding `nanobind-backend` from runtime dependencies only on
`sys_platform == "win32" and platform_machine in ("ARM64", "arm64") and
python_version < "3.11"`.

### ARM64 Python 3.10: linked mode

Use the ARM64 MSVC toolchain and ARM64 Python 3.10, then build with linked
mode and an empty `py-api`:

```cmd
set CMAKE_GENERATOR=Ninja
python -m build --wheel --no-isolation ^
  -C skbuild.wheel.py-api= ^
  -C cmake.define.HOLA_NANO_LINKED=ON
```

This produces `hola_nano-<version>-cp310-cp310-win_arm64.whl`:

- `nanobind_add_module(_core NB_STATIC ...)` links nanobind directly into
  `_core.cp310-win_arm64.pyd`; it does not import `nanobind_backend` at runtime;
- no `nanobind-backend` dependency is declared for this platform/version
  combination, so plain `pip install` works;
- `scripts/build_backend.py` still inspects the wheel imports and runs `delvewheel
  repair` when `MSVCP140.dll` is needed, so the ARM64 MSVC-linked wheel is
  repaired too;
- install with `python -m pip install dist\hola_nano-<version>-cp310-cp310-win_arm64.whl`.

### ARM64 Python 3.11-3.15: split mode

Use the default stable-ABI build with a cp311+ floor so Python 3.10 ARM64
cannot select a wheel whose backend dependency is unavailable:

```cmd
python -m build --wheel --no-isolation -C skbuild.wheel.py-api=cp311
```

This produces `hola_nano-<version>-cp311-abi3-win_arm64.whl`; pip installs
the matching `nanobind-backend` `win_arm64` wheel for Python 3.11-3.15.

## Optional MinGW/UCRT64 linked build

This is the earlier explicit UCRT64 scheme, selected only when the user
chooses the MinGW/UCRT64 toolchain; it is not part of the default Windows
MSVC/abi3 build. UCRT64 uses nanobind linked mode instead of split mode. It
produces a normal, Python-version-specific wheel (for example
`hola_nano-<version>-cp311-cp311-win_amd64.whl`), not the `cp310-abi3` wheel;
build one per Python minor version if needed.

Requirements:

- MSYS2 with `mingw-w64-ucrt-x86_64-gcc`, `mingw-w64-ucrt-x86_64-cmake` and
  `mingw-w64-ucrt-x86_64-ninja`.
- A standard Windows Python 3.10+ environment (for example, a conda
  environment) and Git.

Put `C:\msys64\ucrt64\bin` first on `PATH` (and use the same toolchain for the
adaptagrams static libraries and the extension). From `cmd.exe`:

```cmd
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
set "CC=C:\msys64\ucrt64\bin\gcc.exe"
set "CXX=C:\msys64\ucrt64\bin\g++.exe"
set CMAKE_GENERATOR=Ninja
python -m build --wheel --no-isolation -C skbuild.wheel.py-api= -C cmake.define.HOLA_NANO_LINKED=ON
```

The two config settings are required:

- `skbuild.wheel.py-api=` empties the default `wheel.py-api = "cp310"` from
  `pyproject.toml` so scikit-build-core emits the normal `cpXXX-cpXXX` tag.
- `cmake.define.HOLA_NANO_LINKED=ON` selects
  `nanobind_add_module(_core NB_STATIC ...)` instead of
  `BACKEND_MODULE nanobind_backend`, and re-enables the MinGW static-runtime
  and stripping flags.

The resulting `_core.cpXXX-win_amd64.pyd` links `python3XX.dll` (matching the
Python ABI), `KERNEL32.dll`, UCRT, and statically links the GCC/C++ runtime
(`libgcc_s_seh-1.dll`, `libstdc++-6.dll` and `libwinpthread-1.dll` are not
needed). It is stripped to only the required exports and does not import
`nanobind_backend` at runtime. `scripts/build_backend.py` inspects the extension's
imports and skips `delvewheel repair` when the wheel only uses system DLLs
and CPython-provided runtime DLLs, so the self-contained UCRT64 wheel does not
need delvewheel while MSVC linked wheels (including Windows ARM64) do.

Note: because project metadata is shared, this linked wheel still declares
`nanobind-backend>=1.0.0`; it is unused by the linked extension and can be
skipped with `pip install --no-deps` if desired.

When switching between MSVC and MinGW toolchains, or after updating the
pinned `third-party/adaptagrams` submodule, remove and rebuild the
adaptagrams install prefix (`build/adaptagrams-install`) and its build
directory (`build/adaptagrams-build`) with the matching compiler; MSVC uses
`*.lib` and MinGW uses `lib*.a`. The top-level CMake reuses
`build/adaptagrams-install` whenever it exists.

## What the aksem branch provides

- C++17-compatible sources, and only the libraries hola-nano links are
  built (`dialect`, `topology`, `cola`, `avoid`, `vpsc`); `libproject` is no
  longer part of the build.
- `libdialect/io.cpp` tolerates CRLF line endings and no longer hides TGLF
  stream reads or state updates inside `COLA_ASSERT`, which Release builds
  compile out.
- `libdialect/faces.cpp` seeds the external-face maximum with
  `std::numeric_limits<double>::lowest()` instead of `min()`, so cyclic
  layouts whose nodes all have x <= 0 do not abort.
- `libdialect/trees.cpp` seeds the positive-side tree root search with
  `std::numeric_limits<double>::lowest()` instead of `min()`, so symmetric
  tree layout can place subtrees at negative lateral coordinates.
- `doHOLAComponents()` in `libdialect/hola.cpp` and `NodeEdgeLookupGuard` in
  `doHOLA`, used for disconnected graphs and node-edge restoration.
- `placeNewNode()` in `libdialect/nodeplacement.cpp` for local incremental
  node placement.
- `libdialect/CMakeLists.txt` keeps the shared `cola` include root and the
  `include` install destination, so `libdialect/io.h` does not shadow the
  system `<io.h>` under MinGW.
- Static libavoid consumers must define `LIBAVOID_NO_DLL`;
  `src/CMakeLists.txt` sets it privately for `_core`.

## Scope and limitations

- Local source builds are supported for MSVC x64 (stable-ABI) and MinGW
  UCRT64 (optional linked-mode).
- Windows wheel builds now target x86_64 (`windows-latest`) and ARM64
  (`windows-11-arm`): ARM64 builds `cp311-abi3` for Python 3.11-3.15 and the
  `cp310-cp310` linked wheel for Python 3.10. Windows source CI runs on x86_64
  `windows-latest` with Python 3.11/3.15 and native ARM64 `windows-11-arm`
  with Python 3.10 (linked mode, NuGet `pythonarm64` 3.10.11).
- Verified with:
  - Visual Studio Build Tools 2026 (MSVC 14.52) + Python 3.11:
    `cp310-abi3` wheel, `153 passed`.
  - The same `cp310-abi3` wheel imports and runs on Python 3.13, 3.14 and
    3.15.
  - MinGW UCRT64 (GCC 16.2) + Python 3.11, linked mode:
    `hola_nano-0.0.6-cp311-cp311-win_amd64.whl`, `153 passed`, no MinGW
    runtime DLLs required.
