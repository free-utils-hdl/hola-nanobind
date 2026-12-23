"""Enhanced Python utilities for hola_nano.

This module provides Pythonic convenience functions and classes
that wrap the core hola_nano C++ bindings with additional functionality.
"""

from __future__ import annotations

import json
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

from hola_nano import _core
from hola_nano._core import Edge, Graph, Node, do_hola, graph_from_tglf_file

# =============================================================================
# Input Validation
# =============================================================================


def validate_dimensions(width: float, height: float, context: str = "") -> None:
    """Validate that node dimensions are positive.

    Args:
        width: Node width to validate.
        height: Node height to validate.
        context: Optional context string for error messages.

    Raises:
        ValueError: If width or height is not positive.
    """
    prefix = f"{context}: " if context else ""
    if width <= 0:
        raise ValueError(f"{prefix}width must be positive, got {width}")
    if height <= 0:
        raise ValueError(f"{prefix}height must be positive, got {height}")


def validate_path(
    path: str | Path, must_exist: bool = True, expected_suffix: str | None = None
) -> Path:
    """Validate a file path.

    Args:
        path: Path to validate.
        must_exist: If True, raise error if file doesn't exist.
        expected_suffix: Expected file extension (e.g., ".tglf").

    Returns:
        Validated Path object.

    Raises:
        FileNotFoundError: If must_exist is True and file doesn't exist.
        ValueError: If expected_suffix is set and doesn't match.
    """
    path = Path(path)
    if must_exist and not path.exists():
        raise FileNotFoundError(f"File not found: {path}")
    if expected_suffix and path.suffix.lower() != expected_suffix.lower():
        raise ValueError(f"Expected {expected_suffix} file, got: {path.suffix}")
    return path


def create_node(
    width: float,
    height: float,
    x: float | None = None,
    y: float | None = None,
) -> Node:
    """Create a new Node with validation.

    This is a validated wrapper around Node.allocate().

    Args:
        width: Node width (must be positive).
        height: Node height (must be positive).
        x: Optional x position.
        y: Optional y position.

    Returns:
        A new Node instance.

    Raises:
        ValueError: If dimensions are not positive.

    Example:
        >>> node = create_node(10, 20)  # Creates node with w=10, h=20
        >>> node = create_node(10, 20, x=50, y=100)  # With position
    """
    validate_dimensions(width, height, context="create_node")
    if x is not None and y is not None:
        return Node.allocate(x, y, width, height)
    return Node.allocate(width, height)


def load_graph(path: str | Path) -> Graph:
    """Load a graph from a TGLF file with path validation.

    Args:
        path: Path to the TGLF file.

    Returns:
        The loaded Graph.

    Raises:
        FileNotFoundError: If the file does not exist.
        ValueError: If the path is not a .tglf file.
    """
    validated_path = validate_path(path, must_exist=True, expected_suffix=".tglf")
    return graph_from_tglf_file(str(validated_path))


def save_svg(graph: Graph, path: str | Path) -> None:
    """Save a graph to an SVG file.

    Args:
        graph: The graph to save.
        path: Output path for the SVG file.
    """
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w") as f:
        f.write(graph.to_svg())


def save_tglf(graph: Graph, path: str | Path, use_external_ids: bool = False) -> None:
    """Save a graph to a TGLF file.

    Args:
        graph: The graph to save.
        path: Output path for the TGLF file.
        use_external_ids: Whether to use external IDs in the output.
    """
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w") as f:
        f.write(graph.to_tglf(use_external_ids))


@contextmanager
def layout_context(graph: Graph):
    """Context manager that saves and restores node positions.

    Useful for experimenting with layouts without losing the original positions.

    Example:
        >>> with layout_context(graph):
        ...     do_hola(graph)
        ...     # positions are restored after the context exits
    """
    graph.push_node_positions()
    try:
        yield graph
    finally:
        graph.pop_node_positions()


def apply_hola(graph: Graph, opts: _core.HolaOpts | None = None) -> Graph:
    """Apply HOLA layout and return the graph (for chaining).

    Args:
        graph: The graph to layout.
        opts: Optional HolaOpts configuration.

    Returns:
        The same graph (for method chaining).
    """
    if opts is not None:
        do_hola(graph, opts)
    else:
        do_hola(graph)
    return graph


def create_graph(*edges: tuple[tuple[float, float], tuple[float, float]]) -> Graph:
    """Create a graph from a list of edge specifications.

    Each edge is specified as ((w1, h1), (w2, h2)) where (w, h) are node dimensions.
    Nodes are created automatically and connected.

    Example:
        >>> g = create_graph(
        ...     ((10, 10), (20, 20)),  # edge from node1 to node2
        ...     ((20, 20), (15, 15)),  # edge from node2 to node3
        ... )

    Args:
        edges: Tuples of ((w1, h1), (w2, h2)) specifying edges.

    Returns:
        A new Graph with the specified structure.

    Raises:
        ValueError: If any node dimensions are not positive.
    """
    g = Graph()
    node_cache = {}

    for i, ((w1, h1), (w2, h2)) in enumerate(edges):
        validate_dimensions(w1, h1, context=f"edge {i} source node")
        validate_dimensions(w2, h2, context=f"edge {i} target node")

        key1 = (w1, h1)
        key2 = (w2, h2)

        if key1 not in node_cache:
            n1 = Node.allocate(w1, h1)
            g.add_node(n1)
            node_cache[key1] = n1
        else:
            n1 = node_cache[key1]

        if key2 not in node_cache:
            n2 = Node.allocate(w2, h2)
            g.add_node(n2)
            node_cache[key2] = n2
        else:
            n2 = node_cache[key2]

        g.add_edge(n1, n2)

    return g


