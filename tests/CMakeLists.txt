find_package(Threads REQUIRED)
find_program(HUC_GDB gdb)
find_program(HUC_GCC gcc REQUIRED)

add_test(NAME docs
    COMMAND "${Python3_EXECUTABLE}" -I tools/check-design-docs.py
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME messages
    COMMAND "${CMAKE_COMMAND}" "-DPYTHON=${Python3_EXECUTABLE}" "-DTBLGEN=${HUC_TBLGEN}"
        -P cmake/CheckMessages.cmake
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME boundaries
    COMMAND "${CMAKE_COMMAND}" -P cmake/CheckBoundaries.cmake
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")

add_library(check_messages OBJECT unit/diagnostics.cpp)
target_link_libraries(check_messages PRIVATE huc_messages huc_options)

# These tests build with the same includes as an external C++ client.
add_library(huc_client_tests OBJECT unit/Client.cpp unit/StageClient.cpp)
target_link_libraries(huc_client_tests PRIVATE huc0 huc1)
target_include_directories(huc_client_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(huc_tests
    support/Runner.cpp
    support/Programs.cpp
    clang/Integration.cpp
    clang/Imports.cpp
    unit/Source.cpp
    unit/Syntax.cpp
    unit/Printer.cpp
    unit/Interpreter.cpp
    unit/Stage.cpp
    unit/Staging.cpp
    unit/StageExecution.cpp
    unit/StageDeclarations.cpp
    unit/StageLayouts.cpp
    unit/StageNames.cpp
    unit/StageScopes.cpp
    unit/Modules.cpp
    unit/Check.cpp
    unit/Control.cpp
    unit/Constants.cpp
    unit/Types.cpp
    unit/Numeric.cpp
    unit/Verify.cpp
    unit/Lifetimes.cpp
    unit/Analysis.cpp
    unit/Debug.cpp
    unit/Golden.cpp
    unit/CodeGen.cpp
    unit/Driver.cpp
    unit/Records.cpp
    unit/Robustness.cpp)
target_include_directories(huc_tests PRIVATE "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
# Clang and GCC diagnose a discarded Fixture under different warning groups.
target_compile_options(huc_tests PRIVATE -Werror=unused-value -Werror=unused-result)
target_link_libraries(huc_tests PRIVATE
    huc_client_tests huc_driver huc_backend Threads::Threads ${HUC_LLVM_LIBS})
target_compile_definitions(huc_tests PRIVATE
    HUC_TEST_ROOT="${PROJECT_SOURCE_DIR}"
    HUC_GCC="${HUC_GCC}"
    HUC_OBJDUMP="${HUC_LLVM_BUILD}/bin/llvm-objdump"
    HUC_DWARFDUMP="${HUC_LLVM_BUILD}/bin/llvm-dwarfdump")
if(HUC_GDB)
    target_compile_definitions(huc_tests PRIVATE HUC_GDB="${HUC_GDB}")
endif()
add_test(NAME compiler COMMAND huc_tests)
set_tests_properties(compiler PROPERTIES TIMEOUT 180)

# Exercise the built driver and measure its final object files. Keep the
# instruction baseline separate from the ABI and execution assertions.
set(abi_measurement
    "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/abi/measure.py"
    --huc "$<TARGET_FILE:huc>" --objdump "${HUC_LLVM_BUILD}/bin/llvm-objdump")
add_test(NAME abi-counts COMMAND ${abi_measurement} --check)
set_tests_properties(abi-counts PROPERTIES TIMEOUT 60 LABELS "abi")
add_custom_target(measure-abi
    COMMAND ${abi_measurement} --keep "${CMAKE_CURRENT_BINARY_DIR}/abi"
    DEPENDS huc USES_TERMINAL VERBATIM)

# The terminal game has its own entry point and needs a pseudo-terminal.
add_test(NAME glowtide
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/glowtide/check.py"
        "$<TARGET_FILE:huc>" "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(glowtide PROPERTIES TIMEOUT 60 LABELS "examples")

option(HUC_FUZZ "Build the in-process frontend fuzzer with host Clang" OFF)
if(HUC_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR NOT HUC_SANITIZE)
        message(FATAL_ERROR "HUC_FUZZ needs a Clang host and HUC_SANITIZE=ON")
    endif()
    foreach(t huc_front huc_analysis huc_common)
        target_compile_options(${t} PRIVATE -fsanitize=fuzzer-no-link)
    endforeach()
    add_executable(huc_fuzz fuzz/Analyze.cpp)
    target_link_libraries(huc_fuzz PRIVATE huc_analysis)
    target_compile_options(huc_fuzz PRIVATE -fsanitize=fuzzer)
    target_link_options(huc_fuzz PRIVATE -fsanitize=fuzzer)
endif()

add_subdirectory(lifetimes)
