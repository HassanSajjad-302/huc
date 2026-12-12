execute_process(
    COMMAND "${TBLGEN}" --dump-json include/huc/common/Diagnostics.td
    COMMAND "${NODE}" tools/diagnostics.mjs --check --stdin
    COMMAND_ERROR_IS_FATAL ANY)
