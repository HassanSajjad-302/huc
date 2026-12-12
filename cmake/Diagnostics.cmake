find_program(HUC_NODE node REQUIRED)
set(HUC_TBLGEN "${HUC_LLVM_BUILD}/bin/llvm-tblgen")
set(HUC_GENERATED "${PROJECT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${HUC_GENERATED}")
add_custom_command(
    OUTPUT "${HUC_GENERATED}/DiagnosticMessages.hpp"
    COMMAND "${CMAKE_COMMAND}" "-DNODE=${HUC_NODE}" "-DTBLGEN=${HUC_TBLGEN}"
        "-DOUT=${HUC_GENERATED}/DiagnosticMessages.hpp" -P cmake/GenerateMessages.cmake
    DEPENDS tools/diagnostics.mjs include/huc/common/Diagnostics.td cmake/GenerateMessages.cmake "${HUC_TBLGEN}"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" VERBATIM)
add_custom_target(generate_messages DEPENDS "${HUC_GENERATED}/DiagnosticMessages.hpp")
add_library(huc_messages INTERFACE)
add_dependencies(huc_messages generate_messages)
target_include_directories(huc_messages INTERFACE "${HUC_GENERATED}")
