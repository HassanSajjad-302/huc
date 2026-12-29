# Keep all compiler state in the ordinary test executable. The Python models
# communicate only through source text, diagnostic codes and source lines.
target_sources(huc_tests PRIVATE Check.cpp)
set(lifetime_command
    "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
    --probe "$<TARGET_FILE:huc_tests>" --huc "$<TARGET_FILE:huc>"
    --out "${CMAKE_CURRENT_BINARY_DIR}/reports")
add_test(NAME lifetime-regressions COMMAND ${lifetime_command} fixed)
add_test(NAME lifetime-nightly COMMAND ${lifetime_command} nightly CONFIGURATIONS Nightly Weekly)
add_test(NAME lifetime-weekly COMMAND ${lifetime_command} weekly CONFIGURATIONS Weekly)
set_tests_properties(lifetime-regressions lifetime-nightly lifetime-weekly
    PROPERTIES LABELS lifetimes)
