#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/set.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <nanobind/trampoline.h>

// hola
#include <libdialect/graphs.h>
#include <libdialect/hola.h>
#include <libdialect/io.h>
#include <libdialect/nodeplacement.h>
#include <libdialect/opts.h>

// aca
#include <libdialect/aca.h>

// extras
#include <libdialect/trees.h>

// to get Avoid::Point and libavoid routing types
#include <libavoid/geomtypes.h>
#include <libavoid/libavoid.h>

// constraints
#include <libdialect/constraints.h>
#include <libcola/compound_constraints.h>

namespace nb = nanobind;

using namespace dialect;

// ---------------------------------------------------------------------------
// Shared-ownership registry
//
// adaptagrams stores Nodes, Edges and Graphs through std::shared_ptr and also
// keeps weak_ptr references between them (Edge -> Node).  nanobind's default
// shared_ptr caster cannot recover the original control block when a Python
// object is passed back into C++, so each conversion would create a fresh
// control block and invalidate those weak_ptrs.  Remember the shared_ptr of
// every object crossing the boundary and recover it on the way back in.
// ---------------------------------------------------------------------------

namespace {

std::unordered_map<const void *, std::weak_ptr<void>> &shared_registry() {
    static std::unordered_map<const void *, std::weak_ptr<void>> registry;
    return registry;
}

template <typename T>
void remember_shared(const std::shared_ptr<T> &ptr) {
    if (ptr) {
        shared_registry()[(const void *) ptr.get()] = ptr;
    }
}

template <typename T>
std::shared_ptr<T> recover_shared(T *ptr) {
    if (!ptr) {
        return nullptr;
    }
    auto &registry = shared_registry();
    auto it = registry.find((const void *) ptr);
    if (it != registry.end()) {
        std::shared_ptr<void> base = it->second.lock();
        if (base) {
            return std::shared_ptr<T>(base, ptr);
        }
    }
    return nullptr;
}

template <typename T>
std::shared_ptr<T> adopt_shared(std::shared_ptr<T> ptr) {
    remember_shared(ptr);
    return ptr;
}

template <typename T>
std::shared_ptr<T> shared_or_recover(T &ref) {
    if (auto ptr = recover_shared<T>(&ref)) {
        return ptr;
    }
    nb::object obj = nb::cast(&ref, nb::rv_policy::reference);
    auto ptr = nanobind::detail::shared_from_python<T>(&ref, obj);
    remember_shared(ptr);
    return ptr;
}

} // namespace

// ---------------------------------------------------------------------------
// HOLA layout and routing helpers
// ---------------------------------------------------------------------------

// Move the first segment of an orthogonal route sideways onto n, if it is
// outside the node.
static void clampRouteStart(std::vector<Avoid::Point> &route, const Node &n) {
    BoundingBox b = n.getBoundingBox();
    const bool horizontal = std::fabs(route[0].y - route[1].y) < 1e-6;
    const double at = horizontal ? route[0].y : route[0].x;
    const double to = horizontal ? std::min(std::max(at, b.y), b.Y)
                                 : std::min(std::max(at, b.x), b.X);
    if (to == at) {
        return;
    }
    (horizontal ? route[0].y : route[0].x) = to;
    (horizontal ? route[1].y : route[1].x) = to;
}

// doHOLA routes with padded Nodes, so nudging can leave a route end in the
// padding, outside a thin Node.
static void clampRouteEnds(Graph &g) {
    for (const auto &p : g.getEdgeLookup()) {
        std::vector<Avoid::Point> route = p.second->getRoute();
        if (route.size() < 2) {
            continue;
        }
        clampRouteStart(route, *p.second->getSourceEnd());
        std::reverse(route.begin(), route.end());
        clampRouteStart(route, *p.second->getTargetEnd());
        std::reverse(route.begin(), route.end());
        p.second->setRoute(route);
    }
}

static void doHOLAWithRouteFix(Graph &g, const HolaOpts &opts,
                               Logger *logger = nullptr) {
    doHOLAComponents(g, opts, logger);
    clampRouteEnds(g);
}

// ---------------------------------------------------------------------------
// Trampoline classes for Python-side overrides
// ---------------------------------------------------------------------------

struct PySepMatrix : dialect::SepMatrix {
    NB_TRAMPOLINE(dialect::SepMatrix);

    explicit PySepMatrix(const dialect::SepMatrix &o) : dialect::SepMatrix(o) {}
    PySepMatrix(const PySepMatrix &o) : dialect::SepMatrix(o) {}

    std::string toString() const override { NB_OVERRIDE(toString); }
    void markAllSubConstraintsAsInactive() override {
        NB_OVERRIDE(markAllSubConstraintsAsInactive);
    }
    void updatePosition(const vpsc::Dim a0) override {
        NB_OVERRIDE(updatePosition, a0);
    }
    void updateVarIDsWithMapping(const cola::VariableIDMap &a0,
                                 bool a1) override {
        NB_OVERRIDE(updateVarIDsWithMapping, a0, a1);
    }
    bool subConstraintsRemaining() const override {
        NB_OVERRIDE(subConstraintsRemaining);
    }
    void markCurrSubConstraintAsActive(const bool a0) override {
        NB_OVERRIDE(markCurrSubConstraintAsActive, a0);
    }
    void printCreationCode(FILE *a0) const override {
        NB_OVERRIDE(printCreationCode, a0);
    }
};

