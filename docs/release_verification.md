# Release Verification

The repository intentionally does **not** store per-release SHA-256 hashes,
a generated `SHA256SUMS` file, a `build-manifest.json`, or an SBOM. Those are
release-specific audit outputs; hard-coded copies in source control go stale
and are easy to forget.

Users should obtain hashes from the official web/API sources below, or use
the optional reference scripts here to reproduce and record their own
build information.

## Official sources

### PyPI (wheels and sdist)

Every uploaded file has a SHA-256 digest in the PyPI JSON API:

```text
https://pypi.org/pypi/hola-nano/<version>/json
```

Each entry in `urls[]` has `filename` and `digests.sha256`.

### GitHub Releases

GitHub Releases announce the version but do not attach duplicate copies of
the sdist or wheels; all release files are distributed on PyPI. The
auto-generated "Source code (zip/tar.gz)" links are GitHub conveniences,
omit git submodule contents, and are not authoritative project source
archives; use the PyPI sdist instead.

### GitHub Artifact Attestations

GitHub Artifact Attestations are created for the sdist and every wheel.
The wheels are downloaded from PyPI but verify the same way by digest:

```bash
gh attestation verify <downloaded-file> \
  --repo free-utils-hdl/hola-nanobind
```

## Verify a downloaded file against PyPI

```bash
python -m pip download --no-deps hola-nano==<version> -d downloads
python scripts/verify_pypi_hash.py <version> downloads/hola_nano-<version>-<tag>.whl
```

The helper `scripts/verify_pypi_hash.py` fetches PyPI JSON metadata, computes
the local SHA-256, prints both values, and exits non-zero when the file is
missing, not listed for that version, or has a mismatched digest.

`pip` also verifies PyPI digests automatically; the script above is useful
for checking a file downloaded manually or from a mirror.

## Optional: reproducible-build check

A local rebuild is an audit aid, not a guarantee of byte-identical output.
Different compilers, CMake/Ninja versions, runner images or dependency
resolutions can change a wheel. Always use a clean checkout and record the
toolchain you used.

```bash
git clone --depth 1 --branch v<version> \
  https://github.com/free-utils-hdl/hola-nanobind.git rebuild
cd rebuild
git submodule update --init --recursive   # when adaptagrams is a submodule
export SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD)
python -m build --wheel --no-isolation --outdir dist-rebuild
sha256sum dist-rebuild/*.whl
```

Compare the resulting wheel's SHA-256 with the digest published on PyPI for
the same platform and Python ABI tag. If they differ, compare the versions
recorded in your own `build-manifest.json` below with the toolchain used by
the CI run (GitHub Actions job logs/runner image, CMake, compiler, Python,
and dependency versions).

A double-build check can be performed by repeating the build in a second
clean directory with the same `SOURCE_DATE_EPOCH` and tool versions and
comparing the hashes.

## Optional: collecting build information for your own manifest

The project does not produce or publish a `build-manifest.json`. If you want
to record how you rebuilt an artifact, collect the facts below locally (or
from the relevant GitHub Actions job log) into your own JSON or text file:

- **Project version, commit and tag**

  ```bash
  git rev-parse HEAD
  git describe --tags --always
  git show -s --format=%ct HEAD        # SOURCE_DATE_EPOCH
  ```

  Release URL, tag and publish time are also on the GitHub Release page/API.

- **Adaptagrams source**

  ```bash
  git submodule status
  git -C third-party/adaptagrams rev-parse HEAD
  ```

  When rebuilding from an extracted sdist without Git metadata, the
  adaptagrams source is already under `third-party/adaptagrams/`.

- **Python and installed packages**

  ```bash
  python --version
  python -m pip --version
  python -m pip freeze > installed-packages.txt
  python -m pip show delvewheel scikit-build-core nanobind nanobind-backend matplotlib networkx
  ```

- **CMake, Ninja, compiler and OS/architecture**

  ```bash
  cmake --version
  ninja --version
  c++ --version          # or: cl /Bv on Windows, clang --version on macOS
  uname -a               # or: python -c "import platform; print(platform.platform(), platform.machine())"
  xcodebuild -version    # macOS only
  ```

- **Build mode and settings**

  Record the artifact filename/tag (for example `cp310-abi3-win_amd64` or
  `cp311-cp311-win_arm64`), split vs linked mode, any `skbuild`/CMake `-C`
  settings, `SOURCE_DATE_EPOCH`, and that `constraints.txt` was used.

- **Artifact checksums**

  ```bash
  sha256sum file.whl file.tar.gz
  ```

  Windows alternative:

  ```powershell
  Get-FileHash -Algorithm SHA256 file.whl, file.tar.gz
  ```

  Official digests are on the PyPI JSON API (`urls[].digests.sha256`).
  GitHub Releases do not attach release files, so there are no release asset
  digests to compare.

- **CI/runner context**

  GitHub Actions job logs and the run/job API show the workflow ref, event
  tag, runner label and step commands; the job environment exposes
  `ImageOS`/`ImageVersion` and related runner variables.

A manifest format or schema is optional and belongs to the user's own audit
workflow; the project does not maintain one.

## Optional reference: SBOM (CycloneDX JSON)

The project does not require or publish a repository-managed SBOM. The
reference helper is `scripts/make_sbom.py`; install the project and its
runtime dependencies into a venv and run it from the repository root:

```bash
python scripts/make_sbom.py <version>
# optional custom output path:
python scripts/make_sbom.py <version> -o hola-nano-sbom.cdx.json
```

It writes `hola-nano-sbom.cdx.json` (CycloneDX 1.6 JSON) listing installed
Python distributions, their `License-Expression` where available, and an
Adaptagrams component (LGPL-2.1-or-later; short git commit when available).
It reads only the active environment and local repository and performs no
network requests.

Third-party tooling such as `cyclonedx-py`, `syft` or ORT can also be used;
their exact command-line options vary by version.

## Optional reference: generate `SHA256SUMS`

If you want a local checksum manifest for files you downloaded, use:

```bash
cd downloads
LC_ALL=C sha256sum *.whl *.tar.gz | sort -k2 > SHA256SUMS
sha256sum -c SHA256SUMS
```

On Windows PowerShell:

```powershell
Get-ChildItem *.whl, *.tar.gz | Sort-Object Name | ForEach-Object {
  "{0}  {1}" -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(),
    $_.Name
} | Set-Content SHA256SUMS
```

These local files are release-consumer artifacts, not files maintained in
this repository.
