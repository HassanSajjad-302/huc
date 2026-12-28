# HUC

**Hassan's Update on C**

HUC is an experimental, unchecked systems programming language aimed at being a
smaller alternative to C++, not a memory-safe alternative to Rust.

[Build and run HUC0 on x86-64 Linux](#building-the-compiler) or
[play Glowtide](examples/glowtide/README.md), a terminal arcade game
written in HUC0. The staging features below describe the HUC1 design.

Its two central ideas are:

- One staging model for generics, compile-time execution, reflection, and code
  generation: `<...>` marks deferred definitions and their parameters; suffix `1`
  marks compiler storage, imports, and control flow; `@` evaluates at compile
  time; `#` inserts generated code.
- A small value model: Basic values copy implicitly, Advanced values never
  do, and raw `T*` pointers observe without extending lifetimes.

Compiler helpers use the same `fn` spelling, and
[ordinary functions run in the compiler](docs/huc1/huc1-specification.md#41-ordinary-functions-in-compiler-execution)
without a marker. Structures, methods, pointers, floating point, and
[compile-time allocation](docs/huc1/huc1-specification.md#43-compile-time-allocation)
all work; runtime memory, foreign calls, and untracked external effects are
excluded, and undefined behavior is a compile-time error. Compile-time data can
persist in `let1` storage across calls. Ordinary functions appear in HUC0.
The translator checks ordinary inline methods just after their structure.
Generic functions, including `fn helper<>()`, and methods of generic
structures need a runtime body only on demand. Their bodies wait until
the end of the requesting file. Compiler calls execute immediately.

Declarations use `fn`, `struct`, and `let`, with angle-bracket parameters for
families: `fn choose<T: auto>(left: T, right: T)`. A second list supplies a
specialization pattern: `<T: auto><T*>` is partial; `<><i32>` is complete.
Function calls may omit angles when arguments are deduced, defaulted, or absent:
`choose(a, b)` and `@helper()`.
Generic variables always use a block: `let value<T: auto> { let value: T = T(); }`.
The outer header has no attributes or binding `mut`; the same-name inner
declaration supplies the variable's attributes, mutability, type, and initializer.
`let1` declares compiler storage. `import1` gives compiler-only access to a
user module. Every HUC1 file can use the built-in
[`meta::` namespace](docs/huc1/huc1-specification.md#21-bootstrap-boundary)
without an import. Each module has its own state, so changing
an imported `let1 mut` does not change the dependency or a sibling module.
Imports merge completed states in source order: the later value wins for the
same object, even if unchanged. Pointers, structures, and allocations follow
the same rule. Declaring the same name twice is still an error. `if1`, `for1`,
and `while1` decide which code is prepared. Fields and working locals use `let`.
Compiler-only types and operations are accepted for compiler use, but cannot
survive in runtime storage, signatures, or executable code.

Compiler calls use the caller's active state; retained runtime definitions and
type layouts use their defining module's state. See the
[module-state walkthrough](docs/huc1/compilation-model.md#87-one-walkthrough-values-objects-and-pointers).

Specializations are selected by structural patterns, without declaration-level
conditions. Use `if1` inside a selected body to choose code or report an invalid
request with
[`meta::error(message)`](docs/huc1/huc1-specification.md#36-explicit-compile-time-errors).
A failed body does not cause another specialization to be tried. Patterns cover
C++'s structural forms, including repeated binders such as `<T, T>` and family
binders such as `<C<T>>`, so traits like `is_same` are library code.

Each file is a module with its own namespace. HUC1 imports only `.huc1`
files and HUC0 imports only `.huc0` files. `import` processes source once
as part of the same translation unit, preserving the imported code's lexical
scope. A file gains access to other source modules through direct imports
and re-exports with `pub import`. Declarations are private to their file unless
marked `pub`. A specialization lives in the file that declares its family or
one of its types. Generics can accept caller-defined types without reverse
imports. Staging writes one flattened HUC0 file, using `module name;` sections
to preserve namespaces. The [compilation model](docs/huc1/compilation-model.md)
explains these rules.

C code is used directly. A module includes C headers in an `extern "C" { ... }`
block, and HUC code names C functions, types, and constants through `c::`, as
in `c::puts("hello")`. A Clang library embedded in the compiler reads the C
text, so HUC never repeats a C declaration. See
[C integration](docs/huc0/c-integration.md).

Generated code is a value. Compile-time functions return `meta::Code`,
built with `meta::local` or `meta::around`, and
`#code;` inserts it where the `#` appears. `@` evaluates an expression; it does
not insert the value that comes back, so `let x: i32 = @compute();` never
inserts code into its caller. A direct module action, such as
`@meta::module(text);`, can publish declarations. Inside an `@`
or `#` operand, and in code already running in the compiler, compiler calls
need no further `@`.

Built-in [attributes](docs/huc0/huc0-specification.md#49-attributes) use one
bracket syntax right after the keyword: `struct [align(64)] Slot`,
`struct [pack(1)] Header`, `let [bits(3)] mut mode: u32;`,
`fn [inline] add(...)`, and `if [unlikely] (err)`. A generic `fn` or `struct`
header's list can use the family's parameters. A runtime request can
need the signature before the body is prepared.
Generic `let` puts its attributes only on the inner declaration. Outside a
generic variable's selection body, `#` can generate attributes. HUC has no
user-defined attributes.

Compiler calls use ordinary parameters: the argument decides whether each
receives a **value binding** or an **expression binding**. A `let1` or actual
compiler local supplies a value; a runtime `let` supplies an unevaluated
expression. `meta::is_expr_param(name)` lets `if1` select the right branch
without reading the argument. `meta::expr(name)` extracts an expression
binding's HUC0 text. Existing deduction and partial specialization can choose
traversal code for a vector, set, or custom container. Expression bindings do
not expose runtime objects; ordinary runtime calls keep their value semantics.

Extracted expressions remain text, not bound syntax handles. Names resolve
again where `#` inserts the text; generated names can shadow them. The resulting
code receives ordinary checks and lifetime rules, with no capture-specific
ownership or lifetime extension. See the
[typed loop builder](docs/huc1/use-cases-and-examples.md#74-a-generated-loop-around-an-original-block).

Text generation has two
[generation modes](docs/huc1/huc1-specification.md#31-program-mode-and-evaluation-mode):
**program mode** prepares the HUC0 program; **evaluation mode** prepares a private
body for the compiler to execute. Inserted local code is parsed and checked
in both. `meta::module(text)` and `meta::module_before(text)` are
explicit program-mode actions; calling them in evaluation mode is an error.
Builders return text and their callers choose the action. Local `Code` values
still insert with `#`, including `around` blocks. Generated text is HUC1 and
is processed at its insertion point. Ordinary names must be declared before use.

[Declarations and preparation](docs/huc1/declarations-and-preparation.md) define
forward declarations, incomplete types, `impl` blocks, explicit receivers,
static functions, and `specialize` for another module's family. Inline
methods see their complete structure. In program mode, generic functions
and methods use an end-of-file queue. HUC1 resolves overloads once and
prints distinct names in HUC0. It puts every method body in an `impl`.
Handwritten HUC0 and HUC1 allow inline bodies. Compiler execution needs
the definition at the call and permits at most 512 active HUC calls.

[Every compile-time call runs again](docs/huc1/huc1-specification.md#42-repeated-compiler-calls),
even with identical arguments; only an explicit `let1` keeps a result. The
compiler still tracks definition identity and publishes each program definition
once; repeated runtime references do not repeat generation.

HUC has no general reference type. `T*`, `T**`, and longer pointer chains are
non-owning raw-pointer types. Use unary `&value` to get a non-owning pointer
to an inline value or storage slot, including a pointer slot. It cannot be
overloaded. When an integer address is needed, use the explicit cast
`ptr_as<usize>(&value)`. HUC intrinsics use unqualified names, not `std::`
names; ordinary library APIs remain separate.

**Basic values copy implicitly; Advanced values never do.** Numbers, raw
pointers, and arrays of Basic elements are Basic. A structure is Basic if
all its fields and its base part, if any, are Basic, it declares neither
`copy` nor `drop`, and it has neither `[nocopy]` nor `[norelocate]`.
Other structures are Advanced. Fixed arrays `T[N]` have their
element type's category and automatically clean up their elements. Use
`copy value` for an explicit duplicate. Advanced structures support it with a
`copy()` method. For an Advanced structure with no written method, HUC1
adds the one-line declaration `fn [fieldwise] copy(&self) -> T;` if every
field and the base part can be copied, unless `[nocopy]`, explicit
`[norelocate]`, or a written `drop` stops it. A structure with a `drop`
that is correct for a field-by-field copy writes that line itself. The
author can still write `copy()` by hand. HUC1 also adds the usual inits to
a structure that declares none. HUC0 adds nothing: the printer writes the
added declarations into the HUC0 text.

An Advanced transfer is bitwise relocation, not C++ move construction.
It makes the entire source inactive: the source can no longer be used as a
value until reinitialized. The transfer does not run the source's `drop` or
clean up its fields, and it does not require clearing the source bytes.
The destination becomes responsible for cleanup. A type marked `[norelocate]`
or made non-relocatable by an inline component cannot bind from an existing
value by relocation; that is an error, not an implicit copy. Constructors,
direct factory results and supported explicit copies still build it in place.
`drop name;` destroys a local early, and the name is unusable until it is
assigned again. `name.[active] = false;` cancels a local's cleanup without
destroying anything, and `name.[active] = true;` tells the compiler that a
value is there. `[noinit]` on a `let` skips its initialization. A local then
has no value until its first assignment, and a use before that is a
compile-time error.

Unconsumed temporaries live until their full expression finishes, usually at
the semicolon. A temporary used by `print(make_text().view())` stays alive
through the call; saving only its view does not extend its lifetime. See
[temporary lifetimes](docs/huc0/value-semantics.md#91-when-temporary-values-are-destroyed).

Declarations use `name: Type`, with `mut` before a writable name. Conditions
stay parenthesized, control-flow bodies require braces, and returning a value
uses explicit `return`. Digit separators and trailing commas are optional. A small
[formatting guide](docs/formatting.md) gives a default style without making
spacing or indentation part of the grammar.

```huc
module readme.example;

import std.io as io;

struct Widget {
    let value: i32;

    fn init(&mut self, value: i32) : value = value {
    }

    fn copy(&self) -> Widget {
        return Widget(self.value);
    }
}

fn inspect(widget: Widget*) -> void {
    io::println(widget->value);
}

fn consume(widget: Widget) -> void {
    inspect(&widget);
} // destroys the transferred value unless it was transferred onward

fn main() -> i32 {
    let mut first: Widget = Widget(42);
    inspect(&first); // observes; first is unchanged

    let mut second: Widget = first; // transfers; first is inactive
    let third: Widget = copy second; // explicit logical duplication
    consume(second); // transfers; second becomes inactive
    inspect(&third);
    return 0;
}
```

HUC intentionally permits dangling raw pointers, null dereferences, unchecked
pointer arithmetic, access to relocated storage through raw pointers, data
races, and other forms of undefined behavior. Its goal is lower language
complexity and low runtime cost, not static memory safety. HUC does require
one compile-time check: a directly tracked local or parameter cannot be used
where it may be inactive, even if only one branch leaves it inactive. That
is after a transfer or a `drop`, and before the first assignment of a
`[noinit]` local. Assigning it a new value makes it usable again. Pointer
extraction does not update that tracked state; its lifetime and cleanup
obligations remain the programmer's responsibility.

## Value and pointer assignment

The table uses **destination type = source type**. `T` means an inline,
non-pointer value; `T*` observes a `T`. These are ordinary bindings,
without an explicit `copy`. The same rules apply to initialization,
assignment, arguments, and returns.

Assume the underlying `T` matches, mutation permissions are compatible, and
source and destination are distinct slots:

| Combination | Meaning | Source afterward |
|---|---|---|
| `T = T` from an existing value | Basic: copy. Relocatable Advanced: relocate an eligible source. Non-relocatable: error. | Basic: unchanged. After relocation: inactive, with no source cleanup. |
| `T = T*` | Rejected: a pointer is not its pointed-to value. Dereference explicitly; see below. | No operation. |
| `T* = T` | Rejected: an inline value does not implicitly become a pointer. Use `&value` to observe addressable inline storage. | Taking its address leaves the value unchanged. |
| `T* = T*` | Copy the pointer address; no cleanup obligation is created or transferred. | Unchanged observer. |

A local marked `[result]` has its own return rule. For a non-relocatable
type, the local is the caller's result object throughout its lifetime.
For a relocatable type, `return name;` hands the value to the caller and
ends the local before the function runs its remaining cleanup. The local
may be fixed in either case. See
[result locals](docs/huc0/huc0-specification.md#78-a-local-that-is-the-functions-result-result).

### Explicit access and copying

`&value` returns a raw pointer and does not extend the value's lifetime.
To bind a pointee into an inline `T`, use `*pointer`. This copies a Basic
value or requires relocation of an Advanced value. That transfer requires a
`mut T*` and leaves the old slot inactive without clearing its bytes.
The programmer must prevent cleanup of that old slot; the compiler does not
cancel automatic cleanup through pointer aliases. For example, a container
can remove the extracted slot from its initialized range.

Use `copy *pointer` to copy an Advanced value that supports copying while
leaving it active. The pointee must be live and accessible in either case.

### Permissions and cleanup

- Relocating a named Advanced value requires a writable source slot
  (`mut` before its name). The compiler manages source cleanup for whole
  locals, parameters, and fresh results. Extraction through `*pointer` uses
  programmer-managed source cleanup instead. Direct field and element moves
  (`value.field`, `p->field`, `items[i]`) use the same unchecked extraction
  rules. They do not cancel cleanup of the old slot or its enclosing object.
- `take place` extracts an Advanced value and constructs `T()` in its old
  slot, so normal source cleanup remains valid. It requires writable access
  and a zero-argument constructor. For Basic values, `take` simply copies:
  the source is unchanged, and raw pointers are not nulled.
- Copying a raw pointer does not clear it. Pointee `mut` may be dropped but
  never gained by ordinary pointer conversion.
- Replacing an existing value requires a writable destination. An active
  Advanced destination uses destroy-first assignment: destroy the old
  value, then construct, call, copy, or relocate into its slot, as a
  declaration would. On the right side, only operands marked `old` run
  before the destruction.
- `(old e)` gives the value that `e` has before the rest of its statement
  runs. `old` stands right after an opening parenthesis, and it marks
  everything up to the matching closing one. A part of a right side that
  needs the old value is marked with it: `text = Text(old text.size());`
  and `text = wrap(old text);`. `text = (old make_text(&text));` marks the
  whole right side, so the new value is built first. A marker in the
  right operand of `&&` or `||` or a value arm of `?:` is an error.
  A test inside the marker still short-circuits normally.
- A local in the right side of its own Advanced assignment is a
  compile-time error, outside an `old` operand. Through a pointer, a right
  side that reads the old value is undefined behavior, with no implicit
  alias check or fallback. The
  [default warnings](docs/huc0/diagnostics.md#default-warnings) flag
  visible dependencies. Basic self-assignment is valid.
- Replacing a raw pointer never destroys its old pointee. Initialization has
  no old value to clean up. A constructor initializing a local sees the
  local's address. A fresh relocatable argument is handed over at call
  entry, and a relocatable result at return. Only non-relocatable values
  keep a guaranteed address across those boundaries.
- Raw observers do not keep objects alive. They become dangling when the
  object is destroyed and may be invalidated when inline storage relocates.

See [value semantics](docs/huc0/value-semantics.md) for the full lifetime rules and
[the resource-transfer example](docs/huc0/examples/ownership.huc0) for working through
transfers.

The [assignment-order example](docs/huc0/examples/assignment-order.huc0) checks
destroy-first sequencing, same-function construction addresses,
and factory results.
The [field extraction and take example](docs/huc0/examples/take-and-extraction.huc0)
checks slot reconstruction, source cleanup, Basic copies, and assignment order.

### Manually managed storage

`init_at(pointer, value)` evaluates its pointer, ends any old value in
the slot without cleanup, then constructs the replacement there. Only an
operand marked `old` runs before that.
It returns `void`. `drop_at(pointer)` destroys a live value and its fields
without freeing the slot's storage.

Both infer the type from `mut T*`. Neither changes automatic cleanup state
through aliases. The programmer supplies valid storage and tracks which
slots are live. See
[manual storage lifetimes](docs/huc0/value-semantics.md#92-constructing-and-destroying-values-in-manual-storage).

Fixed arrays use `T[N]` and literals such as `[1, 2, 3]`. They do not decay
to pointers: `&a` addresses the array, and `&a[0]` addresses its first element.
For an array of length `N`, `&a[N]` forms its end pointer. Dereferencing
that pointer is undefined.
An aligned `[noinit]` byte array can reserve inline object storage without
initializing the bytes. Use `ptr_as` to obtain a typed pointer and
`init_at` to start a payload's lifetime. The containing Advanced value
transfers those payloads when relocated; its `drop` must clean them up.
`size_of<T>()` and `align_of<T>()` provide target layout constants.
See [byte-array storage](docs/huc0/value-semantics.md#93-reserving-raw-inline-storage)
and the [standalone array example](docs/huc0/examples/arrays.huc0).
The [inference example](docs/huc1/examples/array-inference.huc1) also covers generated
inits, numeric literals, overloads, and array-parameter deduction.

Conditional expressions produce values. With Advanced operands,
`(condition ? a : b).size()` transfers the selected value and destroys the
temporary after the call. Use `(condition ? &a : &b)->size()` to observe instead.

## Why HUC

> Keep the metal. Lose the maze.

HUC is for programmers who want the C/C++ cost model but do not want several
overlapping languages hiding inside one compiler. Runtime code, specialization,
and compile-time execution share one staging model. Values manage
resources through `drop`, and `T*` observes. Mutation is explicit.
Transferring an Advanced value uses destructive relocation. Expensive
duplication happens only when the source says `copy`.

[HUC1 is designed to produce readable HUC0](docs/README.md#why-huc1-produces-readable-huc0).
Suppose a generator emits three calls and the second one fails. You
should be able to set a breakpoint on that call, inspect its arguments
and trace it back to the generator. You can also isolate the problem
by editing and compiling a copy of the generated program on its own.

The planned reflection API starts with the code's immediate context.
Reserved future syntax such as `@this` may expose the narrowest enclosing
compiler object—a function inside a function, a class inside a class body, or
a module at module scope. The API would let code ask for broader context when
needed. Its specification can be developed before the compiler implements it;
it is not a prerequisite for the first implementation slice.

## Documents

The [documentation map](docs/README.md) describes every document. The design is
in two directories, one for each language. Look up a message in the
[standalone diagnostic reference](docs/huc0/diagnostics.md) or
[diagnostics for staged programs](docs/huc1/diagnostics.md).

- **HUC0, the runtime language** ([start here](docs/huc0/README.md)): the
  [specification](docs/huc0/huc0-specification.md),
  [value semantics](docs/huc0/value-semantics.md),
  [C integration](docs/huc0/c-integration.md), and the
  [HUC0 grammar](docs/huc0/huc0.ebnf).
- **HUC1, staging** ([docs/huc1](docs/huc1)): the
  [specification](docs/huc1/huc1-specification.md),
  [declarations and preparation](docs/huc1/declarations-and-preparation.md),
  [C staging rules](docs/huc1/c-integration-staging.md),
  [generic value examples](docs/huc1/value-semantics-staging.md),
  the [compilation model](docs/huc1/compilation-model.md),
  [use cases and examples](docs/huc1/use-cases-and-examples.md), and the
  [HUC1 grammar](docs/huc1/huc1.ebnf).
- **The compiler**: the [implementation plan](docs/implementation-plan.md),
  which controls scope, the
  [compiler architecture](docs/compiler-architecture.md), and the
  [formatting guide](docs/formatting.md).

Examples:

- [Glowtide, an interactive terminal game](examples/glowtide/README.md)
- [Resource transfer](docs/huc0/examples/ownership.huc0)
- [Value semantics](docs/huc0/examples/value-semantics.huc0)
- [Staging and generics](docs/huc1/examples/phases.huc1)
- [Expression arguments and text insertion](docs/huc1/examples/expression-arguments.huc1)
- [Declarations and receivers](docs/huc1/examples/declarations-and-impl.huc1), with its
  [standalone runtime counterpart](docs/huc0/examples/declarations-and-impl.huc0)

## Building the compiler

The experimental **HUC0 compiler** targets x86-64 Linux with the GNU
runtime. The C++20 driver embeds Clang for C23 blocks and emits LLVM IR,
bitcode, and native objects. The supported entry point is
`fn main() -> i32` in the first module of the root file. A library can
use `lower` without a `main` when its globals require no runtime startup
or shutdown.

### Build from source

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

[The build script](tools/build-llvm.sh) builds the X86 target, Clang,
LLD, TableGen and the LLVM tools used by the tests. It checks the source
revision against Git. The first build takes most of the time. The
generated files and libraries stay under `build/`. For changes to HUC
alone, rerun `cmake --build build/release`.

If `ccache` is available, pass `-DCMAKE_C_COMPILER_LAUNCHER=ccache` and
`-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` when configuring HUC. For a new
LLVM build, add `-DLLVM_CCACHE_BUILD=ON` to the build script invocation.

### Compile a program

[The array example](docs/huc0/examples/arrays.huc0) returns zero on
success. From the project root, run the following commands.

```sh
huc check docs/huc0/examples/arrays.huc0
huc lower docs/huc0/examples/arrays.huc0 --out-dir build/ir --emit-bc --emit-obj
huc build docs/huc0/examples/arrays.huc0 --out-dir build/demo -O2 -g
build/demo/bin/arrays
```

For an interactive example, build [Glowtide](examples/glowtide/README.md).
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
  `-Wno-old-move` suppresses one warning, and `-Werror` promotes enabled
  warnings to errors, which are all reported.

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
optimized level requires a fresh record. Clang module files live in the
compilation session. There is no persistent module cache.

### Compiler libraries

The [public translator](include/huc/huc0/Compiler.h) accepts a
`Huc0CompileRequest` and returns artifacts, diagnostics, dependencies
and effective C settings. The driver owns linking. The separate
[analysis interface](include/huc/analysis/Analysis.h) handles unsaved
file overlays, cancellation and revision-tagged snapshots. After an
error a snapshot holds what was checked before it. Positions use byte
offsets into the snapshot's immutable files. The
[client test](tests/unit/Client.cpp) shows both APIs.

| Library | Responsibility |
|---|---|
| `huc_common` | Sources, typed IDs, numeric literals and diagnostics |
| `huc_clang` | C blocks, module files, declaration history, layouts and C ABI |
| `huc_front` | Parsing, name and type checking, HIR, MIR and cleanup |
| `huc_analysis` | Read-only queries, navigation and dependency information |
| `huc0` and `huc_backend` | Translation, LLVM generation, verification and emission |
| `huc_driver` and `huc_link` | Command line, output selection and native linking |

### Tests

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
library boundaries.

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

## Status

The experimental HUC0 compiler targets x86-64 Linux. It supports modules,
constructors, value transfer, cleanup, inheritance, function values,
arrays, globals and C integration. It checks restricted jumps, labeled
loop exits and exhaustive switches over closed enums. Native unions
provide overlapping storage. `bit_as` and the three layout queries
expose target representations.

Advanced assignment destroys the old destination before a base
conversion unless `old` requests early evaluation. A call to `panic`
requires a visible declaration. At `-O1` the compiler favors compact
code. It disables automatic loop and straight-line vectorization,
unrolling and interleaving. See the
[optimization policy](docs/compiler-architecture.md#137-optimization-boundary).

Six [HUC0 documentation examples](docs/huc0/examples) run directly.
The `ownership` and `value-semantics` examples depend on illustrative
library APIs. Their
[test fixtures](tests/support/Programs.cpp) supply the missing pieces.
The HUC1 translator, its compile-time evaluator, a language server and a
dedicated debugger remain future work. The rest of this README describes
the language design, including those planned features.

## Short positioning statement

> HUC combines C-class unchecked control with destructive value transfer,
> deterministic cleanup, and a uniform numbered staging model. It aims for
> low runtime cost without C++'s overlapping value-category, template,
> `constexpr`, and macro mechanisms.

This is a source-language simplification claim, not a claim that equivalent HUC
programs are inherently faster than optimized C++.

## License

HUC is available under the [MIT License](LICENSE).