struct PyPolygonInterface : Avoid::PolygonInterface {
    NB_TRAMPOLINE(Avoid::PolygonInterface);

    explicit PyPolygonInterface(const Avoid::PolygonInterface &o)
        : Avoid::PolygonInterface(o) {}
    PyPolygonInterface(const PyPolygonInterface &o)
        : Avoid::PolygonInterface(o) {}

    void clear() override { NB_OVERRIDE_PURE(clear); }
    bool empty() const override { NB_OVERRIDE_PURE(empty); }
    size_t size() const override { NB_OVERRIDE_PURE(size); }
    int id() const override { NB_OVERRIDE_PURE(id); }
    const Avoid::Point &at(size_t index) const override {
        NB_OVERRIDE_PURE(at, index);
    }
};

struct PyPolygon : Avoid::Polygon {
    NB_TRAMPOLINE(Avoid::Polygon);

    explicit PyPolygon(const Avoid::Polygon &o) : Avoid::Polygon(o) {}
    PyPolygon(const PyPolygon &o) : Avoid::Polygon(o) {}

    void clear() override { NB_OVERRIDE(clear); }
    bool empty() const override { NB_OVERRIDE(empty); }
    size_t size() const override { NB_OVERRIDE(size); }
    int id() const override { NB_OVERRIDE(id); }
    const Avoid::Point &at(size_t index) const override {
        NB_OVERRIDE(at, index);
    }
};

struct PyReferencingPolygon : Avoid::ReferencingPolygon {
    NB_TRAMPOLINE(Avoid::ReferencingPolygon);

    explicit PyReferencingPolygon(const Avoid::ReferencingPolygon &o)
        : Avoid::ReferencingPolygon(o) {}
    PyReferencingPolygon(const PyReferencingPolygon &o)
        : Avoid::ReferencingPolygon(o) {}

    void clear() override { NB_OVERRIDE(clear); }
    bool empty() const override { NB_OVERRIDE(empty); }
    size_t size() const override { NB_OVERRIDE(size); }
    int id() const override { NB_OVERRIDE(id); }
    const Avoid::Point &at(size_t index) const override {
        NB_OVERRIDE(at, index);
    }
};

struct PyRectangle : Avoid::Rectangle {
    NB_TRAMPOLINE(Avoid::Rectangle);

    explicit PyRectangle(const Avoid::Rectangle &o) : Avoid::Rectangle(o) {}
    PyRectangle(const PyRectangle &o) : Avoid::Rectangle(o) {}

    void clear() override { NB_OVERRIDE(clear); }
    bool empty() const override { NB_OVERRIDE(empty); }
    size_t size() const override { NB_OVERRIDE(size); }
    int id() const override { NB_OVERRIDE(id); }
    const Avoid::Point &at(size_t index) const override {
        NB_OVERRIDE(at, index);
    }
};

// ---------------------------------------------------------------------------
// Module definition
// ---------------------------------------------------------------------------

