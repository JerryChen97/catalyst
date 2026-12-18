# nanobind suggests including these lines to configure CMake to perform an optimized release build
# by default unless another build type is specified. Without this addition, binding code may run
# slowly and produce large binaries.
# See https://nanobind.readthedocs.io/en/latest/building.html#preliminaries
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()


# Discover the active Python version
find_package(Python REQUIRED
    COMPONENTS Interpreter Development.Module
    OPTIONAL_COMPONENTS Development.SABIModule
)

execute_process(
    COMMAND "${Python_EXECUTABLE}" -c "import nanobind; print(nanobind.cmake_dir())"
    OUTPUT_VARIABLE nanobind_DIR OUTPUT_STRIP_TRAILING_WHITESPACE
)

find_package(nanobind CONFIG REQUIRED)

# Ignore all warnings from nanobind library sources (headers are not enough).
add_compile_options("-w")

# On Windows, the plugin is a static library linked into the `catalyst` executable rather than a
# DLL: a DLL cannot use the MLIR and LLVM code of the executable, which links them statically, and
# whose type IDs are data that a DLL cannot import. The executable loads python3.dll on demand
# instead (/DELAYLOAD, see mlir/tools/catalyst-cli/CMakeLists.txt), after QPDLoader.cpp has loaded
# the Python of the frontend, so `catalyst` still runs without Python when the plugin is not used.
if (WIN32)
    # nanobind and the plugin use exceptions and RTTI, which the LLVM build options turn off.
    string(REPLACE "/EHs-c-" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REPLACE "/GR-" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    remove_definitions(-D_HAS_EXCEPTIONS=0)
    set(qpd_eh_flags /EHsc /GR /U_HAS_EXCEPTIONS /D_HAS_EXCEPTIONS=1)

    nanobind_build_library(nanobind-static-abi3)
    target_compile_definitions(nanobind-static-abi3 PUBLIC Py_LIMITED_API=0x030C0000)
    target_compile_options(nanobind-static-abi3 PRIVATE ${qpd_eh_flags})

    add_library(QuantumPythonDecompositions STATIC
        PythonDriverUtils.hpp
        PythonFunction.cpp
    )
    target_compile_options(QuantumPythonDecompositions PRIVATE ${qpd_eh_flags})
    target_include_directories(QuantumPythonDecompositions PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(QuantumPythonDecompositions PUBLIC nanobind-static-abi3)
    # The plugin uses the generated headers of the Quantum dialect.
    add_dependencies(QuantumPythonDecompositions MLIRQuantum)

    # Python's data cannot be delay-loaded: define its import slots, filled in once Python is
    # loaded (see generate_python_data_imports.py). As object files, they take precedence over
    # python3.lib, which also defines them.
    find_program(QPD_LLVM_NM NAMES llvm-nm HINTS "${LLVM_TOOLS_BINARY_DIR}" REQUIRED)
    set(qpd_data_imports "${CMAKE_CURRENT_BINARY_DIR}/PythonDataImports.cpp")
    add_custom_command(
        OUTPUT "${qpd_data_imports}"
        COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/generate_python_data_imports.py"
            --llvm-nm "${QPD_LLVM_NM}"
            --python-lib "$<TARGET_LINKER_FILE:Python::SABIModule>"
            --output "${qpd_data_imports}"
            "$<TARGET_FILE:QuantumPythonDecompositions>"
            "$<TARGET_FILE:nanobind-static-abi3>"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/generate_python_data_imports.py"
            QuantumPythonDecompositions
            nanobind-static-abi3
        COMMENT "Generating the Python data imports of the Python decomposition rules plugin"
        VERBATIM
    )
    add_library(QuantumPythonDecompositionsData OBJECT "${qpd_data_imports}")
    return()
endif()

nanobind_add_module(QuantumPythonDecompositions
    STABLE_ABI
    NB_SUPPRESS_WARNINGS
    PythonDriverUtils.hpp
    PythonFunction.cpp
)

target_link_libraries(QuantumPythonDecompositions PRIVATE)

# The plugin is loaded into the `catalyst` process after libpython (see QPDLoader.cpp), which
# provides the Python symbols. Windows DLLs cannot leave symbols undefined: there, nanobind links
# the plugin against the Python import library instead.
if (APPLE)
    target_link_options(QuantumPythonDecompositions PRIVATE "LINKER:-undefined,dynamic_lookup")
elseif (NOT WIN32)
    target_link_options(QuantumPythonDecompositions PRIVATE "LINKER:--allow-shlib-undefined")
endif()

target_include_directories(QuantumPythonDecompositions PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Use a constant file name to simplify locating the library (see QPDLoader.cpp)
if (WIN32)
    set(QPD_PREFIX "")
    set(QPD_SUFFIX ".dll")
else()
    set(QPD_PREFIX "lib")
    set(QPD_SUFFIX ".so")
endif()
set_target_properties(QuantumPythonDecompositions PROPERTIES
    PREFIX "${QPD_PREFIX}"
    SUFFIX "${QPD_SUFFIX}"
    POSITION_INDEPENDENT_CODE ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)
