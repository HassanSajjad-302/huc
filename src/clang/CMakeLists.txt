huc_library(huc_clang Session.cpp Compatibility.cpp Records.cpp Facts.cpp Layout.cpp Bridge.cpp)
target_include_directories(huc_clang SYSTEM PRIVATE ${CLANG_INCLUDE_DIRS})
target_link_libraries(huc_clang PUBLIC huc_common PRIVATE huc_llvm_options
    clangFrontend clangCodeGen clangSerialization clangDriver clangParse clangSema
    clangAST clangLex clangBasic ${HUC_LLVM_LIBS})
target_compile_definitions(huc_clang PRIVATE
    HUC_CLANG_PATH="${HUC_LLVM_BUILD}/bin/clang"
    HUC_RESOURCE_PATH="${HUC_LLVM_BUILD}/lib/clang/23")
