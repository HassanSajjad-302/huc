huc_library(huc_link Link.cpp)
target_link_libraries(huc_link PUBLIC huc_common)
target_compile_definitions(huc_link PRIVATE HUC_CLANG_PATH="${HUC_LLVM_BUILD}/bin/clang" HUC_LLD_PATH="${HUC_LLVM_BUILD}/bin/ld.lld")
huc_library(huc_driver Command.cpp)
target_link_libraries(huc_driver PUBLIC huc0 huc1 huc_link)
target_compile_definitions(huc_driver PRIVATE
    HUC_VERSION="${PROJECT_VERSION}" HUC_LLVM_VERSION="${LLVM_PACKAGE_VERSION}")

add_executable(huc Main.cpp)
target_include_directories(huc PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(huc PRIVATE huc_driver)
