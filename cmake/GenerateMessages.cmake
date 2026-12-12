execute_process(
    COMMAND "${TBLGEN}" --dump-json include/huc/common/Diagnostics.td
    COMMAND "${NODE}" tools/diagnostics.mjs --emit-cpp --stdin
    OUTPUT_FILE "${OUT}.tmp" COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${OUT}.tmp" "${OUT}")