NB_MODULE(_core, m) {
    m.attr("__doc__") =
        "hola_nano._core: C++ bindings for HOLA (Human-like Orthogonal "
        "Layout Algorithm) from adaptagrams.";

    //------------------------------------------------------------------------
    // libdialect/graphs.h

    m.def("graph_from_tglf_file", &buildGraphFromTglfFile,
          "build graph from .tglf file", nb::arg("path"));

    m.def("do_hola",
          [](dialect::Graph &g, const HolaOpts &h) {
              doHOLAWithRouteFix(g, h);
          },
          "layout a graph with options", nb::arg("graph"), nb::arg("opts"));
    m.def("do_hola",
          [](dialect::Graph &g, const HolaOpts &h, Logger *l) {
              doHOLAWithRouteFix(g, h, l);
          },
          "layout a graph with options", nb::arg("graph"), nb::arg("opts"),
          nb::arg("logger").none());
    m.def("do_hola",
          [](dialect::Graph &g) { doHOLAWithRouteFix(g, HolaOpts()); },
          "layout a graph", nb::arg("graph"));

    nb::class_<Graph>(m, "Graph",
                      "The Graph class represents graphs consisting of nodes "
                      "and edges.")
        .def(nb::init<>())
        .def(nb::init<const Graph &>())
        .def_rw("debug_output_path", &Graph::m_debugOutputPath)
        .def_rw("projection_debug_level", &Graph::m_projectionDebugLevel)
        .def("add_node",
             [](Graph &g, Node &node, bool take_ownership) -> void {
                 g.addNode(shared_or_recover(node), take_ownership);
             },
             "add node", nb::arg("node"), nb::arg("take_ownership") = true)
        .def("add_node",
             [](Graph &g, double w, double h) -> Node_SP {
                 return adopt_shared(g.addNode(w, h));
             },
             "add node (w, h)", nb::arg("w"), nb::arg("h"))
        .def("add_node",
             [](Graph &g, double x, double y, double w, double h) -> Node_SP {
                 return adopt_shared(g.addNode(x, y, w, h));
             },
             "add node (x, y, w, h)", nb::arg("x"), nb::arg("y"), nb::arg("w"),
             nb::arg("h"))
        .def("add_edge",
             [](Graph &g, Edge &edge, bool take_ownership) -> void {
                 g.addEdge(shared_or_recover(edge), take_ownership);
             },
             "add edge from edge instance", nb::arg("edge"),
             nb::arg("take_ownership") = true)
        .def("add_edge",
             [](Graph &g, Node &src, Node &dst) -> Edge_SP {
                 return adopt_shared(
                     g.addEdge(shared_or_recover(src), shared_or_recover(dst)));
             },
             "add edge from (src node, dst node)", nb::arg("src"),
             nb::arg("dst"))
        .def("get_node",
             [](Graph &g, id_type id) -> Node_SP {
                 return adopt_shared(g.getNode(id));
             },
             "get node from id", nb::arg("id"))
        .def("get_nodemap",
             [](Graph &g) {
                 NodesById nodes = g.getNodeLookup();
                 for (auto &kv : nodes) {
                     remember_shared(kv.second);
                 }
                 return nodes;
             },
             "get map of nodes by id")
        .def("to_tglf", &Graph::writeTglf, "returns tglf string",
             nb::arg("use_external_ids") = false)
        .def("to_svg", &Graph::writeSvg, "returns svg string",
             nb::arg("use_external_ids") = false)
        .def("assign",
             [](Graph &self, const Graph &other) -> Graph & {
                 return self = other;
             },
             "Copy-assignment operator.", nb::arg("other"))
        .def("get_max_degree", &Graph::getMaxDegree,
             "Reports the maximum degree of any Node in this Graph.")
        .def("has_node", &Graph::hasNode,
             "Returns true if this Graph has a Node of the given ID.",
             nb::arg("id"))
        .def("has_edge", &Graph::hasEdge,
             "Returns true if this Graph has an Edge of the given ID.",
             nb::arg("id"))
        .def("sever_edge", &Graph::severEdge, "Sever an Edge in this Graph.",
             nb::arg("edge"))
        .def("sever_node", &Graph::severNode,
             "Sever all the Edges incident to a Node in this Graph.",
             nb::arg("node"))
        .def("remove_node", &Graph::removeNode,
             "Remove a Node from this Graph.", nb::arg("node"))
        .def("sever_remove_node",
             static_cast<void (Graph::*)(const Node &)>(
                 &Graph::severAndRemoveNode),
             "Convenience method to completely remove a Node from the Graph.",
             nb::arg("node"))
        .def("sever_remove_node",
             static_cast<void (Graph::*)(id_type)>(
                 &Graph::severAndRemoveNode),
             "Convenience method to completely remove a Node from the Graph.",
             nb::arg("nodeID"))
        .def("get_num_nodes", &Graph::getNumNodes,
             "Say how many Nodes there are in this Graph.")
        .def("get_num_edges", &Graph::getNumEdges,
             "Say how many Edges there are in this Graph.")
        .def("is_empty", &Graph::isEmpty,
             "Say whether the Graph is empty, meaning that it has no Nodes.")
        .def("is_tree", &Graph::isTree, "Say whether the Graph is a tree.")
        .def("compute_avg_node_dim", &Graph::computeAvgNodeDim,
             "Compute the average of all heights and widths of Nodes in this "
             "Graph.")
        .def("get_iel", &Graph::getIEL,
             "Read the ideal edge length of this Graph.")
        .def("recompute_iel", &Graph::recomputeIEL,
             "Recompute, store, and return the Graph's ideal edge length.")
        .def("rotate_90cw", [](Graph &o) -> void { o.rotate90cw(); },
             "Rotate the layout 90 degrees clockwise.")
        .def("rotate_90cw",
             static_cast<void (Graph::*)(ColaOptions *)>(&Graph::rotate90cw),
             "Rotate the layout and the constraints 90 degrees clockwise.",
             nb::arg("opts").none())
        .def("rotate_90acw", [](Graph &o) -> void { o.rotate90acw(); },
             "Rotate the layout 90 degrees anticlockwise.")
        .def("rotate_90acw",
             static_cast<void (Graph::*)(ColaOptions *)>(&Graph::rotate90acw),
             "Rotate the layout and the constraints 90 degrees anticlockwise.",
             nb::arg("opts").none())
        .def("rotate_180", static_cast<void (Graph::*)()>(&Graph::rotate180),
             "Rotate the layout and the constraints 180 degrees.")
        .def("translate", &Graph::translate,
             "Translate the entire layout by a given amount in each dimension.",
             nb::arg("dx"), nb::arg("dy"))
        .def("put_in_base_position", &Graph::putInBasePosition,
             "Put the Graph into a basic position useful for making unit test "
             "inputs.")
        .def("destress",
             static_cast<void (Graph::*)(const ColaOptions &)>(&Graph::destress),
             "Reduce stress via libcola's gradient-descent procedures.",
             nb::arg("opts"))
        .def("destress", static_cast<void (Graph::*)()>(&Graph::destress),
             "Convenience method to destress with default options.")
        .def("solidify_aligned_edges", &Graph::solidifyAlignedEdges,
             "Add Nodes to represent aligned Edges in one dimension, "
             "constraining them to stay aligned.",
             nb::arg("dim"), nb::arg("opts"))
        .def("make_feasible", &Graph::makeFeasible,
             "Make feasible. This means that, among those constraints that "
             "offer alternatives, we look for satisfiable alternatives in "
             "order of increasing cost (cost = separation violation).",
             nb::arg("opts"))
        .def("project",
             [](Graph &o, const ColaOptions &a0, const vpsc::Dim &a1) -> int {
                 return o.project(a0, a1);
             },
             "Project onto cola constraints.", nb::arg("opts"),
             nb::arg("dim"))
        .def("project",
             static_cast<int (Graph::*)(const ColaOptions &, vpsc::Dim, int)>(
                 &Graph::project),
             "Project onto cola constraints.", nb::arg("opts"),
             nb::arg("dim"), nb::arg("accept"))
        .def("push_node_positions", &Graph::pushNodePositions,
             "Save node positions on internal stack.")
        .def("pop_node_positions", &Graph::popNodePositions,
             "Restore node positions from internal stack.")
        .def("set_edge_thickness", &Graph::setEdgeThickness,
             "Set the edge thickness.", nb::arg("t"))
        .def("get_edge_thickness", &Graph::getEdgeThickness,
             "Get the edge thickness.")
        .def("pad_all_nodes", &Graph::padAllNodes, "Add padding to all nodes.",
             nb::arg("dw"), nb::arg("dh"))
        .def("set_poses_in_corresp_nodes", &Graph::setPosesInCorrespNodes,
             "Update positions of Nodes in a given Graph to equal those of the "
             "corresponding Nodes (same ID) in this Graph.",
             nb::arg("H"))
        .def("__repr__",
             [](const Graph &g) {
                 return "<hola_nano.Graph with " +
                        std::to_string(g.getNumNodes()) + " nodes and " +
                        std::to_string(g.getNumEdges()) + " edges>";
             })
        .def("__str__",
             [](const Graph &g) {
                 return "Graph(" + std::to_string(g.getNumNodes()) +
                        " nodes, " + std::to_string(g.getNumEdges()) + " edges)";
             })
        .def("__len__", &Graph::getNumNodes,
             "Return the number of nodes in the graph.")
        .def("get_nodes",
             [](Graph &g) {
                 auto nodes = g.getNodeLookup();
                 std::vector<Node_SP> nodeList;
                 for (auto &pair : nodes) {
                     remember_shared(pair.second);
                     nodeList.push_back(pair.second);
                 }
                 return nodeList;
             },
             "Return a list of all nodes in the graph.")
        .def("__contains__",
             [](Graph &g, unsigned int id) { return g.hasNode(id); },
             "Check if a node with the given ID exists in the graph.",
             nb::arg("id"))
        .def("__iter__",
             [](Graph &g) -> nb::object {
                 nb::list list;
                 for (auto &pair : g.getNodeLookup()) {
                     remember_shared(pair.second);
                     list.append(pair.second);
                 }
                 return nb::steal(PyObject_GetIter(list.ptr()));
             },
             "Iterate over all nodes in the graph.")
        .def("add_nodes",
             [](Graph &g, const std::vector<Node *> &nodes) {
                 for (auto *node : nodes) {
                     g.addNode(shared_or_recover(*node), true);
                 }
             },
             "Add multiple nodes to the graph.", nb::arg("nodes"))
        .def("clear",
             [](Graph &g) {
                 auto nodes = g.getNodeLookup();
                 std::vector<unsigned int> nodeIds;
                 for (auto &pair : nodes) {
                     nodeIds.push_back(pair.first);
                 }
                 for (auto id : nodeIds) {
                     g.severAndRemoveNode(id);
                 }
             },
             "Remove all nodes and edges from the graph.");

    nb::class_<Node>(m, "Node")
        .def_static("allocate",
                    [](double w, double h) -> Node_SP {
                        return adopt_shared(Node::allocate(w, h));
                    },
                    "allocate width, height", nb::arg("w"), nb::arg("h"))
        .def_static("allocate",
                    [](double x, double y, double w, double h) -> Node_SP {
                        return adopt_shared(Node::allocate(x, y, w, h));
                    },
                    "allocate width, height", nb::arg("x"), nb::arg("y"),
                    nb::arg("w"), nb::arg("h"))
        .def_prop_ro("id", &Node::id,
                     "Access the unique ID of a given instance.")
        .def("get_dimensions", &Node::getDimensions,
             "return width and height")
        .def("get_degree", &Node::getDegree,
             "Check the degree (number of incident Edges) of the Node.")
        .def("set_centre", &Node::setCentre, "set centre pos", nb::arg("cx"),
             nb::arg("cy") = 10)
        .def("translate", &Node::translate, "adjust centre pos", nb::arg("dx"),
             nb::arg("dy"))
        .def("set_graph", &Node::setGraph,
             "Tell the Node which Graph it belongs to.", nb::arg("graph"))
        .def("get_graph", &Node::getGraph,
             "Access the Graph to which the Node belongs.",
             nb::rv_policy::reference_internal)
        .def("remove_edge", &Node::removeEdge, "Remove an incident Edge.",
             nb::arg("edge"))
        .def("copy_geometry", &Node::copyGeometry,
             "Give this Node the same coordinates and dimensions as another.",
             nb::arg("other"))
        .def("copy_other_ghost_properties", &Node::copyOtherGhostProperties,
             "Copy other properties of Ghost nodes besides geometry.",
             nb::arg("other"))
        .def("get_bounding_box", &Node::getBoundingBox,
             "Get the bounding box for this Node.")
        .def("get_boundary_compass_pt", &Node::getBoundaryCompassPt,
             "Get the point on the boundary of this Node in a given direction "
             "from its centre.",
             nb::arg("dir"))
        .def("get_centre", &Node::getCentre,
             "Get the centre coordinates of the node.")
        .def("set_external_id", &Node::setExternalId,
             "Set an externally-determined ID -- useful for TGLF and others.",
             nb::arg("id"))
        .def("get_external_id", &Node::getExternalId, "Get the external ID.")
        .def("set_dims", &Node::setDims, "Set the dimensions of the node.",
             nb::arg("w"), nb::arg("h"))
        .def("set_bounding_box", &Node::setBoundingBox,
             "Set the bounding box of the node which sets both the dimensions "
             "and the centre point.",
             nb::arg("x"), nb::arg("X"), nb::arg("y"), nb::arg("Y"))
        .def("add_padding", &Node::addPadding,
             "Add padding to the node's dimensions.", nb::arg("dw"),
             nb::arg("dh"))
        .def("is_root", &Node::isRoot,
             "Check whether this Node has been marked as being a root -- "
             "useful when working with trees, and can be safely ignored when "
             "working with other sorts of graphs.")
        .def("set_is_root", &Node::setIsRoot,
             "Say whether this Node is a root.", nb::arg("isRoot"))
        .def("__repr__",
             [](const Node &n) {
                 auto dims = n.getDimensions();
                 return "<hola_nano.Node id=" + std::to_string(n.id()) +
                        " w=" + std::to_string(dims.first) + " h=" +
                        std::to_string(dims.second) + ">";
             })
        .def("__str__", [](const Node &n) {
            auto centre = n.getCentre();
            auto dims = n.getDimensions();
            return "Node " + std::to_string(n.id()) + " at (" +
                   std::to_string(static_cast<int>(centre.x)) + ", " +
                   std::to_string(static_cast<int>(centre.y)) + ") size " +
                   std::to_string(static_cast<int>(dims.first)) + "x" +
                   std::to_string(static_cast<int>(dims.second));
        });

    nb::class_<Edge>(m, "Edge")
        .def(nb::init<const Edge &>())
        .def_static("allocate",
                    [](Node &src, Node &tgt) -> Edge_SP {
                        return adopt_shared(Edge::allocate(
                            shared_or_recover(src), shared_or_recover(tgt)));
                    },
                    "allocate edge from src node to dst node", nb::arg("src"),
                    nb::arg("dst"))
        .def("id", &Edge::id, "Access the unique ID of this instance.")
        .def("set_graph", &Edge::setGraph,
             "Tell the Edge which Graph it belongs to.", nb::arg("graph"))
        .def("sever", &Edge::sever,
             "Sever this Edge, i.e. remove it from the Nodes to which it is "
             "attached.")
        .def("get_bounding_box", &Edge::getBoundingBox,
             "Get the bounding box for the edge, including its end points and "
             "route points.")
        .def("__repr__",
             [](const Edge &e) {
                 return "<hola_nano.Edge id=" + std::to_string(e.id()) + ">";
             })
        .def("__str__", [](const Edge &e) {
            return "Edge " + std::to_string(e.id());
        });


    nb::class_<BoundingBox>(m, "BoundingBox",
                            "A bounding box, given by the extreme "
                            "coordinates.")
        .def(nb::init<double, double, double, double>(), nb::arg("x"),
             nb::arg("X"), nb::arg("y"), nb::arg("Y"))
        .def(nb::init<>())
        .def(nb::init<const BoundingBox &>())
        .def_rw("x", &BoundingBox::x)
        .def_rw("X", &BoundingBox::X)
        .def_rw("y", &BoundingBox::y)
        .def_rw("Y", &BoundingBox::Y)
        .def("__iadd__",
             static_cast<BoundingBox &(BoundingBox::*)(const BoundingBox &)>(
                 &BoundingBox::operator+=),
             "Adding two bounding boxes returns the bounding box of their "
             "union.",
             nb::rv_policy::automatic, nb::arg("rhs"))
        .def("repr",
             static_cast<std::string (BoundingBox::*)() const>(
                 &BoundingBox::repr),
             "Write a simple representation of the bounding box.")
        .def("w",
             static_cast<double (BoundingBox::*)() const>(&BoundingBox::w),
             "Get the width of the box.")
        .def("h",
             static_cast<double (BoundingBox::*)() const>(&BoundingBox::h),
             "Get the height of the box.")
        .def("getInterval",
             static_cast<std::pair<double, double> (BoundingBox::*)(
                 vpsc::Dim)>(&BoundingBox::getInterval),
             "Get the interval in a given dimension.", nb::arg("dim"))
        .def("centre",
             static_cast<Avoid::Point (BoundingBox::*)() const>(
                 &BoundingBox::centre),
             "Get the centre of the box.")
        .def("buildSideSegment",
             static_cast<LineSegment_SP (BoundingBox::*)(CardinalDir) const>(
                 &BoundingBox::buildSideSegment),
             "Build a LineSegment representing a side of the box.",
             nb::arg("side"))
        .def("perimeter",
             static_cast<double (BoundingBox::*)() const>(
                 &BoundingBox::perimeter),
             "Compute the perimeter of the box.");

    nb::class_<ColaOptions>(m, "ColaOptions",
                            "Provides a simple way to set any or all of the "
                            "various optional arguments to libcola layout "
                            "methods.")
        .def(nb::init<>())
        .def(nb::init<const ColaOptions &>())
        .def_rw("idealEdgeLength", &ColaOptions::idealEdgeLength)
        .def_rw("preventOverlaps", &ColaOptions::preventOverlaps)
        .def_rw("solidifyAlignedEdges", &ColaOptions::solidifyAlignedEdges)
        .def_rw("solidEdgeExemptions", &ColaOptions::solidEdgeExemptions)
        .def_rw("xAxis", &ColaOptions::xAxis)
        .def_rw("yAxis", &ColaOptions::yAxis)
        .def_rw("makeFeasible", &ColaOptions::makeFeasible)
        .def_rw("makeFeasible_xBorder", &ColaOptions::makeFeasible_xBorder)
        .def_rw("makeFeasible_yBorder", &ColaOptions::makeFeasible_yBorder)
        .def_rw("useNeighbourStress", &ColaOptions::useNeighbourStress)
        .def_rw("nbrStressIELScalar", &ColaOptions::nbrStressIELScalar)
        .def_rw("useMajorization", &ColaOptions::useMajorization)
        .def_rw("useScaling", &ColaOptions::useScaling)
        .def_rw("ccs", &ColaOptions::ccs)
        .def_rw("nodeClusters", &ColaOptions::nodeClusters)
        .def_rw("eLengths", &ColaOptions::eLengths);

    nb::class_<HolaOpts>(m, "HolaOpts",
                         "Configuration options for the HOLA layout "
                         "algorithm.")
        .def(nb::init<>())
        .def_rw("defaultTreeGrowthDir", &HolaOpts::defaultTreeGrowthDir)
        .def_rw("treeLayoutScalar_nodeSep", &HolaOpts::treeLayoutScalar_nodeSep)
        .def_rw("treeLayoutScalar_rankSep", &HolaOpts::treeLayoutScalar_rankSep)
        .def_rw("preferConvexTrees", &HolaOpts::preferConvexTrees)
        .def_rw("peeledTreeRouting", &HolaOpts::peeledTreeRouting)
        .def_rw("wholeTreeRouting", &HolaOpts::wholeTreeRouting)
        .def_rw("orthoHubAvoidFlatTriangles",
                &HolaOpts::orthoHubAvoidFlatTriangles)
        .def_rw("useACAforLinks", &HolaOpts::useACAforLinks)
        .def_rw("routingScalar_crossingPenalty",
                &HolaOpts::routingScalar_crossingPenalty)
        .def_rw("routingScalar_segmentPenalty",
                &HolaOpts::routingScalar_segmentPenalty)
        .def_rw("singleLinePerSide", &HolaOpts::singleLinePerSide)
        .def_rw("treePlacement_favourCardinal",
                &HolaOpts::treePlacement_favourCardinal)
        .def_rw("treePlacement_favourExternal",
                &HolaOpts::treePlacement_favourExternal)
        .def_rw("treePlacement_favourIsolation",
                &HolaOpts::treePlacement_favourIsolation)
        .def_rw("expansion_doCostlierDimensionFirst",
                &HolaOpts::expansion_doCostlierDimensionFirst)
        .def_rw("expansion_estimateMethod",
                &HolaOpts::expansion_estimateMethod)
        .def_rw("do_near_align", &HolaOpts::do_near_align)
        .def_rw("align_reps", &HolaOpts::align_reps)
        .def_rw("nearAlignScalar_kinkWidth",
                &HolaOpts::nearAlignScalar_kinkWidth)
        .def_rw("nearAlignScalar_scope", &HolaOpts::nearAlignScalar_scope)
        .def_rw("nodePaddingScalar", &HolaOpts::nodePaddingScalar)
        .def_rw("preferredAspectRatio", &HolaOpts::preferredAspectRatio)
        .def_rw("preferredTreeGrowthDir", &HolaOpts::preferredTreeGrowthDir)
        .def_rw("putUlcAtOrigin", &HolaOpts::putUlcAtOrigin);

    //------------------------------------------------------------------------
    // libavoid/geomtypes.h

    nb::module_ avoid =
        m.def_submodule("avoid",
                        "libavoid geometric types for obstacle avoidance "
                        "routing.");

    nb::class_<Avoid::Point>(avoid, "Point",
                             "The Point class defines a point in the plane.")
        .def(nb::init<double, double>(), nb::arg("x") = 0.0,
             nb::arg("y") = 0.0)
        .def(nb::init<const Avoid::Point &>())
        .def_rw("x", &Avoid::Point::x)
        .def_rw("y", &Avoid::Point::y)
        .def_rw("id", &Avoid::Point::id)
        .def_rw("vn", &Avoid::Point::vn)
        .def("__eq__",
             static_cast<bool (Avoid::Point::*)(const Avoid::Point &) const>(
                 &Avoid::Point::operator==),
             "Comparison operator. Returns true if at same position.",
             nb::arg("rhs"))
        .def("equals",
             [](const Avoid::Point &o, const Avoid::Point &a0) -> bool {
                 return o.equals(a0);
             },
             "Comparison operator. Returns true if at same position.",
             nb::arg("rhs"))
        .def("equals",
             static_cast<bool (Avoid::Point::*)(const Avoid::Point &,
                                                double) const>(
                 &Avoid::Point::equals),
             "Comparison operator. Returns true if at same position, or at "
             "effectively the same position for a given value of epsilon.",
             nb::arg("rhs"), nb::arg("epsilon"))
        .def("__ne__",
             static_cast<bool (Avoid::Point::*)(const Avoid::Point &) const>(
                 &Avoid::Point::operator!=),
             "Comparison operator. Returns true if at different positions.",
             nb::arg("rhs"))
        .def("__getitem__",
             static_cast<double &(Avoid::Point::*)(const size_t)>(
                 &Avoid::Point::operator[]),
             "Returns the x or y value of the point, given the dimension.",
             nb::arg("dimension"))
        .def("__add__",
             static_cast<Avoid::Point (Avoid::Point::*)(const Avoid::Point &)
                             const>(&Avoid::Point::operator+),
             "Vector addition.", nb::arg("rhs"))
        .def("__sub__",
             static_cast<Avoid::Point (Avoid::Point::*)(const Avoid::Point &)
                             const>(&Avoid::Point::operator-),
             "Vector subtraction.", nb::arg("rhs"))
        .def("assign",
             static_cast<Avoid::Point &(Avoid::Point::*)(const Avoid::Point &)>(
                 &Avoid::Point::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<Avoid::Box>(avoid, "Box",
                           "A bounding box, represented by the top-left and "
                           "bottom-right corners.")
        .def(nb::init<>())
        .def_rw("min", &Avoid::Box::min)
        .def_rw("max", &Avoid::Box::max)
        .def("length",
             static_cast<double (Avoid::Box::*)(size_t) const>(
                 &Avoid::Box::length),
             "Length of the box in a given dimension.", nb::arg("dimension"))
        .def("width",
             static_cast<double (Avoid::Box::*)() const>(&Avoid::Box::width),
             "Get the width of the box.")
        .def("height",
             static_cast<double (Avoid::Box::*)() const>(&Avoid::Box::height),
             "Get the height of the box.");

    nb::class_<Avoid::PolygonInterface, PyPolygonInterface>(
        avoid, "PolygonInterface",
        "A common interface used by the Polygon classes.")
        .def(nb::init<>())
        .def(nb::init<const Avoid::PolygonInterface &>())
        .def("clear",
             static_cast<void (Avoid::PolygonInterface::*)()>(
                 &Avoid::PolygonInterface::clear),
             "Resets this to the empty polygon.")
        .def("empty",
             static_cast<bool (Avoid::PolygonInterface::*)() const>(
                 &Avoid::PolygonInterface::empty),
             "Returns true if this polygon is empty.")
        .def("size",
             static_cast<size_t (Avoid::PolygonInterface::*)() const>(
                 &Avoid::PolygonInterface::size),
             "Returns the number of points in this polygon.")
        .def("id",
             static_cast<int (Avoid::PolygonInterface::*)() const>(
                 &Avoid::PolygonInterface::id),
             "Returns the ID value associated with this polygon.")
        .def("at",
             static_cast<const Avoid::Point &(Avoid::PolygonInterface::*)(
                 size_t) const>(&Avoid::PolygonInterface::at),
             "Returns a specific point in the polygon.",
             nb::rv_policy::automatic, nb::arg("index"))
        .def("bounding_rect_polygon",
             static_cast<Avoid::Polygon (Avoid::PolygonInterface::*)() const>(
                 &Avoid::PolygonInterface::boundingRectPolygon),
             "Returns the bounding rectangle for this polygon.")
        .def("offset_bounding_box",
             static_cast<Avoid::Box (Avoid::PolygonInterface::*)(double)
                             const>(&Avoid::PolygonInterface::offsetBoundingBox),
             "Returns the bounding rectangle that contains this polygon with "
             "optionally some buffer space around it for routing.",
             nb::arg("offset"))
        .def("offset_polygon",
             static_cast<Avoid::Polygon (Avoid::PolygonInterface::*)(double)
                             const>(&Avoid::PolygonInterface::offsetPolygon),
             "Returns an offset polygon.", nb::arg("offset"))
        .def("assign",
             static_cast<Avoid::PolygonInterface &(
                 Avoid::PolygonInterface::*)(const Avoid::PolygonInterface &)>(
                 &Avoid::PolygonInterface::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<Avoid::Edge>(avoid, "Edge", "A line between two points.")
        .def(nb::init<>())
        .def_rw("a", &Avoid::Edge::a)
        .def_rw("b", &Avoid::Edge::b);

    nb::class_<Avoid::Polygon, PyPolygon, Avoid::PolygonInterface>(
        avoid, "Polygon",
        "A dynamic Polygon, to which points can be easily added and removed.")
        .def(nb::init<>())
        .def(nb::init<int>(), nb::arg("n"))
        .def(nb::init<const Avoid::PolygonInterface &>(), nb::arg("poly"))
        .def(nb::init<const Avoid::Polygon &>())
        .def_rw("_id", &Avoid::Polygon::_id)
        .def_rw("ps", &Avoid::Polygon::ps)
        .def_rw("ts", &Avoid::Polygon::ts)
        .def_rw("checkpointsOnRoute", &Avoid::Polygon::checkpointsOnRoute)
        .def("clear",
             static_cast<void (Avoid::Polygon::*)()>(&Avoid::Polygon::clear),
             "Resets this to the empty polygon.")
        .def("empty",
             static_cast<bool (Avoid::Polygon::*)() const>(
                 &Avoid::Polygon::empty),
             "Returns true if this polygon is empty.")
        .def("size",
             static_cast<size_t (Avoid::Polygon::*)() const>(
                 &Avoid::Polygon::size),
             "Returns the number of points in this polygon.")
        .def("id",
             static_cast<int (Avoid::Polygon::*)() const>(&Avoid::Polygon::id),
             "Returns the ID value associated with this polygon.")
        .def("at",
             static_cast<const Avoid::Point &(Avoid::Polygon::*)(size_t) const>(
                 &Avoid::Polygon::at),
             "Returns a specific point in the polygon.",
             nb::rv_policy::automatic, nb::arg("index"))
        .def("setPoint",
             static_cast<void (Avoid::Polygon::*)(size_t,
                                                  const Avoid::Point &)>(
                 &Avoid::Polygon::setPoint),
             "Sets a position for a particular point in the polygon.",
             nb::arg("index"), nb::arg("point"))
        .def("simplify",
             static_cast<Avoid::Polygon (Avoid::Polygon::*)() const>(
                 &Avoid::Polygon::simplify),
             "Returns a simplified Polyline, where all collinear line segments "
             "have been collapsed down into single line segments.")
        .def("curvedPolyline",
             [](const Avoid::Polygon &o, const double &a0) -> Avoid::Polygon {
                 return o.curvedPolyline(a0);
             },
             "Returns a curved approximation of this multi-segment PolyLine.",
             nb::arg("curve_amount"))
        .def("curvedPolyline",
             static_cast<Avoid::Polygon (Avoid::Polygon::*)(const double,
                                                            const bool) const>(
                 &Avoid::Polygon::curvedPolyline),
             "Returns a curved approximation of this multi-segment PolyLine.",
             nb::arg("curve_amount"), nb::arg("closed"))
        .def("translate",
             static_cast<void (Avoid::Polygon::*)(const double, const double)>(
                 &Avoid::Polygon::translate),
             "Translates the polygon position by a relative amount.",
             nb::arg("xDist"), nb::arg("yDist"))
        .def("assign",
             static_cast<Avoid::Polygon &(Avoid::Polygon::*)(
                 const Avoid::Polygon &)>(&Avoid::Polygon::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<Avoid::ReferencingPolygon, PyReferencingPolygon,
               Avoid::PolygonInterface>(
        avoid, "ReferencingPolygon",
        "A Polygon which just references its points from other Polygons.")
        .def(nb::init<>())
        .def(nb::init<const Avoid::Polygon &, const Avoid::Router *>(),
             nb::arg("poly"), nb::arg("router").none())
        .def(nb::init<const Avoid::ReferencingPolygon &>())
        .def_rw("_id", &Avoid::ReferencingPolygon::_id)
        .def_rw("psRef", &Avoid::ReferencingPolygon::psRef)
        .def_rw("psPoints", &Avoid::ReferencingPolygon::psPoints)
        .def("clear",
             static_cast<void (Avoid::ReferencingPolygon::*)()>(
                 &Avoid::ReferencingPolygon::clear),
             "Resets this to the empty polygon.")
        .def("empty",
             static_cast<bool (Avoid::ReferencingPolygon::*)() const>(
                 &Avoid::ReferencingPolygon::empty),
             "Returns true if this polygon is empty.")
        .def("size",
             static_cast<size_t (Avoid::ReferencingPolygon::*)() const>(
                 &Avoid::ReferencingPolygon::size),
             "Returns the number of points in this polygon.")
        .def("id",
             static_cast<int (Avoid::ReferencingPolygon::*)() const>(
                 &Avoid::ReferencingPolygon::id),
             "Returns the ID value associated with this polygon.")
        .def("at",
             static_cast<const Avoid::Point &(Avoid::ReferencingPolygon::*)(
                 size_t) const>(&Avoid::ReferencingPolygon::at),
             "Returns a specific point in the polygon.",
             nb::rv_policy::automatic, nb::arg("index"))
        .def("assign",
             static_cast<Avoid::ReferencingPolygon &(
                 Avoid::ReferencingPolygon::*)(const Avoid::ReferencingPolygon &)>(
                 &Avoid::ReferencingPolygon::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<Avoid::Rectangle, PyRectangle, Avoid::Polygon>(
        avoid, "Rectangle",
        "A Rectangle, a simpler way to define the polygon for square or "
        "rectangular shapes.")
        .def(nb::init<const Avoid::Point &, const Avoid::Point &>(),
             nb::arg("topLeft"), nb::arg("bottomRight"))
        .def(nb::init<const Avoid::Point &, const double, const double>(),
             nb::arg("centre"), nb::arg("width"), nb::arg("height"))
        .def(nb::init<const Avoid::Rectangle &>())
        .def("assign",
             static_cast<Avoid::Rectangle &(Avoid::Rectangle::*)(
                 const Avoid::Rectangle &)>(&Avoid::Rectangle::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

}
