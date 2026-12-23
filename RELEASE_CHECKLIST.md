# Release Checklist

## 1. Before Release

- [ ] Update `pyproject.toml` version, `CHANGELOG.md` and docs; working tree is clean
- [ ] `git submodule update --init --recursive`; adaptagrams submodule is at the intended commit and its source is included in the sdist
- [ ] `constraints.txt` holds exact build/dev dependency versions (no hashes) and is used by CI and `make build`; `uv.lock` is not committed
- [ ] `reuse lint`, lint/format and tests pass
- [ ] License files are complete and shipped in sdist/wheel:
  `LICENSE` (full AGPLv3 text + Section 7 notice), `LICENSE_ADDITIONS.md`,
  `NOTICE`, `LICENSES/*`, `third-party/*.txt`
- [ ] Dependencies are AGPL-compatible; no closed-source blobs; no contradictory logo/trademark clause
- [ ] Source entry point is public and free to access; no hidden server-side logic
  (N/A for network service/container deployments unless deployed that way)

## 2. Publish and CI Gates

- [ ] Create a GitHub Release on `main` with tag `vX.Y.Z` and click **Publish release**
- [ ] Workflow passes: wheel/sdist build, tests, PyPI trusted-publishing upload
- [ ] CI publishes wheels and sdist to PyPI and creates GitHub Artifact Attestations (build provenance) for all wheels and the sdist; GitHub Release has no duplicate file attachments
- [ ] Binaries are stripped, debug symbols do not leak, no undeclared third-party code

## 3. User Verification (No Hashes Maintained in Repo)

- [ ] Users check hashes from the official web/API sources, not from this repository:
  - PyPI JSON: `https://pypi.org/pypi/hola-nano/X.Y.Z/json`
    (`urls[].digests.sha256`); `pip` verifies these automatically
  - GitHub Release page (announcement only, no uploaded assets):
    `https://github.com/free-utils-hdl/hola-nanobind/releases/tag/vX.Y.Z`
  - GitHub Artifact Attestations (created for the sdist and all wheels):
    ```bash
    gh attestation verify <downloaded-artifact> \
      --repo free-utils-hdl/hola-nanobind
    ```
- [ ] User-side reference material lives in
  [docs/release_verification.md](docs/release_verification.md): reproducible-build
  checks, build-metadata collection steps for an optional manifest, SBOM
  generation via `scripts/make_sbom.py`, PyPI hash verification via
  `scripts/verify_pypi_hash.py`, and local `SHA256SUMS` generation; none are
  required CI release gates or maintained repository files.

## Notes

- Do not commit release-specific hashes, `SHA256SUMS`, `build-manifest.json` or SBOM files.
- Release files are published only on PyPI; GitHub Releases carry no duplicate sdist or wheel attachments.
  Hash checks use the official web/API sources; `uv.lock` is not committed and dependencies are constrained by `constraints.txt`.
- Reproducibility checks, build-metadata collection, `scripts/make_sbom.py`,
  `scripts/verify_pypi_hash.py` and local checksum generation are user-side
  reference material in [docs/release_verification.md](docs/release_verification.md),
  not CI release gates.
- Optional governance: separate trademark policy, dual-licensing channel.
