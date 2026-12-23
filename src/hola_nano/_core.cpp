#include <nanobind/nanobind.h>

namespace nb = nanobind;

NB_MODULE(_core, m) {
    m.attr("__doc__") =
        "hola_nano._core: C++ bindings for HOLA (Human-like Orthogonal "
        "Layout Algorithm) from adaptagrams.";
}
