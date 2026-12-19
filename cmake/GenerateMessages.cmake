execute_process(
    COMMAND "${TBLGEN}" --dump-json include/huc/common/Diagnostics.td
    COMMAND "${PYTHON}" -I tools/diagnostics.py --emit-cpp --stdin
    OUTPUT_FILE "${OUT}.tmp" COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${OUT}.tmp" "${OUT}")
