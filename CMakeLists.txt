cmake_minimum_required(VERSION 3.26...3.30)

project(hola-nano VERSION "${SKBUILD_PROJECT_VERSION}" LANGUAGES CXX)

option(HOLA_NANO_LINKED "Build version-specific linked mode (Windows ARM64 Python 3.10 or explicit MinGW/UCRT64); default is stable-ABI split mode" OFF)

if(MINGW AND NOT HOLA_NANO_LINKED)
    message(FATAL_ERROR
        "nanobind split mode (cp310-abi3) requires the official nanobind-backend "
        "wheel, which uses the MSVC ABI on Windows. Build with MSVC x64; "
        "MinGW/UCRT64 builds cannot load the official backend module.")
endif()

# Build adaptagrams from the pinned submodule when its install prefix is absent.
# Plain CMake, not scripts/setup.sh, so the build needs no bash or make on Windows.
set(ADAPTAGRAMS_SRC "${CMAKE_SOURCE_DIR}/third-party/adaptagrams")
set(ADAPTAGRAMS_BUILD "${CMAKE_SOURCE_DIR}/build/adaptagrams-build")
set(ADAPTAGRAMS_DIR "${CMAKE_SOURCE_DIR}/build/adaptagrams-install")

function(adaptagrams_run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "adaptagrams setup failed: ${ARGN}")
    endif()
endfunction()

if(NOT EXISTS "${ADAPTAGRAMS_SRC}/cola/libdialect/nodeplacement.cpp")
    message(FATAL_ERROR
        "adaptagrams submodule at ${ADAPTAGRAMS_SRC} is missing or incomplete; "
        "run: git submodule update --init --recursive")
endif()

if(NOT EXISTS "${ADAPTAGRAMS_DIR}")
    # Build adaptagrams with this build's generator and toolchain, so MSVC,
    # MinGW and macOS arch settings match the extension module.
    # Static libraries and lib/include install dirs match src/CMakeLists.txt.
    set(ADAPTAGRAMS_ARGS
        -DBUILD_SHARED_LIBS=OFF
        -DCMAKE_INSTALL_LIBDIR=lib
        -DCMAKE_INSTALL_INCLUDEDIR=include
        -G "${CMAKE_GENERATOR}")
    if(NOT CMAKE_CONFIGURATION_TYPES)
        # Keep static adaptagrams libraries in Release so their MSVC runtime
        # (/MD) matches the extension module built by scikit-build-core.
        list(APPEND ADAPTAGRAMS_ARGS -DCMAKE_BUILD_TYPE=Release)
    endif()
    if(MINGW)
        # Allow the linker to drop unused functions/data from the static libs
        # when linking the extension module.
        list(APPEND ADAPTAGRAMS_ARGS
            "-DCMAKE_CXX_FLAGS=-ffunction-sections -fdata-sections")
    elseif(UNIX)
        # Section GC + hidden visibility so only PyInit_* is exported from the
        # static adaptagrams libraries.
        list(APPEND ADAPTAGRAMS_ARGS
            "-DCMAKE_CXX_FLAGS=-ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden")
    endif()
    if(MSVC)
        # Function-level linking + global data optimization so the final link
        # with /OPT:REF,ICF can discard unused adaptagrams code.
        list(APPEND ADAPTAGRAMS_ARGS
            "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /Gy /Gw")
    endif()
    if(CMAKE_GENERATOR_PLATFORM)
        list(APPEND ADAPTAGRAMS_ARGS -A "${CMAKE_GENERATOR_PLATFORM}")
    endif()
    if(CMAKE_GENERATOR_TOOLSET)
        list(APPEND ADAPTAGRAMS_ARGS -T "${CMAKE_GENERATOR_TOOLSET}")
    endif()
    set(forwarded CMAKE_MAKE_PROGRAM CMAKE_OSX_ARCHITECTURES
                  CMAKE_OSX_DEPLOYMENT_TARGET)
    if(NOT CMAKE_GENERATOR MATCHES "Visual Studio")
        list(APPEND forwarded CMAKE_CXX_COMPILER)
    endif()
    foreach(var IN LISTS forwarded)
        if(${var})
            # Escape ';' so a list value such as "arm64;x86_64" stays one argument.
            string(REPLACE ";" "\;" value "${${var}}")
            list(APPEND ADAPTAGRAMS_ARGS "-D${var}=${value}")
        endif()
    endforeach()

    message(STATUS "Building adaptagrams from pinned submodule")
    adaptagrams_run("${CMAKE_COMMAND}" -S "${ADAPTAGRAMS_SRC}/cola"
        -B "${ADAPTAGRAMS_BUILD}" ${ADAPTAGRAMS_ARGS})
    adaptagrams_run("${CMAKE_COMMAND}" --build "${ADAPTAGRAMS_BUILD}"
        --config Release --parallel)
    adaptagrams_run("${CMAKE_COMMAND}" --install "${ADAPTAGRAMS_BUILD}"
        --config Release --prefix "${ADAPTAGRAMS_DIR}")
endif()

# Set default build type
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# Find Python and nanobind. Development.SABIModule is only needed for the
# default stable-ABI split mode on Windows.
if(HOLA_NANO_LINKED)
    find_package(Python 3.10 COMPONENTS Interpreter Development.Module REQUIRED)
else()
    find_package(Python 3.10 COMPONENTS Interpreter Development.Module Development.SABIModule REQUIRED)
endif()
if(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    if(HOLA_NANO_LINKED)
        message(STATUS "Building Windows ARM64 linked extension (no nanobind-backend required)")
    elseif(Python_VERSION VERSION_LESS "3.11")
        message(FATAL_ERROR
            "nanobind-backend has no cp310 win_arm64 wheel. For native Windows ARM64 "
            "Python 3.10 build with -C skbuild.wheel.py-api= -C "
            "cmake.define.HOLA_NANO_LINKED=ON, or use Python 3.11+.")
    elseif(DEFINED SKBUILD_SABI_VERSION AND SKBUILD_SABI_VERSION STREQUAL "3.10")
        message(FATAL_ERROR
            "nanobind-backend has no cp310 win_arm64 wheel; build Windows ARM64 "
            "abi3 wheels with -C skbuild.wheel.py-api=cp311 (or newer).")
    endif()
endif()
execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE nanobind_ROOT
)
find_package(nanobind CONFIG REQUIRED)

# Add source subdirectory
add_subdirectory(src)