def iter_edges(graph: Graph) -> Iterator[Edge]:
    """Iterate over all edges in the graph.

    Note: This requires accessing the internal edge lookup which may
    not be directly exposed. This is a convenience wrapper.

    Args:
        graph: The graph to iterate.

    Yields:
        Edge objects from the graph.
    """
    # Note: Edge iteration requires getEdgeLookup which may not be exposed
    # This is a placeholder that documents the intended API
    raise NotImplementedError(
        "Edge iteration requires C++ binding support for getEdgeLookup()"
    )


def graph_stats(graph: Graph) -> dict:
    """Get statistics about a graph.

    Args:
        graph: The graph to analyze.

    Returns:
        Dictionary with graph statistics.
    """
    stats = {
        "num_nodes": graph.get_num_nodes(),
        "num_edges": graph.get_num_edges(),
        "is_empty": graph.is_empty(),
        "is_tree": graph.is_tree(),
        "max_degree": graph.get_max_degree(),
        "avg_node_dim": graph.compute_avg_node_dim() if not graph.is_empty() else 0.0,
        "ideal_edge_length": graph.get_iel() if not graph.is_empty() else 0.0,
    }
    return stats


def print_graph_info(graph: Graph) -> None:
    """Print information about a graph.

    Args:
        graph: The graph to describe.
    """
    stats = graph_stats(graph)
    print("Graph Statistics:")
    print(f"  Nodes: {stats['num_nodes']}")
    print(f"  Edges: {stats['num_edges']}")
    print(f"  Is Tree: {stats['is_tree']}")
    print(f"  Max Degree: {stats['max_degree']}")
    print(f"  Avg Node Dimension: {stats['avg_node_dim']:.2f}")
    print(f"  Ideal Edge Length: {stats['ideal_edge_length']:.2f}")


class GraphBuilder:
    """Fluent builder for creating graphs.

    Example:
        >>> g = (GraphBuilder()
        ...     .add_node(10, 10, name='A')
        ...     .add_node(20, 20, name='B')
        ...     .add_edge('A', 'B')
        ...     .build())
    """

    def __init__(self) -> None:
        self._graph: Graph = Graph()
        self._nodes: dict[str | int, Node] = {}

    def add_node(
        self,
        width: float,
        height: float,
        x: float | None = None,
        y: float | None = None,
        name: str | None = None,
    ) -> GraphBuilder:
        """Add a node to the graph.

        Args:
            width: Node width (must be positive).
            height: Node height (must be positive).
            x: Optional x position.
            y: Optional y position.
            name: Optional name for referencing in add_edge.

        Returns:
            Self for method chaining.

        Raises:
            ValueError: If dimensions are not positive.
        """
        validate_dimensions(width, height, context="GraphBuilder.add_node")
        if x is not None and y is not None:
            node = Node.allocate(x, y, width, height)
        else:
            node = Node.allocate(width, height)

        self._graph.add_node(node)

        if name is not None:
            self._nodes[name] = node
        else:
            self._nodes[node.id] = node

        return self

    def add_edge(self, src: str | int | Node, dst: str | int | Node) -> GraphBuilder:
        """Add an edge between two nodes.

        Args:
            src: Source node (by name, ID, or Node object).
            dst: Destination node (by name, ID, or Node object).

        Returns:
            Self for method chaining.

        Raises:
            KeyError: If node name/ID not found.
        """
        if isinstance(src, Node):
            src_node = src
        else:
            src_node = self._nodes[src]

        if isinstance(dst, Node):
            dst_node = dst
        else:
            dst_node = self._nodes[dst]

        self._graph.add_edge(src_node, dst_node)
        return self

    def build(self) -> Graph:
        """Build and return the graph.

        Returns:
            The constructed Graph.
        """
        return self._graph

    def layout(self, opts: _core.HolaOpts | None = None) -> GraphBuilder:
        """Apply HOLA layout to the graph.

        Args:
            opts: Optional layout options.

        Returns:
            Self for method chaining.
        """
        apply_hola(self._graph, opts)
        return self


# Convenience presets for HolaOpts
def compact_layout_opts() -> _core.HolaOpts:
    """Create HolaOpts preset for compact layouts.

    Returns:
        HolaOpts configured for dense, compact layouts.
    """
    opts = _core.HolaOpts()
    opts.nodePaddingScalar = 0.5
    return opts


def spacious_layout_opts() -> _core.HolaOpts:
    """Create HolaOpts preset for spacious, readable layouts.

    Returns:
        HolaOpts configured for well-spaced layouts.
    """
    opts = _core.HolaOpts()
    opts.nodePaddingScalar = 2.0
    return opts


# =============================================================================
# NetworkX Interoperability
# =============================================================================










# =============================================================================
# JSON Import/Export
# =============================================================================












# =============================================================================
# Matplotlib Visualization
# =============================================================================






