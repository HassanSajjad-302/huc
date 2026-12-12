#!/usr/bin/env bash
# Build only the compiler dependencies and validation tools for our supported target.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
src="$root/third_party/llvm-project"
out="${HUC_LLVM_BUILD:-$root/build/llvm-23.1.5}"
if [[ ! -f "$src/llvm/CMakeLists.txt" ]]; then
    echo 'Initialize LLVM with git submodule update --init --depth 1 third_party/llvm-project' >&2
    exit 1
fi
pin=$(git -C "$root" ls-files -s -- third_party/llvm-project | awk '$1 == "160000" {print $2}')
if [[ $(git -C "$src" rev-parse HEAD) != "$pin" ]]; then
    echo "Expected LLVM submodule revision $pin. Run git submodule update --init." >&2
    exit 1
fi
cmake -S "$src/llvm" -B "$out" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG' \
    -DLLVM_TARGETS_TO_BUILD=X86 '-DLLVM_ENABLE_PROJECTS=clang;lld' \
    -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF \
    -DLLVM_PARALLEL_LINK_JOBS=1 -DLLVM_ENABLE_BINDINGS=OFF \
    -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_RTTI=OFF \
    -DLLVM_APPEND_VC_REV=OFF -DLLVM_ENABLE_ZLIB=ON -DLLVM_ENABLE_ZSTD=OFF "$@"
cmake --build "$out" --parallel "${LLVM_JOBS:-6}" --target \
    clang lld llvm-tblgen llvm-config llvm-as llvm-dis opt llc llvm-dwarfdump llvm-objdump FileCheck
