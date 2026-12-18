cmake_minimum_required(VERSION 3.26)

project(catalyst_frontend)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# nanobind suggests including these lines to configure CMake to perform an optimized release build
# by default unless another build type is specified. Without this addition, binding code may run
# slowly and produce large binaries.
# See https://nanobind.readthedocs.io/en/latest/building.html#preliminaries
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# Locate Python & nanobind
find_package(Python REQUIRED
    COMPONENTS Interpreter Development.Module NumPy
    OPTIONAL_COMPONENTS Development.SABIModule
)
execute_process(
    COMMAND "${Python_EXECUTABLE}" -c "import nanobind; print(nanobind.cmake_dir())"
    OUTPUT_VARIABLE nanobind_DIR OUTPUT_STRIP_TRAILING_WHITESPACE
)
find_package(nanobind CONFIG REQUIRED)

# These modules run in the Python process, where a package may have loaded an older msvcp140.dll,
# which does not support the constexpr constructor of std::mutex since Visual Studio 2022 17.10.
if(WIN32)
    add_compile_definitions(_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
endif()

# Source file list for `wrapper` module
set(WRAPPER_SRC_FILES
    wrapper.cpp
)

# Create the Python `wrapper` module
# Target the stable ABI for Python 3.12+, which reduces the number of binary wheels that must be
# built (`STABLE_ABI` does nothing on older Python versions).
nanobind_add_module(wrapper STABLE_ABI ${WRAPPER_SRC_FILES})

# Add the NumPy include directory to the library's include paths
target_include_directories(wrapper PRIVATE ${Python_NumPy_INCLUDE_DIRS})

# Use suffix ".so" rather than ".abi3.so" for library file using Stable ABI
# This is necessary for compatibility with setuptools build extensions, which on Windows expect
# ".pyd", the only extension that Python imports there.
if(WIN32)
    set_target_properties(wrapper PROPERTIES SUFFIX ".pyd")
else()
    set_target_properties(wrapper PROPERTIES SUFFIX ".so")
endif()

# On Linux and macOS, setup.py builds the LAPACK custom calls (libcustom_calls) as a setuptools
# extension, whose LAPACK symbols are resolved when a compiled program that links OpenBLAS loads it.
# A Windows DLL cannot leave symbols undefined, and setuptools only builds Python modules there, so
# build it here as a plain DLL that links the OpenBLAS import library of scipy_openblas32.
if(WIN32)
    execute_process(
        COMMAND "${Python_EXECUTABLE}" -c
            "import scipy_openblas32 as m; print(m.get_lib_dir()); print(m.get_library(True))"
        OUTPUT_VARIABLE OPENBLAS_INFO OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY
    )
    string(REPLACE "\n" ";" OPENBLAS_INFO "${OPENBLAS_INFO}")
    list(GET OPENBLAS_INFO 0 OPENBLAS_LIB_DIR)
    list(GET OPENBLAS_INFO 1 OPENBLAS_LIB_NAME)

    add_library(custom_calls SHARED
        libcustom_calls.cpp
        jax_cpu_lapack_kernels/lapack_kernels.cpp
        jax_cpu_lapack_kernels/lapack_kernels_using_lapack.cpp
    )
    target_include_directories(custom_calls PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(custom_calls PRIVATE "${OPENBLAS_LIB_DIR}/${OPENBLAS_LIB_NAME}")
    # Export the lapack_*_ffi functions, which compiled programs call, and produce custom_calls.lib.
    # Keep the DLL and its import library next to each other, where the frontend links them from.
    set_target_properties(custom_calls PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
    )
    target_compile_definitions(custom_calls PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
