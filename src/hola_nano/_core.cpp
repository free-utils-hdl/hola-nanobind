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
#include <libdialect/routing.h>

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

// Whether e's route is orthogonal, joins its two Nodes and enters no other Node.
static bool routeIsValid(const Graph &g, const Edge &e) {
    const double tol = 1e-3;
    const std::vector<Avoid::Point> route = e.getRoute();
    if (route.size() < 2) {
        return false;
    }
    // Whether the box spanned by p and q enters n, with n grown by pad.
    auto meets = [](const Node &n, const Avoid::Point &p, const Avoid::Point &q,
                    double pad) {
        BoundingBox b = n.getBoundingBox();
        return std::max(p.x, q.x) > b.x - pad &&
               std::min(p.x, q.x) < b.X + pad &&
               std::max(p.y, q.y) > b.y - pad &&
               std::min(p.y, q.y) < b.Y + pad;
    };
    const Node_SP src = e.getSourceEnd();
    const Node_SP tgt = e.getTargetEnd();
    if (!meets(*src, route.front(), route.front(), tol)) {
        return false;
    }
    if (!meets(*tgt, route.back(), route.back(), tol)) {
        return false;
    }
    for (size_t i = 1; i < route.size(); ++i) {
        const Avoid::Point &p = route[i - 1];
        const Avoid::Point &q = route[i];
        if (std::fabs(p.x - q.x) > tol && std::fabs(p.y - q.y) > tol) {
            return false;
        }
        for (const auto &entry : g.getNodeLookup()) {
            const Node_SP &n = entry.second;
            if (n != src && n != tgt && meets(*n, p, q, -tol)) {
                return false;
            }
        }
    }
    return true;
}

static size_t countInvalidRoutes(const Graph &g) {
    const EdgesById &edges = g.getEdgeLookup();
    return static_cast<size_t>(std::count_if(
        edges.begin(), edges.end(),
        [&](const auto &p) { return !routeIsValid(g, *p.second); }));
}

