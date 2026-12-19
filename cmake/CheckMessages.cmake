execute_process(
    COMMAND "${TBLGEN}" --dump-json include/huc/common/Diagnostics.td
    COMMAND "${PYTHON}" -I tools/diagnostics.py --check --stdin
    COMMAND_ERROR_IS_FATAL ANY)
