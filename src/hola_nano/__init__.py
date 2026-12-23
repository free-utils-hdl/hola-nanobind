"""hola_nano: Python bindings for HOLA (Human-like Orthogonal Layout Algorithm).

This package provides Python bindings for the HOLA algorithm from the
adaptagrams C++ library.

Example:
    >>> from hola_nano import HolaGraph
    >>> g = HolaGraph()
    >>> a = g.add_node(30, 20, label="A")
    >>> b = g.add_node(30, 20, label="B")
    >>> g.connect(a, b)
    >>> g.layout()
    >>> g.to_svg("output.svg")

For low-level C++ bindings, use:
    >>> from hola_nano import _core
    >>> from hola_nano._core import Graph, Node, do_hola

For utility functions, use:
    >>> from hola_nano import utils
    >>> from hola_nano.utils import plot_graph, to_networkx
"""

from hola_nano.api import HolaEdge, HolaGraph, HolaNode
from hola_nano.session import LayoutSession

__all__ = [
    "HolaEdge",
    "HolaGraph",
    "HolaNode",
    "LayoutSession",
]
