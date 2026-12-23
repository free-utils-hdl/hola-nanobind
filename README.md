# hola-nano

A [nanobind](https://github.com/wjakob/nanobind) port of [hola-graph](https://github.com/shakfu/hola-graph): Python bindings for the HOLA (Human-like Orthogonal Layout Algorithm) from the [adaptagrams](https://github.com/mjwybrow/adaptagrams) C++ library. HOLA produces graph layouts that approximate what a human would create - clean, orthogonal, and aesthetically pleasing.

The Python package is imported as `hola_nano`.

Based on the research paper: [HOLA: Human-like Orthogonal Network Layout](https://skieffer.info/publications/kieffer2016hola.pdf) (Kieffer, Dwyer, Marriott, Wybrow - IEEE TVCG 2016).

## Features

- **HOLA Layout Algorithm**: Produces human-like orthogonal graph layouts
- **Incremental Editing**: `LayoutSession` keeps existing positions stable across edits
- **High-Level API**: `HolaGraph`, `HolaNode`, `HolaEdge` classes with Pythonic interface
- **Low-Level Bindings**: Direct access to C++ classes via `hola_nano._core`
- **File I/O**: Load/save graphs in TGLF format, export to SVG and JSON
- **NetworkX Integration**: Convert between `hola_nano` graphs and NetworkX graphs
- **Matplotlib Visualization**: Plot graphs directly with customizable styling
- **Layout Options**: Configurable via HolaOpts and ColaOptions classes
- **Geometric Types**: Point, Box, Polygon, Rectangle from libavoid

## Installation

Wheels use the stable ABI (`cp310-abi3`), so one wheel per platform supports
Python 3.10-3.15 on Linux x86_64/aarch64, macOS x86_64/arm64 and Windows
x86_64. Native Windows ARM64 Python 3.11-3.15 uses `cp311-abi3-win_arm64`;
Windows ARM64 Python 3.10 uses a version-specific `cp310-cp310-win_arm64`
linked wheel. The abi3 wheels depend on `nanobind-backend` (installed
automatically by pip), which provides the split-mode nanobind runtime.

```sh
pip install hola-nano
```

or

```sh
uv add hola-nano
```

### Building

Requirements:

- Python 3.10+
- C++17 compatible compiler
- CMake 3.26+
- nanobind 3.1+ (split mode / `cp310-abi3`)
- `nanobind-backend` at runtime (installed as a package dependency)

On Windows, x64 wheels are built and tested with MSVC, and `delvewheel repair`
is run automatically by the PEP 517 backend so `MSVCP140.dll` is vendored
into the wheel. The official `nanobind-backend` wheel uses the MSVC ABI tag,
so MinGW/UCRT64 cannot use the default stable-ABI build. All other targets use
the default stable-ABI split mode. Two explicit exceptions use the opt-in
version-specific linked build (`HOLA_NANO_LINKED=ON`): native Windows ARM64
Python 3.10, and MinGW/UCRT64 when selected explicitly. Native Windows ARM64
Python 3.11+ uses stable-ABI split mode with `wheel.py-api=cp311`. See
[docs/windows_support.md](https://github.com/free-utils-hdl/hola-nanobind/blob/main/docs/windows_support.md).

```bash
# Clone the repository with the pinned adaptagrams submodule
git clone --recurse-submodules https://github.com/free-utils-hdl/hola-nanobind.git
cd hola-nanobind

# Build (compiles the pinned adaptagrams submodule automatically;
# exact dependency versions are in constraints.txt)
make
# or
make build

# Run tests to verify installation
make test
```

Or build directly with uv/pip:

```bash
uv build   # Creates wheel and sdist in dist/
pip install .
```

## Quick Start

### Basic Usage (High-Level API)

```python
from hola_nano import HolaGraph

# Create a graph
g = HolaGraph()

# Add nodes (width, height) - returns the created node
a = g.add_node(30, 20, label="A")
b = g.add_node(30, 20, label="B")
c = g.add_node(30, 20, label="C")

# Connect nodes
g.connect(a, b)
g.connect(b, c)

# Apply HOLA layout
g.layout()

# Export to SVG
g.to_svg("graph.svg")

# Access node properties
print(f"Node A position: ({a.x}, {a.y})")
print(f"Node A size: {a.width} x {a.height}")
```

### Loading from File

```python
from hola_nano import HolaGraph

# Load, layout, and export
g = HolaGraph.from_tglf("input.tglf")
g.layout()
g.to_svg("output.svg")

# Iterate over nodes and edges
for node in g.nodes:
    print(f"{node.label}: ({node.x}, {node.y})")

for edge in g.edges:
    print(f"Edge {edge.id}: {edge.source} -> {edge.target}")
```

### Low-Level API (Direct C++ Bindings)

For advanced use cases, access the C++ bindings directly:

```python
from hola_nano._core import Graph, Node, Edge, do_hola, HolaOpts

# Create a graph
g = Graph()

# Add nodes (width, height)
n1 = Node.allocate(30, 20)
n2 = Node.allocate(30, 20)
g.add_node(n1)
g.add_node(n2)
g.add_edge(n1, n2)

# Apply layout with options
opts = HolaOpts()
opts.nodePaddingScalar = 1.5
do_hola(g, opts)

# Export
with open("graph.svg", "w") as f:
    f.write(g.to_svg())
```

#### Advanced Low-Level Routing Helpers

These helpers live in `hola_nano._core` and are intended for advanced
consumers. They do not replace the high-level HOLA workflow.

```python
from hola_nano._core import RouterFlag, edge_route_points, libavoid_rect_route

# g is a low-level hola_nano._core.Graph
g.route(RouterFlag.OrthogonalRouting)

# Route polylines recorded by Graph.route(), keyed by C++ edge ID.
routes = edge_route_points(g)
for edge_id, points in routes.items():
    print(edge_id, points)

# Per-edge access instead of the whole-graph mapping.
for edge_id, edge in g.get_edge_lookup().items():
    print(edge_id, edge.get_route_points())

# Experimental: point-to-point orthogonal routing among rectangle obstacles.
paths = libavoid_rect_route(
    rects=[[20, 0, 100, 80], [220, 0, 300, 80]],
    ends=[[0, 40, 320, 40]],
    crossing_penalty=0.0,
)
```

`edge_route_points()` returns only edges currently present in the graph. Keys
are C++ edge IDs matching `get_edge_lookup()`, and edge IDs remain stable
across repeated layout and routing calls.

`libavoid_rect_route` is a narrow low-level escape hatch, not a general
libavoid wrapper: it supports rectangle obstacles and fixed point endpoints
only. It does not expose pin directions, shape-attached `ConnEnd`s, junctions
or dynamic updates. Use `HolaGraph.route()` for normal node-to-node routing.

### Incremental Editing

`LayoutSession` is a stateful editor. The first `layout()` runs full HOLA by
default; later calls keep existing positions, place new nodes near their
neighbours, and re-route only new edges, edges of moved nodes and edges that now
cross a node, in the style of the session's options. Use `relayout()` to run
full HOLA again.

```python
from hola_nano import LayoutSession

session = LayoutSession()
a = session.add_node(30, 20, label="A")
b = session.add_node(30, 20, label="B")
c = session.add_node(30, 20, label="C")
session.connect(a, b)
session.connect(b, c)
session.layout()                  # full HOLA

d = session.add_node(30, 20, label="D", near=b)
session.connect(b, d)
session.layout()                  # incremental: existing nodes keep positions
session.disconnect(a, b)
session.remove_node(c)
session.layout()                  # incremental routing on the edited graph

session.relayout()                # optional: full HOLA again
session.to_svg("edited.svg")
```

For a graph that already has a layout, pass `has_layout=True` so the first call
is incremental; otherwise the explicit default `has_layout=False` runs HOLA:

```python
session = LayoutSession(existing_graph, has_layout=True)
```

`LayoutSession(..., orthogonal=False)` selects polyline routing for incremental
updates; in that mode every layout re-routes all edges. Incremental layout is
not a partial HOLA pass: new-node placement is a local heuristic (it expands
offsets when all candidates overlap, but does not optimize the global layout),
and existing nodes are not re-optimized. Each incremental orthogonal `layout()`
re-routes edges when `auto_route` is enabled, including after direct
`node.position` changes, and an edgeless first layout keeps `has_layout` false
until HOLA runs on a graph with edges. Node and edge IDs remain stable across
edits and layouts. A node position assigned before the next layout is kept,
except `(0, 0)`, which is the unplaced default; pass explicit `x=0, y=0` to
place a node at the origin.

### NetworkX Integration

```python
import networkx as nx
from hola_nano import utils as pu

# Create from NetworkX graph
nx_graph = nx.karate_club_graph()
g = pu.from_networkx(nx_graph, node_width=25, node_height=25)
pu.apply_hola(g)

# Or get positions for NetworkX visualization
pos = pu.layout_networkx(nx_graph)
nx.draw(nx_graph, pos=pos)
```

### Matplotlib Visualization

```python
from hola_nano import utils as pu
import matplotlib.pyplot as plt

g = pu.load_graph("graph.tglf")
pu.apply_hola(g)

# Display
pu.plot_graph(g, title="My Graph", node_color="lightgreen")
plt.show()

# Or save to file
pu.save_plot(g, "graph.png", dpi=150)
```

### JSON Serialization

```python
from hola_nano import utils as pu

# Export to JSON
json_str = pu.to_json(g)
pu.save_json(g, "graph.json")

# Import from JSON
g = pu.from_json(json_str)
g = pu.load_json("graph.json")
```

## API Reference

### High-Level API (hola_nano)

| Class | Description |
|-------|-------------|
| `HolaGraph` | Main graph class with Pythonic interface |
| `HolaNode` | Node with position, size, and label properties |
| `HolaEdge` | Frozen dataclass representing an edge |
| `LayoutSession` | Stateful editor with position-preserving incremental layout |

#### HolaGraph Methods

```python
# Construction
g = HolaGraph()                     # Create empty graph
g = HolaGraph.from_tglf(path)       # Load from TGLF file

# Adding nodes and edges
node = g.add_node(w, h)             # Add node, returns HolaNode
node = g.add_node(w, h, label="A")  # Add node with label
g.connect(node1, node2)             # Connect two nodes
g.disconnect(node1, node2)          # Remove matching directed edge
g.disconnect(node1, node2, directed=False)  # Remove edge in either direction

# Layout and export
g.layout()                          # Apply HOLA layout
g.layout(opts)                      # Apply with HolaOpts
g.route()                           # Re-route edges without moving nodes
g.route(opts=opts, keep_routes=True)  # Route in layout(opts) style; keep valid routes

# Opt-in: edges leaving the same node side share one line until they diverge
opts = HolaOpts()
opts.singleLinePerSide = True
g.layout(opts)
g.to_svg(path)                      # Export to SVG file
svg_str = g.to_svg(labels=False, corner_radius=0)  # Drawing options
tglf_str = g.to_tglf()              # Get TGLF as string

# Properties
g.nodes                             # List of HolaNode objects
g.edges                             # List of HolaEdge objects
len(g)                              # Number of nodes
```

#### LayoutSession Methods

```python
s = LayoutSession()                 # Or LayoutSession(graph)
s = LayoutSession(graph, has_layout=True)  # Preserve an existing layout

node = s.add_node(w, h, label="A", near=other)  # near= is a placement hint
s.connect(node1, node2)
s.disconnect(node1, node2)          # Returns True if an edge was removed
s.remove_node(node)                 # Removes incident edges too

s.layout()                          # Full on first call, incremental afterwards
s.layout(full=True)                 # Force a full HOLA layout
s.relayout()                        # Full HOLA on the current graph
s.positions                         # {label: (x, y)}
s.dirty / s.has_layout
s.to_svg(path, labels=False, corner_radius=0) / s.to_tglf(path)
```

#### HolaNode Properties

```python
node.id                             # Unique node ID
node.label                          # Node label (auto-generated if not set)
node.x, node.y                      # Center position
node.position                       # (x, y) tuple
node.width, node.height             # Dimensions
node.size                           # (width, height) tuple
```

#### HolaEdge Attributes

```python
edge.id                             # C++ edge ID (unique per process)
edge.source                         # Source HolaNode
edge.target                         # Target HolaNode
edge.route                          # Snapshot of the drawn route points
```

### Low-Level API (hola_nano._core)

| Class | Description |
|-------|-------------|
| `Graph` | C++ graph container |
| `Node` | C++ graph vertex |
| `Edge` | C++ connection between nodes |
| `HolaOpts` | Configuration for HOLA algorithm |
| `ColaOptions` | Configuration for constraint-based layout |

| Function | Description |
|----------|-------------|
| `do_hola(graph, opts=None)` | Apply HOLA layout algorithm |
| `place_new_node(request)` | Local new-node placement helper |
| `graph_from_tglf_file(path)` | Load graph from TGLF file |

### Utility Functions (hola_nano.utils)

```python
# File I/O
load_graph(path)                    # Load from TGLF
save_svg(graph, path)               # Save as SVG
save_tglf(graph, path)              # Save as TGLF
load_json(path) / save_json(g, p)   # JSON I/O

# Graph building
create_node(w, h, x=None, y=None)   # Create validated node
GraphBuilder()                       # Fluent graph construction

# Layout helpers
apply_hola(graph, opts=None)        # Apply layout, return graph
compact_layout_opts()               # Preset for dense layouts
spacious_layout_opts()              # Preset for spread-out layouts
layout_context(graph)               # Context manager for temporary layout

# Analysis
graph_stats(graph)                  # Get statistics dict
print_graph_info(graph)             # Print summary

# NetworkX
to_networkx(graph)                  # Convert to NetworkX
from_networkx(nx_graph)             # Convert from NetworkX
layout_networkx(nx_graph)           # Get HOLA positions for NetworkX

# Visualization
plot_graph(graph, ax=None, ...)     # Plot with matplotlib
save_plot(graph, path, ...)         # Save visualization
plot_comparison(g1, g2, ...)        # Side-by-side comparison
```

## Optional Dependencies

Install with pip for additional features:

```bash
pip install networkx    # For NetworkX integration
pip install matplotlib  # For visualization
```

Or install all optional dependencies:

```bash
pip install hola-nano[all]
```

## Credits

HOLA algorithm authors:
> Steve Kieffer, Tim Dwyer, Kim Marriott, and Michael Wybrow.
> HOLA: Human-like Orthogonal Network Layout.
> IEEE Transactions on Visualization and Computer Graphics, Volume 22, Issue 1, pages 349-358. IEEE, 2016.

This project includes
[free-utils-hdl/adaptagrams](https://github.com/free-utils-hdl/adaptagrams)
as a pinned git submodule on the `aksem` branch, which includes the HOLA
component layout, node-edge restoration and node placement helpers used
here. No local patch files are applied.

This project is a nanobind port of
[hola-graph](https://github.com/shakfu/hola-graph) by Shakeeb Alireza.
Thanks to [Wenzel Jakob](https://github.com/wjakob) for nanobind.

## Release Verification

Release hashes are intentionally not stored in this repository. All release
files (sdist and wheels) are distributed on PyPI; GitHub Releases are
announcements only and do not attach duplicate copies:

```text
https://pypi.org/pypi/hola-nano/<version>/json
https://github.com/free-utils-hdl/hola-nanobind/releases/tag/v<version>
```

GitHub Artifact Attestations (Sigstore-backed build provenance) are created
for the sdist and all wheels, so any file downloaded from PyPI can be verified:

```bash
gh attestation verify <downloaded-file> --repo free-utils-hdl/hola-nanobind
```

Optional local reproducible-build instructions, build-metadata collection
steps, SBOM generation via `scripts/make_sbom.py`, PyPI hash verification via
`scripts/verify_pypi_hash.py`, and local `SHA256SUMS` commands are documented
in [docs/release_verification.md](https://github.com/free-utils-hdl/hola-nanobind/blob/main/docs/release_verification.md).

## License

This project is based on the GNU Affero General Public License, version 3
or any later version (**AGPL-3.0-or-later**), with additional terms under
Section 7 of that license.

See [LICENSE](https://github.com/free-utils-hdl/hola-nanobind/blob/main/LICENSE) for the license text,
[LICENSE_ADDITIONS.md](https://github.com/free-utils-hdl/hola-nanobind/blob/main/LICENSE_ADDITIONS.md) for the Section 7
additional terms, and [NOTICE](https://github.com/free-utils-hdl/hola-nanobind/blob/main/NOTICE) for copyright and third-party
attributions.
