set(standard "${PROJECT_SOURCE_DIR}/lib/std.huc1")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${standard}")
file(READ "${standard}" STANDARD_LIBRARY)
configure_file(Standard.hpp.in Standard.hpp @ONLY)
huc_library(huc1
    Environment.cpp
    Workspace.cpp
    Retention.cpp
    Foreign.cpp
    Compiler.cpp
    Session.cpp
    Declarations.cpp
    Headers.cpp
    Operands.cpp
    Deduction.cpp
    ValueArguments.cpp
    Patterns.cpp
    Instances.cpp
    Bindings.cpp
    Builders.cpp
    Handles.cpp
    Construction.cpp
    Nested.cpp
    Fragments.cpp
    Sharing.cpp
    Evaluate.cpp
    Lifetime.cpp
    Intrinsics.cpp
    Prepare.cpp
    Scopes.cpp
    Attributes.cpp
    Records.cpp
    Methods.cpp
    Library.cpp
    Inputs.cpp
    Tokens.cpp
    Output.cpp
    Printer.cpp
    Spellings.cpp
    Inspection.cpp
    Queries.cpp)
target_link_libraries(huc1 PUBLIC huc_analysis PRIVATE huc_interp)
target_include_directories(huc1 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(huc1 PRIVATE HUC_STD_PATH="${standard}")
