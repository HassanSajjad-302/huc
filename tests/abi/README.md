# Measuring HUC0 calling costs

The runner counts instructions in x86-64 Linux object files emitted by
`huc lower` at `-O2`. The [baseline](costs/x86_64.json) uses LLVM 23.1.5
and covers 33 measurements.

| Inputs | Measurements |
|---|---|
| [handles.huc0](costs/handles.huc0) | [Small owners and pairs](../../docs/huc0/abi-comparison.md#51-x86-64-linux-compiler-results), H1–H5 and P1–P2 |
| [buffers.huc0](costs/buffers.huc0) | [Text transfers](../../docs/huc0/abi-comparison.md#61-x86-64-linux-compiler-results), T1–T6, the unmarked T6 control and [two more builds of T2–T4](../../docs/huc0/abi-comparison.md#63-private-calls-and-inlining) |
| [arguments.huc0](costs/arguments.huc0) | [Reading an argument in a loop](../../docs/huc0/abi-comparison.md#64-reading-an-argument-in-a-loop), A1–A3 |
| [results.huc0](costs/results.huc0) | [Result placement](../../docs/huc0/abi-comparison.md#71-x86-64-linux-compiler-results), R1–R5 with and without `[result]` |

## Run

With a [configured HUC build](../../README.md#building-the-compiler) and
testing enabled, run these commands at the repository root.

```sh
cmake --build build/release --target measure-abi
ctest --test-dir build/release -R '^abi-counts$' --output-on-failure
```

The build target prints the table and saves a fresh directory under
`build/release/tests/abi/` containing LLVM IR, object files, source maps,
disassembly with relocations, and `counts.json`. CTest checks the counts
and exits with a failure if any measured function differs, even if two
changes cancel each other out within one row.

### Standalone use

Copy [measure.py](measure.py) and the [costs](costs) directory together.
Use Python 3.8 or later, an x86-64 Linux HUC0 compiler and `llvm-objdump`. The
measurements require no link step, other language compilers or LLVM
source tree. From the directory containing the script, run

```sh
python3 measure.py --huc /path/to/huc --objdump /path/to/llvm-objdump --check
```

The default tool names on `PATH` are `huc` and `llvm-objdump`. Override them
with the flags above or the environment variables `HUC` and
`LLVM_OBJDUMP`. Use `--keep DIR` to save the files under a new subdirectory
of `DIR` and `--json` for machine-readable output. Without `--check` a
count difference is informational. A failed compilation, missing symbol,
wrong object format or incomplete disassembly always fails the run.

## How to count

1. Compile each input independently with
   `--target x86_64-unknown-linux-gnu --cpu x86-64 -O2 --emit-obj`.
   The compiler sees each caller and callee in one HUC translation unit.
   In the original rows, `[noinline]` preserves the measured calls.
   An exported address lookup keeps each function and its native
   signature available. The lookup function lies outside every count.
2. The external C declarations stand for opaque operations such as
   opening a file, filling a buffer or releasing it. The body of `Text`'s
   initializer passes the destination address and a string to `text_init`.
   Its fields use `[noinit]` so the helper supplies the initial values.
   The compiler inlines the forwarding initializer. There is no source
   translation to C or editing of the generated IR.
3. Run `llvm-objdump -drt` on each object. For a function named
   `__huc.<module>::<name>`, take its start and byte size from the ELF
   symbol table. Count decoded instructions covering that exact range.
   Include both arms of a branch and each call or jump once. Exclude
   labels, relocation records, alignment between functions and the
   bodies of opaque helpers. The Bytes column and JSON `codeBytes`
   sum the encoded sizes of those same instructions.
4. For the two R3 rows, count only the instructions from the target of
   the backward conditional branch through the branch itself. The
   `loopCalls` entries identify the required call to `weigh` by its
   relocation. A missing or ambiguous loop or a different helper fails
   the measurement. The table labels these rows `(loop)` and the JSON
   includes `loopCall`. The full listings are in `costs/results.asm`
   under the saved output directory. A1–A3 count the whole function.
5. Sum the functions listed in [x86_64.json](costs/x86_64.json) for each
   row. For example, H1 includes `peek` and `open`. T1 counts only
   `assign`. T6 counts only `build`, with a separate unmarked control.
   The per-function numbers in the manifest are the checked baseline.

For T2–T4 the runner also creates two inputs from `buffers.huc0` in
the output directory. In both it removes the address lookups for
`consume` and `keep`. The `-private` rows retain `[noinline]`. The
`-inline` rows remove that attribute from those two functions and
require both callees to disappear. The caller addresses stay exposed.
Use `--keep` to inspect the generated inputs alongside their objects.

These are static counts. A call to copy a large buffer counts once,
regardless of its runtime cost. When changing LLVM or the compiler,
inspect the saved objects and IR before adjusting an expectation.
The runner never rewrites the baseline.

## What the other tests verify

The [argument tests](arguments.huc0) check aliasing of a non-relocatable
parameter, overlapping input and output arrays and cleanup after
argument promotion. A3 leaves the field unwritten when no input is
positive, then checks every prefix of a 1,000-element input with a
known field value. The [empty structure tests](../execute/empty-abi.huc0)
check layout, argument order, distinct addresses and destruction.

[Code generation tests](../unit/CodeGen.cpp) check the native register
and address conventions, cleanup in H4 and T2, and direct forwarding in
T6 and R5. An indirect native result travels through an ordinary first
pointer parameter. The tests check that definitions, direct calls, calls
through function values and virtual dispatch agree on the storage
guarantees for [arguments](../../docs/huc0/abi.md#41-indirect-argument-storage)
and [results](../../docs/huc0/abi.md#53-storage-for-an-indirect-result).
At `-O2` and `-O3` they check for vector loads in A3 and packed multiplies
under strict floating-point rules.

The [result tests](results.huc0) import the measured HUC0 functions
and link [separate helper definitions](results.c) at `-O0` and `-O2`.
They check both R2 cleanup orders, all R3 accumulators, floating-point
edge cases in R4 and all 4096 bytes of R5. An extra R5 case verifies
that a write to the vacated local leaves the returned block intact.
The [variable-length loop](../execute/vectorization.huc0) exercises
short ranges, scalar tails, in-place operations and overlapping buffers.

The [boundary fixture](boundary.huc0) passes the same three-word record
through direct and indirect HUC calls and a separately compiled C function.
For the C call on x86-64 Linux, the caller puts an argument copy on the
stack and the callee returns the supplied result address in `rax`. The
native call passes the argument by address and the callee need not
return the destination address. Runtime tests cover `-O0` and `-O2`.
