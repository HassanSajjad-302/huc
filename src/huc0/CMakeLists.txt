huc_library(huc_backend Target.cpp Debug.cpp SourceMap.cpp CodeGen.cpp Abi.cpp Emit.cpp Arithmetic.cpp Globals.cpp)
target_link_libraries(huc_backend PUBLIC huc_front huc_clang PRIVATE ${HUC_LLVM_LIBS})
huc_library(huc0 Compiler.cpp InstructionMap.cpp)
target_link_libraries(huc0 PUBLIC huc_analysis PRIVATE huc_backend)
