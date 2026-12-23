# Disconnected graphs

Status: fixed upstream in the `aksem` branch of
`free-utils-hdl/adaptagrams`. `doHOLAComponents()` in
`cola/libdialect/hola.cpp` lays out each connected component and places them
left to right; `src/hola_nano/_core.cpp`'s `do_hola` wrapper calls it
directly. `NodeEdgeLookupGuard` in `doHOLA` preserves node edge lookups, so
the old project-side `restoreNodeEdges` workaround and the local patch files
are no longer needed.

Regression tests: `TestDisconnectedLayout` in `tests/test_hola_nano.py`.

## Failure

The first `layout()` of any graph with more than one connected component
fails:

```python
from hola_nano import HolaGraph

g = HolaGraph()
for x in "ABC":
    g.add_node(30, 20, label=x)
g.connect("A", "B")   # C is isolated
g.layout()            # IndexError: map::at
```

The error depends on the graph:

| Graph | Result |
|-|-|
| A-B-C, D isolated | `IndexError: map::at` |
| A-B and C-D | `IndexError: map::at` |
| A<->B plus B-C, D isolated | abort, `routing.cpp:306` (`edgeLookup.size() > 1`) |

Under MSVC, A-B and C-D did not raise. The child process ran until the
test's 60 s timeout killed it. On `windows-latest` with Python 3.9 this took
down the runner (CI run 49734526781). The cause of the MSVC difference was not
traced.

This matters for incremental editing: `disconnect()` or `remove_node()` can
split a graph, and the next `layout()` then crashes.

## Cause

`doHOLA` assumes a connected graph. `peel()` (`peeling.cpp:168`) cuts leaves
from the graph until none remain, and `doHOLA` treats what is left as one
connected core with trees attached. With an isolated node or a second
component, what is left is not one connected core. A tree that `peel()` cuts
away completely leaves a lone root, and an isolated node is never a leaf, so
the result is a set of unconnected nodes.

This is inferred from the code's assumptions and from the per-component
test below. The exact throw site of `map::at` was not traced.

## Solution

Lay out each connected component separately, then place the components side
by side. libdialect has what this needs:

- `Graph::getConnComps()` (`graphs.h:411`) returns one `Graph` per
  component. The component graphs share their `Node` and `Edge` objects with
  the original, so layout positions and routes land in the original.
- `Graph::translate(dx, dy)` (`graphs.cpp:762`) moves nodes and edge routes
  together.
- `Graph::setCorrespondingConstraints(Graph &H)` (`graphs.h:662`) copies the
  calling graph's constraints into `H`, for node pairs that `H` contains.

The original project-side sketch, since moved upstream, was:

```cpp
static void doHOLAByComponent(Graph &g, const HolaOpts &opts) {
    std::vector<Graph_SP> comps = g.getConnComps();
    if (comps.size() <= 1) { doHOLA(g, opts); return; }
    double gap = g.getIEL(), x = 0;
    for (Graph_SP &c : comps) {
        if (c->getNumEdges() > 0) doHOLA(*c, opts);
        BoundingBox b = c->getBoundingBox();
        c->translate(x - b.x, -b.y);
        c->setCorrespondingConstraints(g);
        x += b.w() + gap;
    }
}
```

Requirements:

- `getConnComps()` walks each node's own edge list (`graphs.cpp:400`).
  Before 5c0ff3f those lists were wrong after a layout, so a second layout
  would have split the graph incorrectly. The `restoreNodeEdges` repair must
  run after each per-component `doHOLA`, or once on `g` at the end.
- Without the `setCorrespondingConstraints` call, HOLA's alignment
  constraints are stored only in the component graphs and lost. Later calls
  such as `destress()` would then ignore them.
- A connected graph must keep going through plain `doHOLA(g)`, so its
  layout output does not change.

## Upstream implementation

`aksem`'s `doHOLAComponents(Graph &G, const HolaOpts &holaOpts, Logger *logger)`
differs from the sketch as follows:

- `G.clearAllConstraints()` runs once before the components are laid out,
  matching what `doHOLA` does before copying constraints in.
- Constraints are copied only from components with edges.
- `G.getConnComps()` returns components ordered by ascending smallest node ID.
- `NodeEdgeLookupGuard` saves and restores each node's edge lookup,
  `edgesByOppId` and degree around `doHOLA`, so no project-side
  `restoreNodeEdges` call is needed.
- `G`'s `SepMatrix` gets `setExtraBdryGap(gap / 2)`, as `doHOLA` sets on its
  copy.

Each component computes its own IEL (ideal edge length) inside `doHOLA`. With
mixed node sizes, components can therefore use different edge lengths.

## Prototype results

A Python prototype of the same steps (shared-node component graphs, built
with `add_node(n, False)` and `add_edge(e, False)`, then `do_hola`, then
`Graph.translate`) gave these results:

- All three graphs in the Failure table lay out, twice in a row.
- Node degrees stay correct after both layouts.
- SVG edge paths match the translated node positions.

The prototype did not copy constraints back.

## Tests

- `TestDisconnectedLayout` covers isolated nodes, multiple components, a
  repeat layout, and a graph split by `disconnect()` after a layout.
- Tests place nodes apart, or rely on the `faces.cpp` `lowest()` fix now in
  `aksem`. Without that fix, a cyclic component whose nodes all had x <= 0
  aborted in `faces.cpp`.
