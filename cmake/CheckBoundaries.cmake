# Deliberately run this as a test so new files are checked without a
# reconfigure and forbidden includes are reported with a source location.
function(check_includes root forbidden)
    file(GLOB_RECURSE files "${root}/*.cpp" "${root}/*.h")
    foreach(file IN LISTS files)
        file(STRINGS "${file}" includes REGEX "^[ \t]*#[ \t]*include")
        foreach(line IN LISTS includes)
            if(root STREQUAL "src/huc0" AND line STREQUAL "#include \"clang/Backend.h\"")
                continue()
            endif()
            if(line MATCHES "include[ \t]*[<\"](${forbidden})")
                message(FATAL_ERROR "Unexpected dependency in ${file}\n${line}")
            endif()
        endforeach()
    endforeach()
endfunction()

# Public and private headers may use LLVM. Keep Clang and HUC implementation
# headers behind their respective library interfaces.
check_includes(include/huc "clang/|front/|analysis/|huc0/|driver/")
check_includes(src/common "clang/|huc/(clang|front|huc0|analysis)/|front/|huc0/|analysis/|driver/")
check_includes(src/clang "huc/(front|analysis|huc0)/|front/|analysis/|huc0/|driver/")
check_includes(src/front "clang/|huc/(analysis|huc0)/|analysis/|huc0/|driver/")
check_includes(src/analysis "clang/|huc/huc0/|huc0/|driver/")
check_includes(src/huc0 "clang/|driver/")
check_includes(src/driver "clang/|front/|analysis/|huc0/")