// Graph::route with the router settings of HOLA's final routing. keepRoutes
// leaves valid routes as they are, and routes the other Edges around them.
static void routeWithOpts(Graph &g, Avoid::RouterFlag flag,
                          const HolaOpts &opts, bool keepRoutes) {
    double iel = g.getIEL();
    std::map<id_type, std::vector<Avoid::Point>> kept;
    if (keepRoutes) {
        for (const auto &p : g.getEdgeLookup()) {
            if (routeIsValid(g, *p.second)) {
                kept[p.first] = p.second->getRoute();
            }
        }
        if (kept.size() == g.getNumEdges()) {
            return;
        }
    }
    g.clearAllRoutes();
    RoutingAdapter ra(flag);
    ra.router.setRoutingOption(
        Avoid::nudgeOrthogonalSegmentsConnectedToShapes,
        !opts.singleLinePerSide);
    ra.router.setRoutingOption(
        Avoid::nudgeSharedPathsWithCommonEndPoint, !opts.singleLinePerSide);
    ra.router.setRoutingParameter(Avoid::crossingPenalty, 2 * iel);
    ra.router.setRoutingParameter(Avoid::segmentPenalty, iel / 2.0);
    ra.router.setRoutingParameter(Avoid::idealNudgingDistance,
                                  opts.routingAbs_nudgingDistance);
    ra.addNodes(g.getNodeLookup());
    ra.addEdges(g.getEdgeLookup());
    for (const auto &p : kept) {
        Avoid::PolyLine line(static_cast<int>(p.second.size()));
        line.ps = p.second;
        ra.edgeIdToConnRef.at(p.first)->setFixedRoute(line);
    }
    ra.route();
    for (const auto &p : kept) {
        g.getEdgeLookup().at(p.first)->setRoute(p.second);
    }

    // Nudging an edge away from a kept route can push it into a Node. Route all
    // edges again if that helps; it cannot when Nodes overlap.
    if (kept.empty() || flag != Avoid::OrthogonalRouting) {
        return;
    }
    size_t invalid = countInvalidRoutes(g);
    if (invalid == 0) {
        return;
    }
    std::map<id_type, std::vector<Avoid::Point>> routes;
    for (const auto &p : g.getEdgeLookup()) {
        routes[p.first] = p.second->getRoute();
    }
    routeWithOpts(g, flag, opts, false);
    if (countInvalidRoutes(g) < invalid) {
        return;
    }
    for (const auto &p : routes) {
        g.getEdgeLookup().at(p.first)->setRoute(p.second);
    }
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
        .def("get_edge_lookup",
             [](Graph &g) {
                 EdgesById edges = g.getEdgeLookup();
                 for (auto &kv : edges) {
                     remember_shared(kv.second);
                 }
                 return edges;
             },
             "Read-only access to this Graph's lookup map for Edges by their "
             "ID.")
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
        .def("apply_proj_seq",
             [](Graph &o, const ColaOptions &a0, ProjSeq &a1) -> bool {
                 return o.applyProjSeq(a0, a1);
             },
             "Attempt to apply the projections given by a ProjSeq object.",
             nb::arg("opts"), nb::arg("ps"))
        .def("apply_proj_seq",
             static_cast<bool (Graph::*)(const ColaOptions &, ProjSeq &, int)>(
                 &Graph::applyProjSeq),
             "Attempt to apply the projections given by a ProjSeq object.",
             nb::arg("opts"), nb::arg("ps"), nb::arg("accept"))
        .def("update_nodes_from_rects",
             [](Graph &o) -> void { o.updateNodesFromRects(); },
             "Update Node positions based on internal vpsc Rectangles.")
        .def("update_nodes_from_rects",
             [](Graph &o, const bool &a0) -> void {
                 o.updateNodesFromRects(a0);
             },
             "Update Node positions based on internal vpsc Rectangles.",
             nb::arg("xAxis"))
        .def("update_nodes_from_rects",
             static_cast<void (Graph::*)(bool, bool)>(
                 &Graph::updateNodesFromRects),
             "For use with various layout actions, this method asks the Graph "
             "to update Node positions based on its internal vpsc Rectangles "
             "that were used in the layout operation.",
             nb::arg("xAxis"), nb::arg("yAxis"))
        .def("update_cola_graph_rep", &Graph::updateColaGraphRep,
             "Refresh, as needed, the data structures necessary for applying "
             "the methods of libcola to this Graph.",
             nb::rv_policy::reference_internal)
        .def("build_root_cluster", &Graph::buildRootCluster,
             "Build a cola::RootCluster based on the node clusters specified "
             "in a ColaOptions object.",
             nb::rv_policy::reference_internal, nb::arg("opts"))
        .def("get_cola_graph_rep", &Graph::getColaGraphRep,
             "Access the cola graph rep for this Graph.",
             nb::rv_policy::reference_internal)
        .def("get_sep_matrix", &Graph::getSepMatrix,
             "Access the separation matrix for this Graph.",
             nb::rv_policy::reference_internal)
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
        .def("set_routes_in_corresp_edges",
             [](Graph &o, Graph &a0) -> void {
                 o.setRoutesInCorrespEdges(a0);
             },
             "Update routes of Edges in a given Graph to equal those of "
             "corresponding Edges.",
             nb::arg("H"))
        .def("set_routes_in_corresp_edges",
             static_cast<void (Graph::*)(Graph &, bool)>(
                 &Graph::setRoutesInCorrespEdges),
             "Update routes of Edges in a given Graph to equal those of the "
             "corresponding Edges (same source and target) in this Graph.",
             nb::arg("H"), nb::arg("directed"))
        .def("route", &Graph::route,
             "Do a libavoid connector routing on all Edges in the Graph. "
             "The type of routing you want (orthogonal or polyline).",
             nb::arg("routingType"))
        .def("route", &routeWithOpts,
             "Route all Edges with the router settings that do_hola uses for "
             "the given options.",
             nb::arg("routingType"), nb::arg("opts"),
             nb::arg("keep_routes") = false)
        .def("clear_all_routes", &Graph::clearAllRoutes,
             "Clear all Edge routes.")
        .def("build_routes", &Graph::buildRoutes,
             "Ask all Edges to build their routes based on their bend nodes.")
        .def("add_bendless_subnetwork_to_routing_adapter",
             &Graph::addBendlessSubnetworkToRoutingAdapter,
             "Add all Nodes, and all those Edges having no bend nodes within "
             "them, to a given routingAdapter.",
             nb::arg("ra"))
        .def("clear_all_constraints", &Graph::clearAllConstraints,
             "Clear all constraints in this Graph's SepMatrix")
        .def("set_corresponding_constraints", &Graph::setCorrespondingConstraints,
             "Set corresponding constraints in another Graph.", nb::arg("H"))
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
        .def("update_posn_from_rect", &Node::updatePosnFromRect,
             "Update the position of this Node to equal that of the given "
             "Rectangle.",
             nb::arg("r").none())
        .def("update_x_coord_from_rect", &Node::updateXCoordFromRect,
             "Update the x-coordinate of this Node to equal that of the given "
             "Rectangle.",
             nb::arg("r").none())
        .def("update_y_coord_from_rect", &Node::updateYCoordFromRect,
             "Update the y-coordinate of this Node to equal that of the given "
             "Rectangle.",
             nb::arg("r").none())
        .def("make_libavoid_polygon", &Node::makeLibavoidPolygon,
             "Build and return a Polygon to represent this Node in libavoid.")
        .def("is_root", &Node::isRoot,
             "Check whether this Node has been marked as being a root -- "
             "useful when working with trees, and can be safely ignored when "
             "working with other sorts of graphs.")
        .def("set_is_root", &Node::setIsRoot,
             "Say whether this Node is a root.", nb::arg("isRoot"))
        .def("lies_opposite_segment",
             [](Node &o, const LineSegment &a0) -> bool {
                 return o.liesOppositeSegment(a0);
             },
             "Check whether this Node lies opposite a LineSegment.",
             nb::arg("seg"))
        .def("lies_opposite_segment",
             static_cast<bool (Node::*)(const LineSegment &, bool)>(
                 &Node::liesOppositeSegment),
             "Check whether this Node lies opposite a LineSegment.",
             nb::arg("seg"), nb::arg("openInterval"))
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
        .def("get_source_end",
             [](Edge &e) -> Node_SP {
                 return adopt_shared(e.getSourceEnd());
             },
             "Get the Node at the source end of this Edge.")
        .def("get_target_end",
             [](Edge &e) -> Node_SP {
                 return adopt_shared(e.getTargetEnd());
             },
             "Get the Node at the target end of this Edge.")
        .def("get_end_ids", &Edge::getEndIds,
             "Get a pair (srcID, tgtID) for this Edge.")
        .def("get_route",
             [](Edge &e) {
                 std::vector<std::pair<double, double>> pts;
                 for (auto &pt : e.getRoute()) {
                     pts.push_back(std::make_pair(pt.x, pt.y));
                 }
                 return pts;
             },
             "Get a copy of the connector route. Empty if the Edge has not been "
             "routed.")
        .def("get_route_points",
             [](Edge &e) {
                 std::vector<std::pair<double, double>> pts;
                 for (auto &pt : e.getRoutePoints()) {
                     pts.push_back(std::make_pair(pt.x, pt.y));
                 }
                 return pts;
             },
             "Route polyline as [(x, y), ...], recorded by Graph.route().")
        .def("add_route_point", &Edge::addRoutePoint, "Add a point to the route.",
             nb::arg("x"), nb::arg("y"))
        .def("has_bend_nodes", &Edge::hasBendNodes,
             "Check whether this Edge has any bend nodes.")
        .def("rotate_90cw", &Edge::rotate90cw,
             "Rotate the connector route 90 degrees clockwise.")
        .def("rotate_90acw", &Edge::rotate90acw,
             "Rotate the connector route 90 degrees anticlockwise.")
        .def("rotate_180", &Edge::rotate180,
             "Rotate the connector route 180 degrees.")
        .def("translate", &Edge::translate,
             "Translate the connector route by a given amount in each "
             "dimension.",
             nb::arg("dx"), nb::arg("dy"))
        .def("clear_route_and_bends", &Edge::clearRouteAndBends,
             "Clear the connector route and drop all bend nodes.")
        .def("build_route_from_bends", &Edge::buildRouteFromBends,
             "Build a connector route based on the bend nodes.")
        .def("__repr__",
             [](const Edge &e) {
                 return "<hola_nano.Edge id=" + std::to_string(e.id()) + ">";
             })
        .def("__str__", [](const Edge &e) {
            return "Edge " + std::to_string(e.id());
        });

    m.def("edge_route_points",
          [](Graph &g) {
              std::map<id_type, std::vector<std::pair<double, double>>> out;
              for (auto &kv : g.getEdgeLookup()) {
                  std::vector<std::pair<double, double>> pl;
                  for (auto &pt : kv.second->getRoutePoints()) {
                      pl.push_back(std::make_pair(pt.x, pt.y));
                  }
                  out.emplace(kv.first, std::move(pl));
              }
              return out;
          },
          "Route polylines recorded by Graph.route(), keyed by edge ID.",
          nb::arg("graph"));

    // Narrow, low-level escape hatch for point-to-point routing among
    // axis-aligned rectangle obstacles.  This is not a general libavoid
    // wrapper: it intentionally omits pin directions, shape-attached
    // ConnEnds, junctions and dynamic updates.  HolaGraph.route() remains the
    // high-level node-to-node routing API.
    m.def("libavoid_rect_route",
          [](const std::vector<std::array<double, 4>> &rects,
             const std::vector<std::array<double, 4>> &ends,
             double crossing_penalty) {
              Avoid::Router router(Avoid::OrthogonalRouting);
              if (crossing_penalty > 0) {
                  router.setRoutingPenalty(Avoid::crossingPenalty,
                                           crossing_penalty);
              }
              for (const auto &r : rects) {
                  // ShapeRef requires an lvalue Polygon; the Router owns the
                  // shape.
                  Avoid::Rectangle rect(Avoid::Point(r[0], r[1]),
                                        Avoid::Point(r[2], r[3]));
                  new Avoid::ShapeRef(&router, rect);
              }
              std::vector<Avoid::ConnRef *> conns;
              conns.reserve(ends.size());
              for (const auto &e : ends) {
                  // The Router owns the connector and deletes it in ~Router().
                  auto *c = new Avoid::ConnRef(
                      &router,
                      Avoid::ConnEnd(Avoid::Point(e[0], e[1])),
                      Avoid::ConnEnd(Avoid::Point(e[2], e[3])));
                  c->setRoutingType(Avoid::ConnType_Orthogonal);
                  conns.push_back(c);
              }
              router.processTransaction();
              std::vector<std::vector<std::pair<double, double>>> out;
              out.reserve(conns.size());
              for (auto *c : conns) {
                  // displayRoute() returns PolyLine&, so copy it before the
                  // Router is destroyed at the end of this function.
                  Avoid::PolyLine pl = c->displayRoute();
                  std::vector<std::pair<double, double>> pts;
                  pts.reserve(pl.size());
                  for (size_t i = 0; i < pl.size(); ++i) {
                      pts.push_back(
                          std::make_pair(pl.ps[i].x, pl.ps[i].y));
                  }
                  out.push_back(std::move(pts));
              }
              return out;
          },
          "EXPERIMENTAL low-level helper: orthogonal point-to-point routing "
          "among axis-aligned rectangle obstacles.  Not a general libavoid "
          "wrapper; it does not expose pin directions, shape-attached "
          "ConnEnds, junctions or dynamic updates.  rects: "
          "[(x0,y0,x1,y1)], ends: [(x1,y1,x2,y2)] -> [[(x,y), ...], ...]",
          nb::arg("rects"), nb::arg("ends"),
          nb::arg("crossing_penalty") = 0.0);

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

    nb::class_<ColaGraphRep>(m, "ColaGraphRep",
                             "Bundles those data structures required in order "
                             "to represent a Graph in libcola, and to map "
                             "information between the libcola and libdialect "
                             "representations.")
        .def(nb::init<const ColaGraphRep &>())
        .def(nb::init<>())
        .def_rw("rs", &ColaGraphRep::rs)
        .def_rw("es", &ColaGraphRep::es)
        .def_rw("id2ix", &ColaGraphRep::id2ix)
        .def_rw("ix2id", &ColaGraphRep::ix2id)
        .def("assign",
             static_cast<ColaGraphRep &(ColaGraphRep::*)(
                 const ColaGraphRep &)>(&ColaGraphRep::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<NodeIdCmp>(m, "NodeIdCmp",
                          "Useful for set operations on Node lookups.")
        .def(nb::init<>())
        .def("__call__",
             static_cast<bool (NodeIdCmp::*)(
                 unsigned int,
                 const std::pair<unsigned int, Node_SP> &) const>(
                 &NodeIdCmp::operator()),
             "Compare a node ID with a (id, node) pair.", nb::arg("i"),
             nb::arg("p"))
        .def("__call__",
             static_cast<bool (NodeIdCmp::*)(
                 const std::pair<unsigned int, Node_SP> &,
                 unsigned int) const>(&NodeIdCmp::operator()),
             "Compare a (id, node) pair with a node ID.", nb::arg("p"),
             nb::arg("i"));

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
    // libdialect/trees.h

    nb::class_<Tree>(m, "Tree")
        .def("__init__",
             [](Tree *self, Graph &G, Node &root) {
                 new (self) Tree(shared_or_recover(G),
                                 shared_or_recover(root));
             },
             nb::arg("G"), nb::arg("root"))
        .def(nb::init<const Tree &>())
        .def("symmetricLayout",
             [](Tree &o, const CardinalDir &a0, const double &a1,
                const double &a2) -> void { o.symmetricLayout(a0, a1, a2); },
             "Apply the Symmetric Layout algorithm.", nb::arg("growthDir"),
             nb::arg("nodeSep"), nb::arg("rankSep"))
        .def("symmetricLayout",
             static_cast<void (Tree::*)(CardinalDir, double, double, bool)>(
                 &Tree::symmetricLayout),
             "Apply the Symmetric Layout algorithm of Manning & Atallah.",
             nb::arg("growthDir"), nb::arg("nodeSep"), nb::arg("rankSep"),
             nb::arg("convexOrdering"))
        .def("flip", static_cast<void (Tree::*)()>(&Tree::flip),
             "Flip the tree's layout over the axis running through the root "
             "node and aligned with the growth direction.")
        .def("translate", static_cast<void (Tree::*)(Avoid::Point)>(
                              &Tree::translate),
             "Translate the tree's layout by a given vector.", nb::arg("vect"))
        .def("rotate",
             static_cast<void (Tree::*)(CardinalDir)>(&Tree::rotate),
             "Rotate the tree's layout to attain a desired growth direction.",
             nb::arg("dg"))
        .def("rotateGrowthDirCW",
             static_cast<void (Tree::*)(unsigned int)>(
                 &Tree::rotateGrowthDirCW),
             "Do not rotate the layout, but simply update the Tree's growth "
             "direction by rotating clockwise.",
             nb::arg("quarterTurns"))
        .def("underlyingGraph",
             [](Tree &o) -> Graph_SP {
                 return adopt_shared(o.underlyingGraph());
             },
             "Access the Tree's underlying Graph.")
        .def("getRootNode",
             [](Tree &o) -> Node_SP {
                 return adopt_shared(o.getRootNode());
             },
             "Access the Tree's root Node.")
        .def("repr", static_cast<std::string (Tree::*)() const>(&Tree::repr),
             "Write a string representation of this Tree. Useful for "
             "debugging.")
        .def("getRootNodeID",
             static_cast<id_type (Tree::*)() const>(&Tree::getRootNodeID),
             "Check the ID of the root node.")
        .def("isSymmetrical",
             static_cast<bool (Tree::*)() const>(&Tree::isSymmetrical),
             "Check whether the layout is symmetrical.")
        .def("buildRootlessBox",
             [](Tree &o, CardinalDir growthDir) -> Node_SP {
                 return adopt_shared(o.buildRootlessBox(growthDir));
             },
             "Determine the size of the tree minus the root node, and the "
             "position relative to the root node.",
             nb::arg("growthDir"))
        .def("size", static_cast<size_t (Tree::*)() const>(&Tree::size),
             "Check how many nodes are in the tree.")
        .def("addNetworkToRoutingAdapter",
             [](Tree &o, RoutingAdapter &a0, const TreeRoutingType &a1)
                 -> void { o.addNetworkToRoutingAdapter(a0, a1); },
             "Add the nodes and edges of this Tree to a RoutingAdapter.",
             nb::arg("ra"), nb::arg("trt"))
        .def("addNetworkToRoutingAdapter",
             static_cast<void (Tree::*)(RoutingAdapter &, TreeRoutingType,
                                        Graph_SP)>(
                 &Tree::addNetworkToRoutingAdapter),
             "Add the nodes and edges of this Tree to a RoutingAdapter.",
             nb::arg("ra"), nb::arg("trt"), nb::arg("core").none())
        .def("addNetwork",
             static_cast<void (Tree::*)(Graph &, NodesById &, EdgesById &)>(
                 &Tree::addNetwork),
             "Add the Nodes and Edges of this tree to a Graph.",
             nb::arg("G"), nb::arg("treeNodes"), nb::arg("treeEdges"))
        .def("addConstraints",
             static_cast<void (Tree::*)(Graph &, bool)>(&Tree::addConstraints),
             "Set constraints in a given Graph's SepMatrix in order to maintain "
             "the layout of the tree.",
             nb::arg("G"), nb::arg("alignRoot"))
        .def("addBufferNodesAndConstraints",
             static_cast<void (Tree::*)(Graph &, NodesById &)>(
                 &Tree::addBufferNodesAndConstraints),
             "Add buffer nodes to help keep separation between the nodes of "
             "the tree and the remainder of the given graph G.",
             nb::arg("G"), nb::arg("bufferNodes"));

    //------------------------------------------------------------------------
    // libdialect/aca.h

    nb::class_<ACALayout>(m, "ACALayout",
                          "Implements the Adaptive Constrained Alignment (ACA) "
                          "algorithm.")
        .def("__init__",
             [](ACALayout *self, Graph &G) {
                 new (self) ACALayout(shared_or_recover(G));
             },
             nb::arg("G"))
        .def(nb::init<const ACALayout &>())
        .def_rw("aStateBeforeChop", &ACALayout::aStateBeforeChop)
        .def("createAlignments",
             static_cast<void (ACALayout::*)()>(&ACALayout::createAlignments),
             "Creates alignments.")
        .def("createOneAlignment",
             static_cast<bool (ACALayout::*)()>(
                 &ACALayout::createOneAlignment),
             "Creates one alignment.")
        .def("layout", static_cast<void (ACALayout::*)()>(&ACALayout::layout),
             "Do an initial stress-minimising layout, and then create "
             "alignments.")
        .def("removeOverlaps",
             static_cast<void (ACALayout::*)()>(&ACALayout::removeOverlaps),
             "Do an FD layout with overlap prevention, then stop.")
        .def("layoutWithCurrentConstraints",
             static_cast<void (ACALayout::*)()>(
                 &ACALayout::layoutWithCurrentConstraints),
             "Run layout with current constraints, and with or without overlap "
             "prevention, as per the current settings.")
        .def("updateGraph",
             static_cast<void (ACALayout::*)()>(&ACALayout::updateGraph),
             "Update the Graph with the positions and constraints chosen by "
             "this object.")
        .def("updateSepMatrix",
             static_cast<void (ACALayout::*)()>(&ACALayout::updateSepMatrix),
             "Update the SepMatrix of the Graph on which this ACALayout was "
             "built (if any).")
        .def("updateSepMatrix",
             static_cast<void (ACALayout::*)(SepMatrix &,
                                            const std::map<size_t, id_type> &)>(
                 &ACALayout::updateSepMatrix),
             "Update a given SepMatrix with all the ordered alignment "
             "constraints generated by this ACA layout.",
             nb::arg("M"), nb::arg("ix2id"))
        .def("outputInstanceToSVG",
             static_cast<void (ACALayout::*)(std::string)>(
                 &ACALayout::outputInstanceToSVG),
             "Output an SVG illustration of this layout instance.",
             nb::arg("filename"))
        .def("getFDLayout",
             static_cast<cola::ConstrainedFDLayout *(ACALayout::*)()>(
                 &ACALayout::getFDLayout),
             "Access the underlying constrained force-directed layout.",
             nb::rv_policy::reference_internal)
        .def("addBendPointPenalty",
             static_cast<void (ACALayout::*)(bool)>(
                 &ACALayout::addBendPointPenalty),
             "Control whether we avoid making bend points.", nb::arg("b"))
        .def("favourLongEdges",
             static_cast<void (ACALayout::*)(bool)>(&ACALayout::favourLongEdges),
             "Prefer long edges instead of ones that are close to aligned.",
             nb::arg("b"))
        .def("postponeLeaves",
             static_cast<void (ACALayout::*)(bool)>(&ACALayout::postponeLeaves),
             "Say whether alignment of leaf edges should be saved for last.",
             nb::arg("b"))
        .def("useNonLeafDegree",
             static_cast<void (ACALayout::*)(bool)>(
                 &ACALayout::useNonLeafDegree),
             "Say whether leaves should be counted when computing node "
             "degrees.",
             nb::arg("b"))
        .def("allAtOnce",
             static_cast<void (ACALayout::*)(bool)>(&ACALayout::allAtOnce),
             "Say whether alignment choices should alternate with stress "
             "minimisation steps.",
             nb::arg("b"))
        .def("aggressiveOrdering",
             static_cast<void (ACALayout::*)(bool)>(
                 &ACALayout::aggressiveOrdering),
             "Say whether to consider changing orthogonal ordering of nodes.",
             nb::arg("b"))
        .def("setAvoidNodeOverlaps",
             static_cast<void (ACALayout::*)(bool)>(
                 &ACALayout::setAvoidNodeOverlaps),
             "Specifies whether non-overlap constraints should be automatically "
             "generated between all nodes.",
             nb::arg("avoidOverlaps"))
        .def("setNodeAliases",
             static_cast<void (ACALayout::*)(std::map<int, int>)>(
                 &ACALayout::setNodeAliases),
             "Set certain nodes to be used in place of others.",
             nb::arg("aliases"))
        .def("setClusterHierarchy",
             static_cast<void (ACALayout::*)(cola::RootCluster *)>(
                 &ACALayout::setClusterHierarchy),
             "Sets the cluster hierarchy of the underlying FDLayout.",
             nb::arg("rc").none())
        .def("edgeIsAligned",
             static_cast<bool (ACALayout::*)(int) const>(
                 &ACALayout::edgeIsAligned),
             "Check whether an edge is aligned.", nb::arg("j"))
        .def("nodesAreAligned",
             static_cast<bool (ACALayout::*)(int, int) const>(
                 &ACALayout::nodesAreAligned),
             "Check whether two nodes are aligned.", nb::arg("i"),
             nb::arg("j"))
        .def("layoutPeriod",
             static_cast<void (ACALayout::*)(unsigned int)>(
                 &ACALayout::layoutPeriod),
             "Set the layout period.", nb::arg("p"))
        .def("doFinalLayout",
             static_cast<void (ACALayout::*)(bool)>(&ACALayout::doFinalLayout),
             "Say whether to do a final layout.", nb::arg("b"))
        .def("initOrdAlign",
             static_cast<OrderedAlignment *(ACALayout::*)(int, ACASepFlag)
                             const>(&ACALayout::initOrdAlign),
             "Initialize an ordered alignment.",
             nb::rv_policy::reference_internal, nb::arg("j"), nb::arg("sf"))
        .def("initOrdAlign",
             [](ACALayout &o, const int &a0, const int &a1,
                const ACASepFlag &a2) -> OrderedAlignment * {
                 return o.initOrdAlign(a0, a1, a2);
             },
             "Initialize an ordered alignment.",
             nb::rv_policy::reference_internal, nb::arg("s"), nb::arg("t"),
             nb::arg("sf"))
        .def("initOrdAlign",
             static_cast<OrderedAlignment *(ACALayout::*)(int, int, ACASepFlag,
                                                           int) const>(
                 &ACALayout::initOrdAlign),
             "Initialize an ordered alignment.",
             nb::rv_policy::reference_internal, nb::arg("s"), nb::arg("t"),
             nb::arg("sf"), nb::arg("edgeIndex"))
        .def("mostRecentOA",
             static_cast<OrderedAlignment *(ACALayout::*)()>(
                 &ACALayout::mostRecentOA),
             "Access the most recently created ordered alignment.",
             nb::rv_policy::reference_internal)
        .def("writeAlignmentTable",
             static_cast<std::string (ACALayout::*)() const>(
                 &ACALayout::writeAlignmentTable),
             "Write the alignment table.")
        .def("writeStateForNodeIds",
             static_cast<std::string (ACALayout::*)(id_type, id_type)>(
                 &ACALayout::writeStateForNodeIds),
             "Write the state for two node IDs.", nb::arg("id1"),
             nb::arg("id2"));

    nb::class_<OrderedAlignment>(m, "OrderedAlignment",
                                 "Represents an ordered alignment constraint "
                                 "between nodes.")
        .def(nb::init<>())
        .def_rw("af", &OrderedAlignment::af)
        .def_rw("sf", &OrderedAlignment::sf)
        .def_rw("dim", &OrderedAlignment::dim)
        .def_rw("src", &OrderedAlignment::src)
        .def_rw("tgt", &OrderedAlignment::tgt)
        .def_rw("offsetSrc", &OrderedAlignment::offsetSrc)
        .def_rw("offsetTgt", &OrderedAlignment::offsetTgt)
        .def_rw("edgeIndex", &OrderedAlignment::edgeIndex)
        .def_rw("penalty", &OrderedAlignment::penalty);

    m.def("sortOrdAlignsByPenalty",
          static_cast<bool (*)(const OrderedAlignment *,
                               const OrderedAlignment *)>(
              &sortOrdAlignsByPenalty),
          "Compare ordered alignments by penalty.", nb::arg("lhs"),
          nb::arg("rhs"));

    nb::enum_<Avoid::RouterFlag>(m, "RouterFlag",
                                 "Connector routing modes used by "
                                 "Graph.route().")
        .value("PolyLineRouting", Avoid::PolyLineRouting)
        .value("OrthogonalRouting", Avoid::OrthogonalRouting);

    nb::enum_<ACAFlag>(m, "ACAFlag", nb::is_arithmetic(),
                       "Flags for Adaptive Constrained Alignment layout "
                       "direction.")
        .value("ACAHORIZ", ACAHORIZ)
        .value("ACAVERT", ACAVERT)
        .value("ACADELIB", ACADELIB)
        .value("ACACONN", ACACONN);

    nb::enum_<ACASepFlag>(m, "ACASepFlag", nb::is_arithmetic(),
                          "Separation direction flags for Adaptive Constrained "
                          "Alignment.")
        .value("ACANOSEP", ACANOSEP)
        .value("ACANORTH", ACANORTH)
        .value("ACAEAST", ACAEAST)
        .value("ACASOUTH", ACASOUTH)
        .value("ACAWEST", ACAWEST)
        .value("ACANORTHEAST", ACANORTHEAST)
        .value("ACASOUTHEAST", ACASOUTHEAST)
        .value("ACANORTHWEST", ACANORTHWEST)
        .value("ACASOUTHWEST", ACASOUTHWEST)
        .value("ACANORTHSOUTH", ACANORTHSOUTH)
        .value("ACAEASTWEST", ACAEASTWEST)
        .value("ACANOTNORTH", ACANOTNORTH)
        .value("ACANOTEAST", ACANOTEAST)
        .value("ACANOTSOUTH", ACANOTSOUTH)
        .value("ACANOTWEST", ACANOTWEST)
        .value("ACAALLSEP", ACAALLSEP);

    m.def("negateSepFlag", &negateSepFlag,
          "Negate a separation direction flag.", nb::arg("sf"));
    m.def("sepToAlignFlag", &sepToAlignFlag,
          "Convert a separation direction flag to an alignment flag.",
          nb::arg("sf"));
    m.def("perpAlignFlag", &perpAlignFlag,
          "Return the perpendicular alignment flag.", nb::arg("af"));
    m.def("vectorToSepFlag", &vectorToSepFlag,
          "Convert a vector to a separation direction flag.", nb::arg("dx"),
          nb::arg("dy"));
    m.def("propsedSepConflictsWithExistingPosition",
          &propsedSepConflictsWithExistingPosition,
          "Check whether a proposed separation conflicts with an existing "
          "position.",
          nb::arg("pro"), nb::arg("ex"));

    //------------------------------------------------------------------------
    // libdialect/constraints.h

    nb::class_<cola::CompoundConstraint>(
        m, "CompoundConstraint",
        "An abstract base class for all high-level compound constraints.")
        .def("updatePosition",
             static_cast<void (cola::CompoundConstraint::*)(vpsc::Dim)>(
                 &cola::CompoundConstraint::updatePosition),
             "Implemented by the compound constraint to send position "
             "information back to the interface.",
             nb::arg("dim"))
        .def("toString",
             static_cast<std::string (cola::CompoundConstraint::*)() const>(
                 &cola::CompoundConstraint::toString),
             "Returns a textual description of the compound constraint.")
        .def("dimension",
             static_cast<vpsc::Dim (cola::CompoundConstraint::*)() const>(
                 &cola::CompoundConstraint::dimension),
             "Return the primary dimension of this constraint.")
        .def("priority",
             static_cast<unsigned int (cola::CompoundConstraint::*)() const>(
                 &cola::CompoundConstraint::priority),
             "Return the priority of this constraint.")
        .def("updateVarIDsWithMapping",
             [](cola::CompoundConstraint &o,
                const cola::VariableIDMap &a0) -> void {
                 o.updateVarIDsWithMapping(a0);
             },
             "Update variable IDs with a mapping.", nb::arg("idMap"))
        .def("updateVarIDsWithMapping",
             static_cast<void (cola::CompoundConstraint::*)(
                 const cola::VariableIDMap &, bool)>(
                 &cola::CompoundConstraint::updateVarIDsWithMapping),
             "Update variable IDs with a mapping.", nb::arg("idMap"),
             nb::arg("forward"))
        .def("markAllSubConstraintsAsInactive",
             static_cast<void (cola::CompoundConstraint::*)()>(
                 &cola::CompoundConstraint::markAllSubConstraintsAsInactive),
             "Mark all sub-constraints as inactive.")
        .def("subConstraintsRemaining",
             static_cast<bool (cola::CompoundConstraint::*)() const>(
                 &cola::CompoundConstraint::subConstraintsRemaining),
             "Return whether any sub-constraints remain.")
        .def("markCurrSubConstraintAsActive",
             static_cast<void (cola::CompoundConstraint::*)(const bool)>(
                 &cola::CompoundConstraint::markCurrSubConstraintAsActive),
             "Mark the current sub-constraint as active.",
             nb::arg("satisfiable"))
        .def("printCreationCode",
             static_cast<void (cola::CompoundConstraint::*)(FILE *) const>(
                 &cola::CompoundConstraint::printCreationCode),
             "Print code that would create this constraint.", nb::arg("fp"))
        .def("shouldCombineSubConstraints",
             static_cast<bool (cola::CompoundConstraint::*)() const>(
                 &cola::CompoundConstraint::shouldCombineSubConstraints),
             "Return whether sub-constraints should be combined.")
        .def("assign",
             static_cast<cola::CompoundConstraint &(cola::CompoundConstraint::*)(
                 const cola::CompoundConstraint &)>(
                 &cola::CompoundConstraint::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

    nb::class_<SepMatrix, PySepMatrix, cola::CompoundConstraint>(
        m, "SepMatrix", "Separation matrix for constraint management.")
        .def(nb::init<Graph *>(), nb::arg("G"))
        .def(nb::init<const SepMatrix &>())
        .def("addSep",
             static_cast<void (SepMatrix::*)(id_type, id_type, GapType, SepDir,
                                             SepType, double)>(
                 &SepMatrix::addSep),
             "Add a constraint.", nb::arg("id1"), nb::arg("id2"),
             nb::arg("gt"), nb::arg("sd"), nb::arg("st"), nb::arg("gap"))
        .def("setCardinalOP",
             static_cast<void (SepMatrix::*)(id_type, id_type, CardinalDir)>(
                 &SepMatrix::setCardinalOP),
             "Set a cardinal overlap-preventing separation.",
             nb::arg("id1"), nb::arg("id2"), nb::arg("dir"))
        .def("addFixedRelativeSep",
             static_cast<void (SepMatrix::*)(id_type, id_type, double,
                                             double)>(
                 &SepMatrix::addFixedRelativeSep),
             "Constrain two Nodes to sit at a fixed separation between their "
             "centre coordinates.",
             nb::arg("id1"), nb::arg("id2"), nb::arg("dx"), nb::arg("dy"))
        .def("addFixedRelativeSep",
             static_cast<void (SepMatrix::*)(id_type, id_type)>(
                 &SepMatrix::addFixedRelativeSep),
             "Constrain two Nodes to sit at their present exact separation.",
             nb::arg("id1"), nb::arg("id2"))
        .def("hAlign",
             static_cast<void (SepMatrix::*)(id_type, id_type)>(
                 &SepMatrix::hAlign),
             "Align a pair of nodes horizontally.", nb::arg("id1"),
             nb::arg("id2"))
        .def("vAlign",
             static_cast<void (SepMatrix::*)(id_type, id_type)>(
                 &SepMatrix::vAlign),
             "Align a pair of nodes vertically.", nb::arg("id1"),
             nb::arg("id2"))
        .def("alignByEquatedCoord",
             static_cast<void (SepMatrix::*)(id_type, id_type, vpsc::Dim)>(
                 &SepMatrix::alignByEquatedCoord),
             "Align a pair of nodes by saying which is the coordinate to be "
             "equated.",
             nb::arg("id1"), nb::arg("id2"), nb::arg("eqCoord"))
        .def("free",
             static_cast<void (SepMatrix::*)(id_type, id_type)>(
                 &SepMatrix::free),
             "Free a pair of Nodes; i.e. remove the SepPair for these Nodes "
             "completely.",
             nb::arg("id1"), nb::arg("id2"))
        .def("clear", static_cast<void (SepMatrix::*)()>(&SepMatrix::clear),
             "Clear all constraints.")
        .def("setCorrespondingConstraints",
             static_cast<void (SepMatrix::*)(SepMatrix &) const>(
                 &SepMatrix::setCorrespondingConstraints),
             "Set corresponding constraints in another SepMatrix.",
             nb::arg("matrix"))
        .def("setSepPair",
             static_cast<void (SepMatrix::*)(id_type, id_type, SepPair_SP)>(
                 &SepMatrix::setSepPair),
             "Set a SepPair directly into another SepMatrix.",
             nb::arg("id1"), nb::arg("id2"), nb::arg("sp"))
        .def("transform",
             static_cast<void (SepMatrix::*)(SepTransform)>(&SepMatrix::transform),
             "Apply a transformation to all Nodes.", nb::arg("tf"))
        .def("transformClosedSubset",
             static_cast<void (SepMatrix::*)(SepTransform,
                                             const std::set<id_type> &)>(
                 &SepMatrix::transformClosedSubset),
             "Apply a transformation to a closed subset of all Nodes.",
             nb::arg("tf"), nb::arg("ids"))
        .def("transformOpenSubset",
             static_cast<void (SepMatrix::*)(SepTransform,
                                             const std::set<id_type> &)>(
                 &SepMatrix::transformOpenSubset),
             "Apply a transformation to an open subset of all Nodes.",
             nb::arg("tf"), nb::arg("ids"))
        .def("removeNode",
             static_cast<void (SepMatrix::*)(id_type)>(&SepMatrix::removeNode),
             "Remove all records for the Node of given ID.", nb::arg("id"))
        .def("removeNodes",
             static_cast<void (SepMatrix::*)(const NodesById &)>(
                 &SepMatrix::removeNodes),
             "Remove all records for the given Nodes.", nb::arg("nodes"))
        .def("getCardinalDir",
             static_cast<CardinalDir (SepMatrix::*)(id_type, id_type) const>(
                 &SepMatrix::getCardinalDir),
             "Get the cardinal direction of the separation between two Nodes.",
             nb::arg("id1"), nb::arg("id2"))
        .def("getAlignedSets",
             static_cast<void (SepMatrix::*)(
                 std::map<id_type, std::set<id_type>> &,
                 std::map<id_type, std::set<id_type>> &) const>(
                 &SepMatrix::getAlignedSets),
             "Determine which sets of nodes are aligned with one another.",
             nb::arg("hSets"), nb::arg("vSets"))
        .def("areHAligned",
             static_cast<bool (SepMatrix::*)(id_type, id_type) const>(
                 &SepMatrix::areHAligned),
             "Check whether two nodes are horizontally aligned.", nb::arg("id1"),
             nb::arg("id2"))
        .def("areVAligned",
             static_cast<bool (SepMatrix::*)(id_type, id_type) const>(
                 &SepMatrix::areVAligned),
             "Check whether two nodes are vertically aligned.", nb::arg("id1"),
             nb::arg("id2"))
        .def("writeTglf",
             static_cast<std::string (SepMatrix::*)(
                 std::map<id_type, unsigned>) const>(&SepMatrix::writeTglf),
             "Write a representation of all constraints in the format of the "
             "SEPCO'S section of the TGLF file format.",
             nb::arg("id2ext"))
        .def("setGraph",
             static_cast<void (SepMatrix::*)(Graph *)>(&SepMatrix::setGraph),
             "Set the related Graph.", nb::arg("G").none())
        .def("getGraph",
             static_cast<Graph *(SepMatrix::*)()>(&SepMatrix::getGraph),
             "Get the Graph.", nb::rv_policy::reference_internal)
        .def("roundGapsUpward",
             static_cast<void (SepMatrix::*)()>(&SepMatrix::roundGapsUpward),
             "Round gaps up to next largest integer.")
        .def("setExtraBdryGap",
             static_cast<void (SepMatrix::*)(double)>(&SepMatrix::setExtraBdryGap),
             "Set a global value to be added onto the gap value for all "
             "GapType::BDRY constraints.",
             nb::arg("extraBdryGap"))
        .def("getExtraBdryGap",
             static_cast<double (SepMatrix::*)() const>(
                 &SepMatrix::getExtraBdryGap),
             "Get the extra boundary gap.")
        .def("toString",
             static_cast<std::string (SepMatrix::*)() const>(
                 &SepMatrix::toString),
             "Returns a textual description.")
        .def("markAllSubConstraintsAsInactive",
             static_cast<void (SepMatrix::*)()>(
                 &SepMatrix::markAllSubConstraintsAsInactive),
             "Mark all sub-constraints as inactive.")
        .def("assign",
             static_cast<SepMatrix &(SepMatrix::*)(const SepMatrix &)>(
                 &SepMatrix::operator=),
             "Copy-assignment operator.", nb::rv_policy::automatic,
             nb::arg("other"));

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

    //------------------------------------------------------------------------
    // libdialect/nodeplacement.h

    nb::enum_<NodePlacementDirection>(
        m, "NodePlacementDirection",
        "Cardinal directions used by the default local node placement "
        "candidates.")
        .value("East", NodePlacementDirection::East)
        .value("West", NodePlacementDirection::West)
        .value("South", NodePlacementDirection::South)
        .value("North", NodePlacementDirection::North);

    nb::enum_<NodePlacementStatus>(m, "NodePlacementStatus",
                                   "Outcome status of place_new_node().")
        .value("Placed", NodePlacementStatus::Placed)
        .value("NoCandidate", NodePlacementStatus::NoCandidate)
        .value("InvalidRequest", NodePlacementStatus::InvalidRequest);

    nb::class_<NodePlacementBox>(
        m, "NodePlacementBox",
        "An axis-aligned box used by the local node placement helper. Fields "
        "follow BoundingBox: x/X are the minimum/maximum x coordinates and y/Y "
        "the minimum/maximum y coordinates.")
        .def(nb::init<>())
        .def(nb::init<double, double, double, double>(), nb::arg("x"),
             nb::arg("X"), nb::arg("y"), nb::arg("Y"))
        .def_rw("x", &NodePlacementBox::x)
        .def_rw("X", &NodePlacementBox::X)
        .def_rw("y", &NodePlacementBox::y)
        .def_rw("Y", &NodePlacementBox::Y)
        .def("isValid", &NodePlacementBox::isValid,
             "Return True if all four coordinates are finite and min <= max.")
        .def("width", &NodePlacementBox::width)
        .def("height", &NodePlacementBox::height)
        .def("centre", &NodePlacementBox::centre);

    nb::class_<NodePlacementAnchor>(
        m, "NodePlacementAnchor",
        "A positioned anchor node around which a new node may be placed.")
        .def(nb::init<>())
        .def(nb::init<const Avoid::Point &, const dimensions &, double>(),
             nb::arg("centre"), nb::arg("size"), nb::arg("weight") = 1.0)
        .def_rw("centre", &NodePlacementAnchor::centre)
        .def_rw("size", &NodePlacementAnchor::size)
        .def_rw("weight", &NodePlacementAnchor::weight);

    nb::class_<NodePlacementScore>(
        m, "NodePlacementScore",
        "Lexicographic score of a placement candidate; lower is better.")
        .def(nb::init<>())
        .def_rw("overlapCount", &NodePlacementScore::overlapCount)
        .def_rw("overlapArea", &NodePlacementScore::overlapArea)
        .def_rw("customCost", &NodePlacementScore::customCost)
        .def_rw("anchorDistance", &NodePlacementScore::anchorDistance);

    nb::class_<NodePlacementCandidate>(
        m, "NodePlacementCandidate",
        "One candidate position generated by the local placement heuristic.")
        .def(nb::init<>())
        .def_rw("centre", &NodePlacementCandidate::centre)
        .def_rw("scale", &NodePlacementCandidate::scale)
        .def_rw("anchorIndex", &NodePlacementCandidate::anchorIndex)
        .def_rw("direction", &NodePlacementCandidate::direction)
        .def_rw("freePlacement", &NodePlacementCandidate::freePlacement)
        .def_rw("score", &NodePlacementCandidate::score);

    nb::class_<NodePlacementOptions>(m, "NodePlacementOptions",
                                     "Options for place_new_node().")
        .def(nb::init<>())
        .def_rw("gap", &NodePlacementOptions::gap)
        .def_rw("maxScale", &NodePlacementOptions::maxScale)
        .def_rw("directions", &NodePlacementOptions::directions)
        .def_rw("includeCentroid", &NodePlacementOptions::includeCentroid)
        .def_rw("stopAtFirstOverlapFree",
                &NodePlacementOptions::stopAtFirstOverlapFree)
        .def_rw("allowFreeFallback",
                &NodePlacementOptions::allowFreeFallback)
        .def_rw("hasBounds", &NodePlacementOptions::hasBounds)
        .def_rw("bounds", &NodePlacementOptions::bounds)
        .def_rw("ignoredNodeIds", &NodePlacementOptions::ignoredNodeIds)
        .def_prop_rw(
            "customCost",
            [](const NodePlacementOptions &o) { return o.customCost; },
            [](NodePlacementOptions &o,
               std::optional<std::function<double(
                   const NodePlacementCandidate &)>> fn) {
                o.customCost = fn ? *fn : nullptr;
            });

    nb::class_<NodePlacementRequest>(
        m, "NodePlacementRequest",
        "Input for the pure geometry place_new_node() overload.")
        .def(nb::init<>())
        .def_rw("nodeSize", &NodePlacementRequest::nodeSize)
        .def_rw("anchors", &NodePlacementRequest::anchors)
        .def_rw("obstacles", &NodePlacementRequest::obstacles)
        .def_rw("options", &NodePlacementRequest::options);

    nb::class_<NodePlacementResult>(m, "NodePlacementResult",
                                    "Result of place_new_node().")
        .def(nb::init<>())
        .def_rw("status", &NodePlacementResult::status)
        .def_rw("usedFallback", &NodePlacementResult::usedFallback)
        .def_rw("candidate", &NodePlacementResult::candidate)
        .def_rw("evaluated", &NodePlacementResult::evaluated)
        .def_rw("reason", &NodePlacementResult::reason);

    m.def("place_new_node",
          [](const NodePlacementRequest &request) {
              return placeNewNode(request);
          },
          "Choose a local position for a new node from a geometry request.",
          nb::arg("request"));

    m.def("place_new_node",
          [](const Graph &graph, const dimensions &nodeSize,
             const std::vector<id_type> &anchorIds,
             const NodePlacementOptions &options) {
              return placeNewNode(graph, nodeSize, anchorIds, options);
          },
          "Choose a local position for a new node relative to anchor nodes "
          "in a Graph. The graph is not modified.",
          nb::arg("graph"), nb::arg("node_size"), nb::arg("anchor_ids"),
          nb::arg("options") = NodePlacementOptions());
}
