cmake_minimum_required(VERSION 3.24)
project(HUC VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(CTest)
option(HUC_SANITIZE "Instrument HUC with ASan and UBSan" OFF)
# Limit peak memory for the Clang AST headers and static LLVM links even
# when Ninja is invoked without a global parallelism limit.
set_property(GLOBAL APPEND PROPERTY JOB_POOLS huc_compile=6 huc_link=1)
if(NOT DEFINED CMAKE_JOB_POOL_COMPILE)
    set(CMAKE_JOB_POOL_COMPILE huc_compile)
endif()
if(NOT DEFINED CMAKE_JOB_POOL_LINK)
    set(CMAKE_JOB_POOL_LINK huc_link)
endif()

find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)

# Deliberately keep the LLVM build out of the default HUC build graph.
include(cmake/Toolchain.cmake)
include(cmake/Diagnostics.cmake)

add_library(huc_options INTERFACE)
target_compile_options(huc_options INTERFACE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
# Template instantiations such as shared_ptr cross library boundaries. Match
# LLVM in every translation unit, including the driver and test runners.
if(NOT LLVM_ENABLE_RTTI)
    target_compile_options(huc_options INTERFACE -fno-rtti)
endif()
if(HUC_SANITIZE)
    target_compile_options(huc_options INTERFACE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(huc_options INTERFACE -fsanitize=address,undefined)
endif()
target_include_directories(huc_options INTERFACE "${PROJECT_SOURCE_DIR}/include")
function(huc_library name)
    add_library(${name} STATIC ${ARGN})
    target_link_libraries(${name} PUBLIC huc_options)
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/src")
endfunction()

huc_library(huc_common
    src/common/Source.cpp
    src/common/Publish.cpp
    src/common/Numbers.cpp
    src/common/Diagnostics.cpp)
# Public numeric values use APInt. Clients need the same headers and
# support library as the compiler, including LLVM's generated headers.
target_link_libraries(huc_common PUBLIC huc_messages huc_llvm_options LLVMSupport)
add_subdirectory(src/clang)
add_subdirectory(src/front)
add_subdirectory(src/analysis)
add_subdirectory(src/interp)
add_subdirectory(src/huc1)
add_subdirectory(src/huc0)
add_subdirectory(src/driver)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
