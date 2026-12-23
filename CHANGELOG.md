# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Changed

- Built with nanobind via scikit-build-core; CMake automatically clones and
  builds the `aksem` adaptagrams branch as static libraries.
- Produces a `cp310-abi3` stable-ABI wheel per platform (Python 3.10-3.15)
  using nanobind split mode and the runtime `nanobind-backend` dependency.
  Linked mode remains opt-in for native Windows ARM64 Python 3.10 and explicit
  MinGW/UCRT64 builds.
- Requires Python 3.10 or later.
