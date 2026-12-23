set(ADAPTAGRAMS ${ADAPTAGRAMS_DIR})
set(HOLA_NANO_LIB ${ADAPTAGRAMS}/lib)
set(HOLA_NANO_INCLUDE ${ADAPTAGRAMS}/include)

# Disable LTO: adaptagrams static libs are built without LTO,
# and on Linux the linker may lack the LTO plugin, causing empty .so files
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)

# Build the _core Python module as a cp310-abi3 stable-ABI extension.
# nanobind split mode lets Python 3.10/3.11 build a 3.10-floor abi3 module;
# the separate nanobind-backend package is used at runtime.
# HOLA_NANO_LINKED=ON builds the legacy version-specific linked mode instead
# (used for the optional MinGW/UCRT64 wheel).
if(HOLA_NANO_LINKED)
    nanobind_add_module(_core NB_STATIC hola_nano/_core.cpp)
else()
    nanobind_add_module(_core BACKEND_MODULE nanobind_backend hola_nano/_core.cpp)
endif()
# Hide inline/template instantiations so only PyInit__core and explicit
# nanobind ABI exports leave the extension on ELF/Mach-O platforms.
set_target_properties(_core PROPERTIES VISIBILITY_INLINES_HIDDEN ON)

# nanobind requires C++17; adaptagrams headers are C++14-compatible.
target_compile_features(_core PRIVATE cxx_std_17)
# GCC 16 defaults to C++20, which can emit std::string symbols that do not
# match the MinGW UCRT64 libstdc++; build this target explicitly as C++17.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(_core PRIVATE -std=gnu++17)
endif()
# Optional linked MinGW/UCRT64 builds link the GCC/C++ runtime statically so
# the version-specific extension is self-contained, and discard unreferenced
# sections/symbols.
if(MINGW AND HOLA_NANO_LINKED)
    target_compile_options(_core PRIVATE -ffunction-sections -fdata-sections)
    if(TARGET nanobind-static)
        target_compile_options(nanobind-static PRIVATE
            -ffunction-sections -fdata-sections)
    endif()
    target_link_options(_core PRIVATE
        -static
        -Wl,--gc-sections
        -Wl,--exclude-libs,ALL
        -Wl,--exclude-all-symbols
        -Wl,--strip-all
    )
endif()

if(MSVC)
    # Function-level linking + linker garbage collection and ICF for the
    # MSVC-built stable-ABI extension.
    target_compile_options(_core PRIVATE /Gy /Gw)
    target_link_options(_core PRIVATE /OPT:REF /OPT:ICF /INCREMENTAL:NO)
endif()
if(UNIX AND NOT APPLE)
    # Use the same system libstdc++/libgcc runtime as nanobind-backend;
    # hide symbols from static archives and export only PyInit__core.
    set(HOLA_NANO_EXPORTS_MAP "${CMAKE_CURRENT_BINARY_DIR}/hola_nano_exports.map")
    file(WRITE "${HOLA_NANO_EXPORTS_MAP}"
        "{\n  global:\n    PyInit__core;\n  local:\n    *;\n};\n")
    target_link_options(_core PRIVATE
        -Wl,--exclude-libs,ALL
        "-Wl,--version-script=${HOLA_NANO_EXPORTS_MAP}")
endif()
if(APPLE)
    # Export only the Python module init symbol from the Mach-O bundle.
    set(HOLA_NANO_EXPORTS_LIST "${CMAKE_CURRENT_BINARY_DIR}/hola_nano_exports.list")
    file(WRITE "${HOLA_NANO_EXPORTS_LIST}" "_PyInit__core\n")
    target_link_options(_core PRIVATE
        "-Wl,-exported_symbols_list,${HOLA_NANO_EXPORTS_LIST}")
endif()
# adaptagrams is consumed as an installed static prefix, so the exported
# LIBAVOID_NO_DLL definition from the libavoid CMake target is not propagated.
target_compile_definitions(_core PRIVATE LIBAVOID_NO_DLL)

target_include_directories(_core
    PRIVATE
    ${HOLA_NANO_INCLUDE}
)

# Link order matters on Linux: dependents before dependencies
# libdialect -> libcola, libtopology, libavoid
# libtopology -> libcola, libvpsc, libavoid
# libcola -> libvpsc
# File names come from the toolchain: libdialect.a (gcc, clang), dialect.lib (MSVC).
set(HOLA_NANO_LIBS)
foreach(name IN ITEMS dialect topology cola avoid vpsc)
    list(APPEND HOLA_NANO_LIBS
        ${HOLA_NANO_LIB}/${CMAKE_STATIC_LIBRARY_PREFIX}${name}${CMAKE_STATIC_LIBRARY_SUFFIX})
endforeach()

if(UNIX AND NOT APPLE)
    # Use linker group to handle circular dependencies
    target_link_libraries(_core
        PRIVATE
        -Wl,--start-group
        ${HOLA_NANO_LIBS}
        -Wl,--end-group
    )
else()
    target_link_libraries(_core PRIVATE ${HOLA_NANO_LIBS})
endif()

# Install the extension module (scikit-build-core handles the destination)
install(TARGETS _core LIBRARY DESTINATION .)
