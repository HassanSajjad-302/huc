huc_library(huc_interp Interpreter.cpp Routine.cpp Storage.cpp Value.cpp)
target_link_libraries(huc_interp PUBLIC huc_front)
