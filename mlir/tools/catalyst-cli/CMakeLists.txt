find_package(Enzyme REQUIRED CONFIG)
message(STATUS "Using EnzymeConfig.cmake in: ${Enzyme_DIR}")

# TODO: remove this once Enzyme exports the static library target
find_library(ENZYME_LIB EnzymeStatic-${LLVM_VERSION_MAJOR} PATHS ${Enzyme_DIR}/Enzyme/)
message(STATUS "Found Enzyme lib: ${ENZYME_LIB}")

include_directories(SYSTEM ${ENZYME_SRC_DIR}/enzyme/Enzyme)

# Experimentally found through removing items
# from llvm/tools/llc/CMakeLists.txt.
# It does make sense that we need the parser to parse MLIR
# and the codegen to codegen.
set(LLVM_LINK_COMPONENTS
    AllTargetsAsmParsers
    AllTargetsCodeGens
)

get_property(dialect_libs GLOBAL PROPERTY MLIR_DIALECT_LIBS)
get_property(conversion_libs GLOBAL PROPERTY MLIR_CONVERSION_LIBS)
get_property(extension_libs GLOBAL PROPERTY MLIR_EXTENSION_LIBS)
set(LIBS
    ${dialect_libs}
    ${conversion_libs}
    ${extension_libs}
    ExternalStablehloLib
    MLIROptLib
    MLIRCatalyst
    catalyst-analysis
    catalyst-transforms
    catalyst-stablehlo-transforms
    MLIRQuantum
    quantum-transforms
    MLIRQRef
    qref-transforms
    MLIRPBC
    pbc-transforms
    MLIRGradient
    gradient-transforms
    MLIRMBQC
    mbqc-transforms
    MLIRMitigation
    mitigation-transforms
    MLIRPauliFrame
    pauli-frame-transforms
    MLIRIon
    ion-transforms
    MLIRRTIO
    rtio-transforms
    MLIRExecutor
    executor-transforms
    MLIRQecLogical
    MLIRQecPhysical
    MLIRCatalystTest
    ${ENZYME_LIB}
    CatalystCompilerDriver
    MLIRTestDialect
)

add_mlir_tool(catalyst-cli catalyst-cli.cpp SUPPORT_PLUGINS)
target_link_libraries(catalyst-cli PRIVATE ${LIBS})
llvm_update_compile_flags(catalyst-cli)
mlir_check_all_link_libraries(catalyst-cli)
export_executable_symbols_for_plugins(catalyst-cli)
set_target_properties(catalyst-cli PROPERTIES OUTPUT_NAME catalyst)

# On Windows, link LLD's COFF linker into the compiler (`catalyst lld-link`), so that compiled
# programs can be linked without an LLVM or Visual Studio installation. It needs an LLVM build with
# LLD (LLVM_ENABLE_PROJECTS="mlir;lld"); without one, the frontend links with clang instead.
if(WIN32)
    find_package(LLD CONFIG QUIET HINTS "${LLVM_DIR}/../lld")
    if(LLD_FOUND)
        message(STATUS "Using LLDConfig.cmake in: ${LLD_CMAKE_DIR}")
        target_include_directories(catalyst-cli SYSTEM PRIVATE ${LLD_INCLUDE_DIRS})
        target_link_libraries(catalyst-cli PRIVATE lldCOFF lldCommon)
        target_compile_definitions(catalyst-cli PRIVATE CATALYST_ENABLE_LLD)
    else()
        message(STATUS "LLD not found: catalyst.exe is built without its linker (catalyst lld-link)")
    endif()
endif()
