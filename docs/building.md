# Building and using HUC0

Run the commands from the repository root. [Build from source](#build-from-source),
[compile a program](#compile-a-program), use the [compiler libraries](#compiler-libraries)
or [run the tests](#tests).

The experimental **HUC0 compiler** targets x86-64 Linux with the GNU
runtime. The C++20 driver embeds Clang for C23 blocks and emits LLVM IR,
bitcode, and native objects. The supported entry point is
`fn main() -> i32` in the first module of the root file. A library can
use `lower` without a `main` when its globals require no runtime startup
or shutdown.

## Build from source

Use Git, CMake 3.24 or later, Ninja, Python 3.8 or later, a C++20 compiler,
the target C development files and zlib development files. The test suite
also uses GCC, `timeout` and, when available, GDB. The following commands
use Clang and LLD 20 to bootstrap the pinned LLVM 23.1.5 submodule. Adjust
those host compiler and linker names for your machine.

```sh
git submodule update --init --depth 1 third_party/llvm-project
CC=clang-20 CXX=clang++-20 LLVM_JOBS=6 \
    tools/build-llvm.sh -DLLVM_USE_LINKER=/usr/bin/ld.lld-20

CC="$PWD/build/llvm-23.1.5/bin/clang" \
CXX="$PWD/build/llvm-23.1.5/bin/clang++" \
    cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld
cmake --build build/release
export PATH="$PWD/build/release/src/driver:$PATH"
huc --version
```

[The build script](../tools/build-llvm.sh) builds the X86 target, Clang,
LLD, TableGen and the LLVM tools used by the tests. It checks the source
revision against Git. The first build takes most of the time. The
generated files and libraries stay under `build/`. For changes to HUC
alone, rerun `cmake --build build/release`.

If `ccache` is available, pass `-DCMAKE_C_COMPILER_LAUNCHER=ccache` and
`-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` when configuring HUC. For a new
LLVM build, add `-DLLVM_CCACHE_BUILD=ON` to the build script invocation.

## Compile a program

[The array example](huc0/examples/arrays.huc0) returns zero on
success. From the project root, run the following commands.

```sh
huc check docs/huc0/examples/arrays.huc0
huc lower docs/huc0/examples/arrays.huc0 --out-dir build/ir --emit-bc --emit-obj
huc build docs/huc0/examples/arrays.huc0 --out-dir build/demo -O2 -g
build/demo/bin/arrays
```

For an interactive example, build [Glowtide](../examples/glowtide/README.md).
Open a UTF-8 terminal at least 80 columns wide and 24 rows high. Press
**Enter** to play, **V** to watch a dive or **Q** to quit.

```sh
huc build examples/glowtide/glowtide.huc0 --out-dir build/glowtide -O2
build/glowtide/bin/glowtide
```

- `check` analyzes the translation unit in memory. Use `--dump-ast`,
  `--dump-hir` and `--dump-mir` to inspect the compiler passes.
- `lower` writes `examples/arrays.ll` and `examples/arrays.huc.map`
  under the requested directory. The module name determines the relative
  paths. The map uses half-open byte ranges in the final IR and source
  buffers. `--no-source-map` omits it.
- `build` writes compiler output under `llvm/` and links an executable
  under `bin/` in the selected directory. Use `-o PATH` for another
  executable name. Pass extra objects with `--object PATH`, and library
  paths and libraries with `-L` and `-l`.
- `--import-root DIR` adds a search root. The default is the input
  file's directory. `import app.io;` looks for `app/io.huc0`.
- `-I`, `-D` and `--sysroot` configure C compilation. `-O0` through
  `-O3` apply to both HUC and C. Use `-g` for DWARF information.
- `--diagnostics=json` writes one JSON object per report to standard
  error, including its code, named arguments, source range and notes.
  The compiler stops at the first error. The diagnostic catalog controls
  warning defaults. `-Wall` also enables optional warnings,
  `-Wno-self-address` suppresses one warning, and `-Werror` promotes enabled
  warnings to errors, which are all reported.

At `-O1` the compiler favors compact code. It disables automatic loop
and straight-line vectorization, unrolling and interleaving. See the
[optimization policy](compiler-architecture.md#137-optimization-boundary).

For the full list, run `huc --help`. The compiler can also record the C
inputs of a translation unit and check them on a later invocation.

```sh
huc lower docs/huc0/examples/c-declaration-order.huc0 -O1 \
    --out-dir build/ir --write-dep-record build/c-inputs.json
huc build docs/huc0/examples/c-declaration-order.huc0 -O2 \
    --out-dir build/demo --dep-record build/c-inputs.json
build/demo/bin/c-declaration-order
```

The record tracks module imports, C settings, the target, header and
embedded file digests, and file probes. Changing between `-O0` and an
optimized level requires a fresh record. Clang keeps its module files
(`.pcm`) in memory for one compilation. [Reuse across builds is
deferred](compiler-architecture.md#161-no-caching).

## Compiler libraries

The [compiler API](../include/huc/huc0/Compiler.h) accepts a
`Huc0CompileRequest` and returns artifacts, diagnostics, dependencies
and effective C settings. The driver owns linking. The separate
[analysis interface](../include/huc/analysis/Analysis.h) handles unsaved
file overlays, cancellation and revision-tagged snapshots. After an
error a snapshot holds what was checked before it. Positions use byte
offsets into the snapshot's immutable files. The first source query
builds the index shared by all readers of that revision. Dependency
information is available without building the index. The
[client test](../tests/unit/Client.cpp) shows both APIs.

See the [library boundaries](compiler-architecture.md#4-compiler-libraries-and-dependencies)
for each CMake target and the [API overview](compiler-architecture.md#42-public-compiler-interfaces)
for request and result types.

## Tests

```sh
ctest --test-dir build/release --output-on-failure
build/release/tests/huc_tests --jobs 8 --repeat 2
build/release/tests/huc_tests --filter cleanup-order --jobs 1
```

The compiler tests run in one process with independent sessions on
worker threads. Native programs, GCC fixtures and GDB run as child
processes. GDB needs permission to debug a child process. The tests check
the language examples, diagnostics and their source lines, compiler pass
outputs, generated code, ABI behavior, debug information, and editor
queries. CTest also checks the documentation, TableGen messages and
library boundaries. The [lifetime suite](../tests/lifetimes/README.md) adds
generated tests. Select `-C Nightly -L lifetimes` or `-C Weekly -L lifetimes`
with CTest.

### Optional instrumented build

For a sanitizer build, use the same host Clang for LLVM and HUC. Keep the
instrumented LLVM build separate so its allocator settings agree with
the HUC translation units that include LLVM headers.

```sh
HUC_LLVM_BUILD="$PWD/build/llvm-23.1.5-asan" CC=clang-20 CXX=clang++-20 \
    tools/build-llvm.sh -DLLVM_USE_SANITIZER=Address \
        -DLLVM_USE_LINKER=/usr/bin/ld.lld-20
CC=clang-20 CXX=clang++-20 cmake -S . -B build/sanitized -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG=-g1 \
    -DCMAKE_EXE_LINKER_FLAGS=--ld-path=/usr/bin/ld.lld-20 \
    -DHUC_LLVM_BUILD="$PWD/build/llvm-23.1.5-asan" -DHUC_SANITIZE=ON
cmake --build build/sanitized
ctest --test-dir build/sanitized --output-on-failure
```
