# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- High-level Python API: `HolaGraph`, `HolaNode` and `HolaEdge`, including node
  and edge editing, layout, transforms, SVG/TGLF/JSON I/O, NetworkX conversion,
  validation and automatic node labels.
- `LayoutSession` for position-preserving incremental editing: the first
  `layout()` runs full HOLA unless constructed with `has_layout=True`, later
  calls place new nodes next to their neighbours and re-route edges with
  libavoid, and `relayout()` runs full HOLA again.
- Low-level bindings for Graph, Node, Edge, HolaOpts, ColaOptions, `avoid`
  geometry types, routing helpers, tree/ACA/constraint APIs and local node
  placement (`place_new_node`).
- Low-level routing helpers: `edge_route_points(graph)`,
  `Edge.get_route_points()` and the experimental `libavoid_rect_route()`.
- `hola_nano.utils` with validation helpers, `GraphBuilder`, layout option
  presets, NetworkX conversion, JSON serialization and matplotlib plotting.
- Type stubs (`_core.pyi`, `py.typed`) and expanded test suite.
- CI source test matrices and wheel builds covering Linux x86_64/aarch64,
  macOS Intel/ARM64, Windows x86_64 and Windows ARM64 (abi3 plus Python 3.10
  linked wheel), with optional wheel tests and PyPI trusted-publishing release.
- Project documentation: README API and usage guide, Windows build notes,
  disconnected-graph design note and contributing guidelines.

### Changed

- Built with nanobind via scikit-build-core; CMake automatically clones and
  builds the `aksem` adaptagrams branch as static libraries.
- Produces a `cp310-abi3` stable-ABI wheel per platform (Python 3.10-3.15)
  using nanobind split mode and the runtime `nanobind-backend` dependency.
  Linked mode remains opt-in for native Windows ARM64 Python 3.10 and explicit
  MinGW/UCRT64 builds.
- Requires Python 3.10 or later.
- Windows wheels automatically run `delvewheel repair` through the PEP 517
  backend so `MSVCP140.dll` is vendored into `hola_nano.libs`; MSVC, Linux and
  macOS builds strip unused symbols and export only the Python module entry
  point.
- Uses libdialect's `doHOLAComponents`, `NodeEdgeLookupGuard` and
  `placeNewNode`; disconnected and cyclic graphs are laid out safely and node
  degrees remain consistent after layout.

### Fixed

- Layout of disconnected graphs places each component separately, one ideal
  edge length apart.
- Cyclic graphs whose nodes all have non-positive x coordinates no longer
  abort in `faces.cpp`.
- Symmetric tree layout can place subtrees at negative lateral coordinates.
- `do_hola` restores tree edges removed from shared nodes during peeling, so
  degree counts, `disconnect()`, `remove_node()` and repeated layouts remain
  correct.
