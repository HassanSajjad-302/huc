set(HUC_LLVM_BUILD "${PROJECT_SOURCE_DIR}/build/llvm-23.1.5" CACHE PATH "Build of the LLVM submodule")
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/third_party/llvm-project/llvm/CMakeLists.txt" OR
   NOT EXISTS "${HUC_LLVM_BUILD}/lib/cmake/clang/ClangConfig.cmake")
    message(FATAL_ERROR "Initialize the LLVM submodule and run tools/build-llvm.sh first")
endif()
if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" ls-files --stage -- third_party/llvm-project
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" OUTPUT_VARIABLE gitlink COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/third_party/llvm-project"
        OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(NOT gitlink MATCHES "^160000 ${revision} ")
        message(FATAL_ERROR "LLVM revision differs from the gitlink. Run git submodule update --init")
    endif()
endif()

# LLVM's inline allocator methods have to agree with their library build.
file(STRINGS "${HUC_LLVM_BUILD}/CMakeCache.txt" instrumentation REGEX "^LLVM_USE_SANITIZER:")
if(HUC_SANITIZE AND NOT instrumentation MATCHES "Address")
    message(FATAL_ERROR "HUC_SANITIZE needs an AddressSanitizer build of LLVM. See README.md.")
endif()
if(NOT HUC_SANITIZE AND instrumentation MATCHES "Address")
    message(FATAL_ERROR "Select an ordinary LLVM build or enable HUC_SANITIZE.")
endif()
foreach(tool clang clang++ ld.lld llvm-tblgen)
    if(NOT EXISTS "${HUC_LLVM_BUILD}/bin/${tool}")
        message(FATAL_ERROR "Missing ${tool}. Complete the toolchain build with tools/build-llvm.sh.")
    endif()
endforeach()

set(LLVM_DIR "${HUC_LLVM_BUILD}/lib/cmake/llvm")
set(Clang_DIR "${HUC_LLVM_BUILD}/lib/cmake/clang")
find_package(LLVM CONFIG REQUIRED PATHS "${LLVM_DIR}" NO_DEFAULT_PATH)
find_package(Clang CONFIG REQUIRED PATHS "${Clang_DIR}" NO_DEFAULT_PATH)
if(NOT LLVM_PACKAGE_VERSION STREQUAL "23.1.5" OR NOT "X86" IN_LIST LLVM_TARGETS_TO_BUILD)
    message(FATAL_ERROR "HUC requires LLVM/Clang 23.1.5 with the X86 target")
endif()
add_library(huc_llvm_options INTERFACE)
target_include_directories(huc_llvm_options SYSTEM INTERFACE ${LLVM_INCLUDE_DIRS})
llvm_map_components_to_libnames(HUC_LLVM_LIBS
    Core BitWriter IRReader Linker Support Target Passes CodeGen AsmPrinter
    X86CodeGen X86AsmParser X86Desc X86Info X86Disassembler)
