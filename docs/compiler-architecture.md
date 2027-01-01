# HUC Compiler Architecture

The [HUC0 compiler](../src/huc0/) is implemented for x86-64 Linux.
The HUC1 compiler and evaluator are planned. The
[implementation plan](implementation-plan.md) sets the scope and order of work.
The language specifications define the rules.

| To follow | Start with |
|---|---|
| A resource from source to cleanup | [Worked example](#1-following-a-value-through-huc0) |
| A compiler call or builder | [Evaluation](#8-compile-time-evaluator), [selection](#9-specialization-engine) and [insertion](#10-code-generation-and-insertion) |
| A reported lifetime error | [Cleanup state](#121-place-state) and [lifetime evidence](#lifetime-evidence-in-final-mir) |
| A library or editor request | [Public interfaces](#42-public-compiler-interfaces) and [the client test](../tests/unit/Client.cpp) |
| The handoff to LLVM | [Three MIR stages](#112-three-stages) and [lowering](#13-llvm-lowering) |
| A change to the compiler | [Testing](#17-testing-strategy) and [invariants](#20-architectural-invariants) |

Key terms:

- **AST**: abstract syntax tree, which records parsed source syntax.
- **HIR**: high-level intermediate representation, with resolved names,
  types, and value operations.
- **MIR**: mid-level intermediate representation, with explicit execution
  order, control flow, transfers, and cleanup. It has three stages: **built**,
  **checked**, and **final** (section 11.2).
- **Lowering**: translating an operation into a simpler representation.
- **Residualization**: producing the runtime code left after compile-time work.
- **Materialization**: writing a compiler-known value as valid HUC0 runtime
  syntax.
- A **place** is a storage location. Its [cleanup state](#121-place-state)
  controls direct uses and automatic cleanup. [Lifetime evidence](#lifetime-evidence-in-final-mir)
  can prove that a required slot is empty, including at cleanup.
- **Preparation** resolves compile-time control flow and compiler operations in
  source order, inserts generated code and checks the body before execution.
- **Program body** is the prepared code kept for the HUC0 printer.
- **Compiler body** is the private code prepared for a compiler call.
  The evaluator runs it with that call's arguments.
- **Generation site**: the position of a `#` statement or direct module action
  in the code being prepared.
- **Insertion point**: the local site or module-anchor position selected for
  generated code. Printed placement does not grant earlier source visibility.
- **Module insertion anchor** is the item around which a module action
  publishes code. A method uses its explicit or implicit `impl`.
  A queued function is its own anchor at the end of the requesting file.
  A structure is the anchor for its compile-time items.
- **Module**: one source file, with its own namespace, name lookup, and
  private declarations; not a separate compilation unit.
- **Visible module**: a module that a file may name: itself, its direct
  imports, and modules re-exported along `pub import` edges.
- **Compiler state**: the active module's values and lifetime records for
  logical compiler objects; imports merge completed states without changing
  them.
- **Translation unit**: a root source and its once-processed import closure.
- **Origin**: the generation site and the call chain that built a generated
  span.
- **C fact**: what Clang knows about a C entity at one source position, such as
  its type and whether it is complete (section 6.5).
- **Internal error**: a failure caused by a compiler bug, not by the user's
  program (section 4.3).

## 1. Following a value through HUC0

The [file example](huc0/examples/receipt.huc0) has one successful
open, a move into `write_receipt` and two ways to return from that
function. To see who closes the file, inspect the final MIR.

```sh
huc check docs/huc0/examples/receipt.huc0 --dump-mir
```

1. [Name and type checking](../src/front/sema/) resolves `c::FILE`
   and the calls through [Clang](../src/clang/). The pointer is
   Basic. The `File` containing it is Advanced.
2. In `main`, find the `relocate` immediately before the call to
   `write_receipt`. It moves the local into the argument place.
   There is no `drop` of that local after the call.
3. In `write_receipt`, identify the place labeled `File file`.
   Each return path has a `drop` of that parameter. Only one
   path runs. [Cleanup elaboration](../src/front/mir/Flow.cpp)
   puts those drops in the control flow before LLVM sees it.
4. The generated `destroy File` calls `File::drop`, whose body
   calls `c::fclose`. The [MIR checker](#113-the-mir-checker)
   verifies cleanup. The [lifetime check](../src/front/mir/Lifetimes.cpp)
   can still reject a cleanup of a provably empty slot.

Insert `write_receipt(file);` before the final `return` in `main`.
The second move fails the direct state check with
[err-inactive-root](huc0/diagnostics.md#err-inactive-root). Change
the inserted line to `write_receipt(*(&file));`. This move leaves
the same slot empty and its cleanup scheduled. The second move
passes the direct state check. The lifetime check rejects it with
[err-empty-slot](huc0/diagnostics.md#err-empty-slot).

The planned HUC1 compiler adds a step before this process. It
prints a HUC0 file. The same HUC0 frontend checks that file,
including every inserted call and automatic cleanup. This makes
the printed program independently testable.

## 2. Responsibilities at the LLVM boundary

| Concern | HUC responsibility |
|---|---|
| Source rules | Name/type checking, permissions, specialization, and compiler execution |
| Value semantics | Final construction destinations, relocation, cleanup state and explicit cleanup |
| Runtime representation | Concrete layouts, storage, symbols, and target-correct calls |
| LLVM lowering | IR construction, verification, optimization settings, and object emission |
| Foreign integration | C blocks compiled by an embedded Clang; calls lowered with Clang's description of the C ABI; explicit ownership contracts |
| Toolchain | Pinned LLVM version, target configuration, runtime support, and linking |

HUC's semantic passes establish the facts the optimizer can use.
The compiler must convey those facts on every applicable definition
and call, including calls whose target is unknown until runtime.
Their encoding belongs to the backend. The embedded Clang classifies
every foreign signature, including aggregate transport and scalar
extension. HUC applies that classification (section 13.3 and
[C integration](huc0/c-integration.md), section 5.1). C++ interoperation
remains a separate design.

No C or C++ source backend is required. Alternative emitters can later consume
the same MIR, but neither their implementation nor full LLVM target coverage
is a prerequisite for release 0.1.

## 3. Compiler overview

```text
.huc1 root + once-processed imports (one translation unit)
    |
    v
source manager + body scanner + staged index
    |
    v
selected-body parser + shared checker + staging checks
    |
    v
body preparation (program body or compiler body) + MIR interpreter
    |
    v
family specialization + token insertion + printer
    |
    v
one flattened .huc0 file with namespace sections + origin map

-------------------- explicit textual boundary --------------------

.huc0 translation unit (handwritten imports or flattened sections)
    |
    v
source manager -> lexer -> parser -> syntax AST
    |
    v
shared checker, top to bottom: names, types, lifecycle rules, C facts
    |
    v
concrete typed HIR -> built MIR -> relocation-state check -> checked MIR
    |
    v
drop elaboration -> final MIR -> MIR checker
    |
    v
LLVM IR generation + verification + origin/debug information
    |
    v
LLVM optimization + target code generation -> object files -> linker
```

**The boundary is text.** `huc build` must write the HUC0 artifacts
and pass those paths to `huc0_compile`. Keep the exact HUC0 text
used for the build. With the same target, options and recorded C
inputs, a separate invocation of the HUC0 compiler must be able
to check and compile it without the staging process or its state.

**Generated source is a debugging interface.** Preserve readable
names, scopes and statement boundaries. Give distinct occurrences
of a repeated statement distinct source ranges, even when their text
and HUC1 origin are identical. A tool must be able to identify a
concrete specialization by its source name and arguments without
decoding the symbol hash (section 9.3).

When producing source maps, retain the
[origin chains](#51-source-manager) for each range. Support lookup
in both directions. A generated range can have several origins, and
one HUC1 expression can produce several HUC0 ranges. The maps explain
how the text was produced. All information needed to determine HUC
semantics must remain available to the HUC0 compiler.

**Shared parts.** Both halves use one parser and one checker (sections 5.3 and
6). The interpreter runs the same final MIR that the LLVM backend lowers
(section 8.1).

**LLVM does no HUC work.** Neither compiler asks LLVM to implement HUC
families, compile-time evaluation, overload selection, or staging rules. All
such work is complete before LLVM IR is emitted.

**C blocks.** Both compilers embed Clang for C blocks
([C integration](huc0/c-integration.md)). Each one has Clang parse a module's
C unit once, and records the block that each C declaration came from (section
6.5). HUC1 copies the C blocks into HUC0 unchanged and writes a dependency
record beside it. The HUC0 compiler also compiles each C unit into its own
LLVM module and links it into the final module (section 13.5).

HUC code sees a C entity as C code at the same position would. Its name needs
an earlier declaration, and a C structure is complete only when its definition
is earlier (C integration section 2.1). A later C block never changes the
meaning of the HUC code above it.

## 4. Compiler libraries and dependencies

A [command](../src/driver/Command.cpp) starts an analysis or a
compilation. Both use the same [session](../src/analysis/Analysis.cpp).
The [CMake targets](../CMakeLists.txt) and their [boundary checks](../cmake/CheckBoundaries.cmake)
keep the layers separate.

| Library | What it owns |
|---|---|
| [`huc_common`](../src/common/) | Source buffers, typed identifiers, numbers and diagnostics |
| [`huc_clang`](../src/clang/) | C units, declaration history, input records, layout and ABI facts |
| [`huc_front`](../src/front/) | Modules, syntax, semantic analysis, typed HIR, MIR and lifetime checks |
| [`huc_analysis`](../src/analysis/) | Revision snapshots, dependencies and source queries |
| [`huc_backend`](../src/huc0/CodeGen.cpp) | LLVM IR generation, verification, optimization and machine code |
| [`huc0`](../src/huc0/Compiler.cpp) | Compilation requests, artifact publication and instruction maps |
| [`huc_driver` and `huc_link`](../src/driver/) | Command line, toolchain and linking |

The planned `huc_interp` library runs final MIR with compiler values.
The planned `huc1` library indexes declarations, selects families,
prepares bodies, inserts fragments and prints HUC0. Both use the
frontend. Neither needs LLVM code generation.

The implementation language is C++20. Standard containers, RAII, value types,
and explicit ownership are preferred. Arenas and stable ID-indexed tables
remain useful where they simplify AST/IR lifetime and deterministic output. The
compiler uses a pinned LLVM version and explicit target configuration.

**LLVM headers.** Compiler sources and public HUC headers may include
any header from the pinned LLVM build. For example,
[`Integer`](../include/huc/common/Numbers.h) stores an `llvm::APInt`.
The `huc_common` CMake target passes the LLVM include directories and
`LLVMSupport` to its consumers. A [client](../tests/unit/Client.cpp)
that links `huc0` inherits both. Keep Clang headers inside `huc_clang`.
Section 15.2 covers linking and distribution.

The frontend reaches C through `huc_clang`. That interface
exposes HUC identifiers and records. Only `huc_clang` sees
Clang's syntax tree. It supplies types, layouts, link names and
signature classification to the frontend, and also compiles the
C units for the backend.

The shared parser will admit HUC1 forms only for a HUC1 request.
Only `huc1` will perform staging. The HUC0 compiler must continue
to accept the printed file on its own.

Runtime support is linked into user programs only when needed. It is separate
from the compiler executables and from LLVM's implementation libraries; no
generated C runtime header is required by the backend.

### 4.1 C++20 implementation conventions

- **Lifetime.** A [session](../src/analysis/Session.h) owns its
  frontend state and Clang resources. An analysis snapshot can
  outlive the session. It owns its buffers and stores HUC records
  for later queries. Avoid process-global pass state.
- **Identity.** Use [`Id<Tag>` and `Table`](../include/huc/common/Id.h)
  to keep source, symbol, type and block IDs distinct. An ID has
  meaning only in its owning snapshot.
- **Storage.** Choose containers by their ownership and invalidation
  rules. A [MIR unit](../include/huc/front/Mir.h) stores complete
  bodies in a deque so appending another function keeps existing
  bodies in place. Use `std::span` for a borrowed contiguous range.
- **Errors.** The first source error stops analysis. An internal
  compiler failure has a separate reporting path (section 4.3).

Later data structures in this document are design sketches.
Consult the headers for concrete names and types.

### 4.2 Public compiler interfaces

Use the public headers as the API reference. The
[client tests](../tests/unit/Client.cpp) show how to supply source
overlays, use a snapshot and request output.

| Request | Result | Files |
|---|---|---|
| [`huc0_analyze`](../include/huc/analysis/Analysis.h) | `Analysis` with sources, diagnostics, dependencies and queries | None |
| [`huc0_compile`](../include/huc/huc0/Compiler.h) | `Huc0CompileResult` with `analysis`, effective C settings, artifacts and instruction map | LLVM IR, a source map by default, optional bitcode, object and dependency record |
| `huc1_expand` (planned) | Prepared source, origins, diagnostics and dependencies | HUC0, origin map and dependency record |

[`AnalysisRequest`](../include/huc/common/Options.h) supplies input
paths, overlays, a revision identifier, target and C settings,
warnings and cancellation. `Huc0CompileRequest` adds the output
directory and artifact options. Check `succeeded()` before using
a result. Look up an artifact with `find(ArtifactKind::Object)`,
for example. The driver links the executable.

**Snapshot lifetime.** The returned `Analysis` keeps the buffers
behind its source ranges. An [index](../src/analysis/Index.cpp)
for names, references, types and functions is built once on the
first source query. Readers share it across threads. Each revision
has its own data. Dependency information is available as soon as
analysis finishes. Output publication checks HUC and C inputs even
when nobody issues an editor query.

**Planned HUC1 interface.** The sketch below describes the additional
request and result for staging. The HUC0 types above remain the
interface for checking and compiling its output.

```cpp
namespace huc {

struct Huc1ExpandRequest {
    std::filesystem::path root;
    std::vector<std::filesystem::path> import_roots;
    std::filesystem::path output_directory;
    TargetConfig target;
    CSettings c_settings; // HUC1 reads C blocks with Clang too
    OptimizationLevel optimization = OptimizationLevel::O0; // C code sees it
    PhaseLimits limits;
    bool write_source_maps = true;
};

struct Huc1ExpandResult {
    std::optional<Artifact> source;
    std::vector<Artifact> sidecars; // origins and the dependency record
    std::vector<Diagnostic> diagnostics;
    DependencyGraph dependencies;
    bool succeeded = false;
};

[[nodiscard]] Huc1ExpandResult
huc1_expand(const Huc1ExpandRequest& request);

} // namespace huc
```

- **Errors.** Return the first source error and any preceding
  warnings (section 4.3). A warning promoted by `-Werror` fails
  the run but allows analysis to continue.
- **Chaining.** A chained build passes the written `Huc1ExpandResult::source`
  through a normal `Huc0CompileRequest`, together with the dependency record
  that `stage` wrote.
- **Identity.** `ModuleId` identifies a canonical namespace, not an
  independently emitted file.
- **Sidecars.** Sidecars hold origins and tracked dependencies.
- **C inputs.** Staged HUC0 takes its C inputs from the dependency record.
  An explicitly supplied `c_settings` must match that record. Handwritten
  HUC0 with no record uses `c_settings`, or the `CSettings` defaults when
  absent (C integration section 8). The record also holds the complete C
  configuration that was built from these inputs, and lowering compares it
  with its own (section 15.2).
- **One optimization level.** A program has one level, for its C code and its
  HUC code alike. It configures Clang in both compilers, and the final LLVM
  pipeline in `huc0`. Clang 23.1.5 defines `__OPTIMIZE__` above level 0
  and suppresses most optimization of C functions at level 0. Separate
  levels could leave the C code unoptimized in an optimized build.
  Staging records its level. Lowering may replace a
  recorded level 1, 2, or 3 by another of these, because C code sees no
  difference. A change between level 0 and a higher level is an error
  that asks for staging at the new level (C integration section 8).
- **Linking.** Linking is a driver step, not part of `huc0_compile`. The link
  step takes the object files, the libraries and extra objects that the build
  names (C integration section 9), and the target's startup files and linker.

### 4.3 Errors, limits, and diagnostic codes

**Stop at the first error.** An error ends the translation. The compiler then
parses nothing more, checks nothing more and runs no more compile-time code.
This applies to HUC1, HUC0, imported files and C blocks. A warning never stops
the run. With `-Werror` the run goes on and fails at the end.

HUC1 runs user code while it compiles, and that code generates more code.
After an error, the compile-time state is not what the user meant, so a later
error can be false. HUC0 is generated, so one error is enough to find the
fault. Both languages share one parser and one checker, and neither needs
recovery code.

The first error is the first in processing order. HUC0 parses a whole file
before checking it, so a syntax error can come before a type error higher up.

Make that one message very good. Name the cause, point at the place to change,
and show related places in notes.

Stop with plain returns, not C++ exceptions. HUC links against LLVM and Clang,
which are built without exception support. The parser moves to the end of the
file, so every rule returns at once. Later passes return before the next
statement or declaration. Keep only the first error and drop anything reported
on the way out.

Clang is the one exception. It can finish the C unit that it is reading, with
all C blocks of that module. No other C unit is parsed after the error.

Tools can query what was checked before the error. HUC0 loads and parses all
files first, so after a syntax error there is nothing to query. An editor
then keeps its last good snapshot.

**Internal errors.** A failure caused by a compiler bug is an internal error,
never an ordinary diagnostic. One function reports it. The report names the
pass, the item being processed, and the origin chain when there is one; then
compilation stops. Keep a small stack of what the compiler is doing for this
purpose. The same path serves:

- a failed assertion in the compiler's own code;
- a MIR checker failure (section 11.3);
- an LLVM verifier failure (section 13.6);
- a shared HUC frontend check that fails on unchanged staged HUC0 with the
  same inputs and supported feature set (section 6.6);
- a mismatch found by a self-check of section 17.6.

**Failures inside Clang.** Clang can end the whole process on a fatal error.
Install LLVM's fatal-error handler and run Clang's work under LLVM's crash
recovery. A failure inside Clang is then reported at the C block that was being
read or compiled, with Clang's message. It does not take the compiler down
without a location.

**Nesting limits.** Recursive code in the compiler uses the host stack: the
recursive-descent parser, walks over types, and walks over syntax. Each counts
its nesting depth and reports an error at a fixed limit. Deep nesting would
otherwise overflow the host stack. The interpreter keeps HUC call frames in its
own stack, so a HUC call adds no host stack frame, and the limit of 512 active
calls (section 8.4.1) is reached first.

**Diagnostic codes.** [Diagnostics.td](../include/huc/common/Diagnostics.td)
owns the stable codes, named message templates, reporting phase,
warning status, and related notes. The record `err_empty_slot` supplies
the public code [err-empty-slot](huc0/diagnostics.md#err-empty-slot).
Keep that name stable when the wording changes. The
[runtime reference](huc0/diagnostics.md) and
[staging reference](huc1/diagnostics.md) give the triggers and examples.

Run LLVM TableGen at build time. The [generator](../tools/diagnostics.py)
reads its resolved records and writes a C++20 header for `huc_common`.
`huc::diag::lookup(huc::diag::Id::err_empty_slot)` provides the template,
argument names, and possible notes. Enum ordinals are build-local.
Persist the public codes. The generated catalog itself uses only
standard C++ headers.
See the [generation commands](README.md#diagnostic-messages).

**One report.** The checker supplies the code, primary range, named
arguments and evidence. Validate argument names against the template,
then substitute values once. User text in `meta::error` stays
literal even if it contains braces. Attach only relevant notes. Add
context such as a specialization, insertion or evaluation stack from
the origin chain (section 5.1). Context can accompany any applicable
primary message. Suppressing a warning suppresses its notes too.

Lead with the operation the user can change. For a move in `old`,
underline the moved place and point back to the assignment with
[note-cleanup](huc0/diagnostics.md#note-cleanup). Name a definite
violation only when established. Offer a repair when its conditions
are clear. Avoid automatic changes that could reorder calls, bypass
cleanup of a live value, duplicate an index or move a read outside a
guard. Tests match codes, named arguments and source ranges, with
separate rendering tests for exact text (section 17.2).

## 5. Frontend

### 5.1 Source manager

`SourceManager` owns immutable source buffers and assigns each one a `FileId`.
Every token carries a compact `SourceSpan`. Its range includes the start
position but excludes the end position (a half-open range):

```cpp
struct SourceSpan {
    FileId file;
    std::uint32_t begin; // included
    std::uint32_t end;   // excluded
};
```

- **Several spans.** Syntax nodes retain a primary span plus additional spans
  when needed. A loop with a generated header and an original body cannot be
  described as one contiguous range in one buffer.
- **Order.** Parsing uses logical input order, not a numeric comparison of
  offsets from different files.
- **Generated tokens.** Keep immutable slices with their spelling,
  binding, token boundaries and origin. Insertion never renumbers
  earlier source offsets.
- **Lines.** Line and column numbers are computed lazily from per-file newline
  indexes.
- **Logical names.** Each source file also has a logical name, formed from its
  module name (HUC0 specification section 3.5). The source-position
  intrinsics and the `#line` directives of C blocks use it. It never holds a
  host path.

Generated nodes additionally carry an origin chain:

```text
generated HUC0 range
  -> original/generated source spans and generation site
  -> fragment construction, substitution or caller block
  -> compiler call stack
  -> specialization request chain
  -> original source declaration
```

This is required for useful staging diagnostics.

### 5.2 Lexer

The lexer should:

- recognize numbered keywords as dedicated tokens;
- treat `in` as an ordinary identifier;
- preserve comments and trivia when formatter support is enabled;
- diagnose unsupported staging keywords such as `fn3`;
- use `&` for prefix address-taking and binary bitwise AND, separate from
  `&&` logical AND;
- retain the raw spelling of numeric and string literals;
- validate optional numeric `_` separators between digits of the applicable
  base, then ignore them when computing the value; preserve the spelling for
  diagnostics and source-preserving tools;
- never depend on semantic type information.

Whitespace separates tokens but does not determine operator roles. Formatting
preferences are not lexer errors; a future formatter follows the separate
[formatting guide](formatting.md).

Representative token kinds:

```cpp
enum class TokenKind {
    Identifier,
    IntegerLiteral,
    FloatLiteral,
    StringLiteral,

    KwFn,
    KwFn1,
    KwStruct,
    KwUnion,
    KwEnum,
    KwLabel,
    KwGoto,
    KwSwitch,
    KwCase,
    KwIf,
    KwIf1,
    KwFor,
    KwFor1,
    KwWhile,
    KwWhile1,
    KwLet,
    KwLet1,
    KwImport,
    KwImport1,
    KwPub,
    KwMut,

    Star,
    Ampersand, // prefix address-taking or binary bitwise AND
    Arrow,
    Less,
    Greater,
    At,
    // ...
};
```

`Ampersand` produces an address-of node in prefix expression position and
bitwise AND in infix position; it is not a type suffix. Operator roles do not
depend on whitespace. No C++-reference AST node exists. HUC0 has
one pointer-like form: a repeatable `T*` raw-pointer suffix. The type parser
accepts pointer chains directly; canonical-type validation preserves each
level of indirection through aliases.

The lexer's routines for string literals, character literals, and comments are
also the ones the body scanner uses (section 5.5). The two can then never
disagree about where a literal or a comment ends.

### 5.3 Parser

A hand-written recursive-descent parser with Pratt expression parsing is the
best bootstrap choice:

- the grammar is small;
- each place can give its own precise error message;
- numbered constructs map directly to AST variants;
- no generated-parser dependency is needed;
- individual `<` and `>` tokens support family binders, patterns, and
  requests.

**One parser.** There is one parser for both languages, with a language
switch:

```cpp
enum class Language { Huc0, Huc1 };
```

With `Huc0`, a HUC1-only spelling is a syntax error that says the form is not
part of HUC0. `huc0_compile` always passes `Huc0`, so it needs nothing from the
`huc1` library. Two hand-written parsers for one overlapping grammar would
drift apart.

**Syntax only.** The parser builds syntax, not types. It stops at the first
error, with no recovery points and no placeholder nodes. It counts nesting
depth and stops at the limit of section 4.3.

**Variables, parameters, and binders.**

- Variable and parameter parsers read an optional `mut`, then the
  name, colon, and type. A `mut` inside that type is a separate pointee
  permission.
- `let` and `let1` precede variable declarations but not parameters.
- Record `fn` or `fn1` on the declaration. Functions take values.
  Builders capture whole expressions. Recognize `meta::Block`,
  `meta::Name` and `meta::Code` after resolving names.
  A builder has one identifier, no receiver and no explicit result.
- Binders use `name: Type` or `name: auto` without `mut` on the name. A value
  requires a structural key (section 9.1).
- Families put the name before the angle header. A builder with no
  explicit header has an empty one.

**Loops.**

- Both `for` and `for1` read three optional clauses separated by two
  semicolons.
- The initializer is one binding or expression; reuse the local-binding
  parser without its statement semicolon. Ordinary `for` accepts `let`,
  including compiler-executed ordinary loops; `for1` accepts `let1`.
- The condition is one expression and the update clause is an ordered list of
  expressions. Keep that list as a loop AST field, not a comma-expression
  node.
- A header binding has a loop scope with a nested body scope.
- `for1` requires compiler-only clauses and retains a deferred body.
- There is no range-based loop production.

**Labels and multiway selection.**

- Read at most one `label name:` prefix before an ordinary statement.
  Attach it to that statement. Keep the label's source location even
  when the statement is a declaration or an empty block. Parse
  `goto name;` with a required identifier. In a function,
  parse `break` and `continue` with one optional identifier before the
  semicolon. Retain the keyword and the name's source range.
- Parse `switch (expression)` with one or more `case` clauses and at
  most one final `else`. Each arm has a braced body. Keep the values
  and their individual source ranges together with the arm's hints.
  Diagnose a C-style colon before an arm body.
- Parse `union` as a module declaration with either a forward
  semicolon or a nonempty body of named `let mut` members. Keep
  declaration identities and source ranges for members even when
  they share a type and offset. Both grammars use the same form.
- Parse `enum` as a module-level declaration with a representation
  type and a nonempty list of enumerators. Distinguish an omitted
  initializer, a literal, a qualified reference and a reference with
  an integer offset. Preserve this distinction through checking.

**Attributes.**

- Parse an optional attribute list after `struct`, `union`, `fn`
  (including `init`), `let`, `if`, `else`, `case`, `while`
  and `for`, and before a parameter. Union members take no list.
- A C block takes none: scan its body as C tokens to its closing brace and
  keep the text verbatim (C integration section 2).
- Keep the attributes as an AST field of the declaration or statement.
  Attribute names are not keywords and are resolved against the built-in
  list, not the symbol table.
- In HUC0, an argument is an integer literal or an option name. In HUC1
  it can be an expression. A `#` entry can insert a builder result,
  a saved fragment, braced local code or a parenthesized expression.
  End the entry before the top-level `,` or `]`.
- After `fn` or `struct`, skip a balanced list to find the name and check for
  `<`. Such a family keeps its list as an opaque span next to its deferred
  body.
- After a structure's name, parse an optional base clause, `: Base`. For a
  family, keep the clause as an opaque span too. It ends before the `{` that
  opens the body: the first `{` outside parentheses and brackets.
- A generic `let` has only its name and angle header before the required
  block. Reject attributes and `mut` on the outer header; they belong
  to the inner ordinary declaration. Do not evaluate an invalid outer
  attribute list or defer its rejection until the family is requested.

**Lists and control flow.**

- Use a shared list parser that accepts one optional trailing comma, including
  for constructor initializer entries and loop updates. Do not make acceptance
  depend on whether the list spans several lines. Empty items remain errors.
- Ordinary control flow parses braced bodies, with an `else if` alternative
  for chained conditionals; compile-time control flow bodies still use the
  deferred-body scanner.
- Do not retain the old declaration order or `T&` as compatibility spellings.

**Intrinsics, types, and literals.**

- `init_at(pointer, value)` and `drop_at(pointer)` use ordinary call
  syntax with compiler-known, non-overloadable, unqualified names. Resolve
  them as intrinsics, not `std::` library calls.
- `as`, `ptr_as`, `enum_as`, `bit_as`, `size_of`, `align_of` and
  `offset_of` use type operands in both grammars. Parse `bit_as`
  with the ordinary argument list, including `old`. For `offset_of`
  require a dot and a name, then zero or more further dotted names.
  Keep a source range per name. Accept keywords in these positions
  and allow one final comma. The path has no expression nodes.
  The four `is_*` property queries are HUC1-only and print as boolean
  literals.
- `source_file()`, `source_line()`, `staged_file()`, and `staged_line()` parse
  as ordinary calls with no arguments. Resolve them as intrinsics too
  (section 6.2).
- Parse interleaved `*` and `[N]` suffixes left to right. HUC0 counts are
  integer literals; HUC1 counts accept compile-time expressions and print as
  literals.
- Parse a function type as a type primary: `fn`, an optional attribute list,
  a parenthesized list of types, `->`, and the result type. The result type
  takes every suffix that follows; parentheses end the function type early.
  Reject `mut` directly before it.
- After `.` or `->`, parse a member path: a name, optionally followed by
  `::` and more names. A path with more than one name must be followed by a
  call.
- In an initializer list, a first entry that does not start with an
  identifier and `=` is the base entry.
- Array literals are nonempty comma-separated lists in brackets. Attributes
  follow declaration/statement keywords, so an expression beginning with `[`
  is unambiguous.
- Constructor entries use `field = expression`. There is no array constructor
  call syntax.
- Address-taking uses unary `&`.

**Reserved words.** `take` is a reserved unary keyword in both languages, with
`copy`'s precedence. The statement keyword `drop` takes a local,
parameter or direct field path. The lifecycle methods
declarations `fn copy()` and `fn drop()` use their own grammar form, like
`fn init`. `old` is reserved in both languages too. The parser accepts it
only right after the opening parenthesis of a parenthesized expression or of
an argument list, and it then parses one expression up to the closing
parenthesis: `(old e)` and `f(old e)`. So `old` has no precedence of its own.

**The active flag.** `active` is not reserved. The parser accepts the
postfix form `.[name]` after any postfix expression. Semantic analysis then
accepts it only as the whole destination of `x.[active] = true;` or
`x.[active] = false;`, with the same writable paths as `drop`
(HUC0 specification section 7.7). Every other use, and every
other name in the brackets, is an error.

**Angle postfix.** The parser preserves an ambiguous angle postfix when syntax
alone cannot distinguish `name<arguments>` from comparison operators. Semantic
name resolution later decides whether the name denotes a generic family. This
is not delegated to downstream C parsing.

### 5.4 AST

The syntax AST retains user spelling:

```cpp
using DeclId = Id<struct DeclTag>;
using ParamDeclId = Id<struct ParamDeclTag>;
using TypeSyntaxId = Id<struct TypeSyntaxTag>;
using ExprId = Id<struct ExprTag>;
using BlockStmtId = Id<struct BlockStmtTag>;
using DeferredBodyId = Id<struct DeferredBodyTag>;
using AnglePatternId = Id<struct AnglePatternTag>;

enum class PhaseClass { Runtime, Staged, Meta };
enum class FunctionKind { Function, Builder };

// A body is either parsed, or kept as an opaque span.
using BodySyntax = std::variant<BlockStmtId, DeferredBodyId>;

struct FunctionDecl {
    DeclId id;
    PhaseClass phase;
    FunctionKind kind;
    bool has_generic_header; // written angle list, including <>
    std::vector<ParamDeclId> family_binders;
    std::optional<AnglePatternId> specialization_pattern; // none on a primary
    std::vector<ParamDeclId> parameters;
    std::optional<TypeSyntaxId> return_type; // implicit meta::Code for fn1
    BodySyntax body;
    SourceSpan span;
};
```

- `PhaseClass::Runtime` denotes a concrete program declaration.
- `PhaseClass::Staged` denotes a generic family or structural compile-time
  operation that is prepared on request.
- `PhaseClass::Meta` denotes compiler storage, builders and compiler APIs.

Distinguish `fn f<>()` from `fn f()` even though neither declares a
binder. A builder is always a family. Normalize an omitted header
to an empty one. Record its parameter forms after resolving types.
Use the function kind to choose the call rules. Only `fn` declarations
can have program bodies.

Use stable arena-allocated IDs rather than pointers as persistent cross-pass
identities. Raw pointers may be used temporarily within a pass, but definition
records and diagnostics should refer to IDs.

### 5.5 HUC1 indexing and deferred bodies

**Indexing.** The HUC1 frontend indexes imports, declaration/family headers,
specialization patterns, and opaque body spans. A dedicated delimiter scanner
finds an outer matching `}` while recognizing nested braces, strings,
characters, line comments, and block comments. It does not produce HUC tokens
for the body. It finds the end of each string, character literal, and comment
with the lexer's own routines (section 5.2), and reports no error for anything
else inside the body.

**What is parsed.**

- Only a selected `if1` branch, a reached compile-time loop body, or a chosen
  family body is then lexed and parsed.
- Register every `fn1` and all deferred `fn` and `struct` headers
  without preparing their bodies, including zero-binder primaries.
- In user source prepare non-generic free functions where written, even
  if uncalled. Prepare non-generic bodies written in the structure when their
  structure closes. A generic program body uses the end-of-file queue (section
  9). Prepare the supplied library on demand (section 8.4).
- A skipped body may contain invalid HUC; the scanner may report only that it
  cannot find the outer closing delimiter.
- Ordinary HUC0 code selected for output is kept by the translation-unit
  printer. The HUC0 compiler checks it again after it has been written
  to a file.

**Families and their attributes.** Index functions, builders, structures
and variables separately. Share the binder, pattern and deferred-body
representation. Only a module can declare `fn1`. Register the header,
including the block requirement, even for full specializations. Never
put a builder on the program queue. A generic `fn` or `struct` keeps
an opaque attribute span until the selected signature is needed.

Record the trailing `Types: meta::Args` binder and any expanding
parameter, including its pointer levels and permissions. Keep the
spelling and span of each.
There is no object type to lay out for a list. Resolve `Types[i]`
after binding the name, so `T[4]` on an ordinary type remains an
array. Reserve the parameter's entry names at registration, and
check declarations in bodies only when preparation reaches them.

Prepare an attribute list with its declaration or statement: evaluate integer
expressions and run `#` entries left to right in the preparation's state, merge
the results, check names, placement, conflicts, and ranges, and print literal
arguments in HUC0. Omit a list that ends up empty.

**Compile-time items.** Select the syntax at the source site, before executing
the operand. Keep distinct nodes for the following items.

- A standalone `@expression;` must produce `void` or `never`.
- At statement or item start, `#` inserts a builder result, a saved
  fragment, a parenthesized fragment expression or braced code.
  A semicolon ends an ordinary insertion. For `: { … }`, save the
  delimited span and its imports before calling the builder.
- A direct `#meta::local { … }` ends at its closing brace unless
  followed by `:`. The two module actions `#meta::module { … }` and
  `#meta::module_before { … }` end at the brace without a caller block.
- In an expression parse `#`, a builder name, optional angle arguments
  and one argument list as a primary. Resolve only a module prefix.
  In `let text: auto = #row(1).render();` the ordinary method applies
  to the resulting fragment. Reject discarded fragments.
- An attribute entry inserts attributes without a block or semicolon.
- A compiler assignment in a module or type body, such as
  `defaults::checks = false;`, updates the current compiler state
  when that item is prepared. Erase the assignment.

Recognize a name literal at the start of an operand and require a name
parameter. Keep member access and field paths distinct. Scan a deferred
body without opening it. Prepare only reached `else if1` conditions.
Parse a fresh caller block at each reached substitution in the generated
context so a loop can supply its jump targets. Keep labels on the block.

**Imports.** Bind [`meta`](huc1/huc1-specification.md#21-bootstrap-boundary)
in every HUC1 file without source lookup, import edge or state merge.
The versioned `std` library has a compiler-owned provider. Reserve both
names at module scope and as module roots. Register intrinsic signatures.
Complete `std::Slice<c8>`, `std::StringView` and `std::String` in order.
Prepare library bodies on demand. Preserve the bundled sources for tools.
Importing `std` makes no C edge. Retain its C inputs in a private unit
for independent lowering when required.

`import` exposes public declarations under their staging rules.
`import1` grants access to those names only in compiler code. An
ordinary `pub import` also re-exports the module. Apply the loading
table to source modules.

| State | Action when imported |
|---|---|
| Unseen | Create its record and begin processing |
| Loading | Diagnose an import cycle, including the import chain |
| Loaded | Reference the existing record and bind an alias unless `as _` was used |

- HUC0 resolves only `.huc0` imports. HUC1 resolves only `.huc1` imports.
  For user modules check all roots for a matching provider. For HUC1 report
  [err-huc0-import](huc1/diagnostics.md#err-huc0-import) with both paths
  if only the HUC0 file exists.
- Resolve and process a source at its first import, depth-first, then restore
  the importer's lexical context.
- A later import from another file references the existing record and replays
  no source or compiler effects.
- Within one file, accept imports only in the leading block after the first
  `module` declaration, and diagnose a second import of the same resolved
  module by any form or alias.
- Record each file's direct imports and re-export edges. They determine its
  visible source modules (section 6).
- Flattened output resolves away imports and uses canonical references and
  `module name;` namespace sections.
- Keep imported buffers and import chains rather than copying bytes or losing
  their original locations.

## 6. Semantic analysis

One checker serves both compilers. It reads items from top to bottom
under the [declaration rules](huc0/huc0-specification.md#22-declaration-order).
Ordinary names must be declared before use. Record unresolved jumps
until the function's block-wide label tables are complete (section 6.1). For
each item it does this runtime semantic analysis, in order:

1. add the item's declarations, or load its module imports;
2. resolve names, checking module visibility, `pub`, and namespace ownership;
3. resolve concrete types and layouts;
4. enforce permissions, constructors, and special-operation rules;
5. build concrete typed HIR;
6. make execution order, relocation, and cleanup explicit in MIR.

**One entry point.** The checker holds an explicit environment and has one
main operation: check the next item of a scope. It is not written as passes
over a whole file.

```cpp
class Checker {
public:
    // Checks the next item of a module, type body, or block, in order.
    void check_next(ScopeId scope, ItemSyntaxId item);

    // Reports missing definitions after this file has been checked.
    void finish_file(FileId file);
};
```

Three callers feed it:

- the HUC0 file driver, which feeds a file's items in order, after the C
  integration layer has parsed the module's C unit (section 6.5);
- HUC1 preparation, which feeds the selected items of a body and runs
  compile-time items between them (section 8.3);
- HUC1 insertion, which parses generated tokens at their receiving
  site and feeds the resulting items in order (section 10).

HUC1 must check a statement, perhaps run it, and only then read on. A checker
written as whole-file passes could not do that, and HUC1 would need a second
checker that drifts from the first.

**Structure completion.** Read each type body twice, using the same
syntax IDs. First register fields and headers in source order. Compute
the layout and value properties at the closing brace. Then check the
field defaults in field order and the bodies defined in the structure in source
order, with the parameters bound to their original symbols. All fields and
methods are visible. Limit lookup of named constructor targets and fieldwise
parameters to the fields preceding the constructor. Its entry expressions see
all members.

Several inits can share one default, so check it once. The defaults of a
structure have a `self` symbol of their own. Each `init` that runs them
binds this symbol to its receiver.

Check object uses, transfers, alignment and the complete path of
`offset_of` at the use. There is no pending layout or constructor lookup
at file end. Preserve incomplete uses in the analysis snapshot so a
later definition does not change an earlier layout query by a tool.
Keep forwards for missing-definition checks. Ordinary methods and
static functions permit one forward across the type and its `impl`
blocks. Keep the original declaration and definition spans on one symbol.

**After an error.** A structure, union or enum with an error in its own
definition gets no layout. A field default and a body defined in the structure
are checked after the layout, so an error there leaves it available. Members,
references and complete layouts found before the error stay available to tools
(section 4.3).

**Name resolution.** Name resolution uses one global declaration registry but a
separate lookup environment per source file.

- Resolve `meta::` directly in HUC1. Reserve `std` for the supplied
  module. Apply the [module and alias rules](huc1/huc1-specification.md#51-source-keywords-and-imports).
  Both remain ordinary identifiers for local lookup.
- A written module path requires visibility and ordinary cross-file
  access requires `pub`. A substituted declaration retains its binding.
  Check the supplied C context of each origin.
- A HUC1 file can reopen only its own namespace. In standalone HUC0
  this restriction applies to imported files. The root may open any
  namespace.
- Privacy stays per file, so flattened output needs no bypass: all its
  sections share one file.
- HUC1 foreign specializations use the single-declaration `specialize` prefix.

**Globals.** Use the [constant test](huc0/huc0-specification.md#223-constant-initializers)
after name resolution and typing. Reserve each global's identity
once its type is known. Reserve the target symbol before building
the initializer, including in a selected generic global. A type
that depends on reading that same value cannot be inferred.

Check uses of the global's name separately from constant evaluation.
In `&ring[i].next`, an array stored directly supplies storage while `i`
supplies a value. Follow fields and array elements back to
their storage. Check each index and each pointer needed for an
indirection as a value, even on a skipped path. A reached runtime
index requires startup. A direct read of `ring` is an error.

For a load through `*`, `->`, pointer indexing or `volatile_load`,
follow the pointer back to an explicit `&` in the expression. Check
the addressed place as a value. Follow pointer casts, `old`, the
pointer operand of an offset and both value arms of a choice.
Check the condition and offsets separately. Stop at stored aliases
and call results. Forming `&*p` alone requires only the value of `p`.

Type-check both sides of ordinary choices. For each reached `?:`,
`&&` or `||`, evaluate the condition or left operand if it has
constant form. Diagnose undefined behavior there even if another
part of the initializer needs startup. Continue only along a path
selected at translation.

Resolve external C linkage by link name across all units. Keep distinct
declarations for navigation. A strong declaration or a definition makes
the symbol present. Otherwise leave presence tests to run time. Keep
the same linkage when joining C and HUC references. A C alias can give
two different link names the same address.

Classify the whole initializer, including arrays, `old`, defaults
and Basic fieldwise inits. A stored global read or ordinary
constructor requires startup. For an undefined operation, keep
the source range and operands until classification is complete.
Reject it during required constant evaluation. In a runtime
initializer leave it to the [warnings](#1211-evidence-for-default-warnings).
Use the evaluator's target representation for constant `bit_as`
(section 6.2).

For an address, carry the symbol, exact byte offset, type, permissions,
origin and bounds. Validate each projection before combining offsets.
An integer cast can preserve a relocation without revealing its
bits. Ask whether the target can encode the final symbol and offset
in that slot. Keep comparisons that depend on final placement for
startup, such as equality between one object's end and another's
start. Preserve the distinction between a pointer difference and
wrapping subtraction of two `usize` values. Never use host addresses
to decide a target comparison.

For a cast to an aggregate pointer, find the requested type at the
target offset in the object's layout. Include bases, union members
and typed views of storage. A field offset subtracted in
`usize` must lead back to the element containing that field.
Only then restore the array's range. The flexible tail of an
element still ends within that element, even for a runtime index.
An integer offset beyond all known views of an unnamed pointee
leaves the new storage unknown. Check the cast itself during
required constant evaluation. Runtime code needs no added check.

The x86-64 compiler pools identical literal bytes across a translation
unit. Use the same storage for data initializers and runtime expressions.
Keep its address significant, including when it escapes through a call
(section 13.10). Leave equality between addresses from different literal
byte sequences to startup regardless of pooling. Any suffix sharing
must preserve each literal's original bounds and all observed addresses.

Preserve the [storage duration of imported C objects](huc0/c-integration.md#42-foreign-places)
on declaration and symbol records. Exclude any address rooted in
C thread storage from the constant path. Compute it for the thread
executing the expression. An ordinary global that saves the address
must keep that value across calls and threads, including after
inlining. This applies to fields, elements and helper calls too.

Emit constants as data at every optimization level. Collect runtime
initializers in declaration order and destructions in reverse order.
An entry wrapper calls startup, the written `main` and shutdown.
Omit empty steps. Without `main` reject any global needing either.

**HUC1 additions.** HUC1 performs staging checks and selected-body preparation
with declaration-before-use lookup.

- Save each deferred definition's lexical environment. At a request, add
  arguments and dependent members, not unrelated caller names.
- Keep selection, preparation and completion distinct (section 6.2).
  Queue generic function and method bodies under section 9.
- Resolve non-generic overloads once, record target IDs, and print distinct
  concrete names. In HUC0, overload resolution selects
  each init again among those in the printed structure.
- When a structure of HUC1 source completes, add the declarations of
  HUC1 specification section 5.15: up to two fieldwise inits and a
  fieldwise copy. Add them as ordinary declarations of that structure,
  before checking early answers against the final properties. Preserve
  their origin for tools and the printer. The HUC0 checker adds none.
- Resolve every `auto` in the type of a `let` to an explicit type, and lower
  the four `is_*` queries to boolean literals.
- Expand the parameter list before counting `mut?` positions, including
  the receiver. A call chooses each permission from its argument. A
  function value needs an expected type to choose permissions only
  when at least one position remains. Resolve `mut<name>`, `mut<args[i]>`
  and `meta::is_writable` through the same parameter identity. Evaluate
  a compiler boolean when its type is prepared. Print each requested
  version under its own name with concrete permissions and types.
  Resolve `type_of` before printing (HUC1 specification sections
  5.13 and 5.14).
- Forwards and split definitions make printed names available without
  replaying lookup.

HUC0 uses its
[declaration rules](huc0/huc0-specification.md#22-declaration-order); HUC1 adds
[preparation rules](huc1/declarations-and-preparation.md).

**The second check.** The HUC0 compiler independently reparses and checks the
emitted text exactly as it checks handwritten HUC0. No generic HIR or
specialization record crosses the HUC0 source boundary. Section 6.6 says how an
error found there is reported.

**Deferred bodies.** A selected deferred body is parsed according to its
enclosing module, type, function, or block. Module/type bodies may mix
generated program declarations or members with compiler-only statements. Those
statements must use values available at compile time; they execute during
preparation and disappear from the output. Skipped bodies are only
delimiter-scanned, not parsed.

### 6.1 Symbol table

Every symbol records:

```cpp
struct Symbol {
    SymbolId id;
    InternedString name;
    SymbolKind kind;
    PhaseClass phase;
    ModuleId module;
    FileId owner_file;
    bool is_pub;
    SourceSpan definition;
};
```

`owner_file` is the source file whose processing declared the symbol. It
decides privacy and which files may specialize a family or type. A symbol
inserted by `#` belongs to the file of that `#`.

Scopes form an explicit tree. HUC1 origin records may point back to stable
symbol IDs. HUC0 resolves ordinary text names to the same explicitly printed
targets, never reconstructing a HUC1 overload set.

**Labels.** Give each ordinary block a separate label table. First
collect the labels throughout the prepared function, retaining their
block and statement identities. Check duplicate prefixes, same-block
duplicates and shadowing of enclosing labels before resolving jumps.
Lookup can walk only toward enclosing blocks in the same function.
For a named `break` or `continue`, first resolve the label. Require
its statement identity to be on the stack of enclosing loops. An
unnamed exit uses the innermost loop on that stack. A switch adds
no loop target. Keep normal source-order lookup for variables and
types. See the
[diagnostic locations](huc0/diagnostics.md#labels-jumps-and-switches).

### 6.2 Canonical types

**Completion.**

- HUC0 requires complete fields, array elements and bases. A
  pointer, alias, function declaration or function type can name an
  incomplete type. A function signature may mention an abstract type
  by value. At a call or a definition with a body, check that the type is
  complete and not abstract. Check fieldwise operations at completion.
  For self-containment by value keep
  [err-recursive-layout](huc0/diagnostics.md#err-recursive-layout).
- In HUC1, selecting a structure fixes its primary, partial or full
  specialization. Forming a pointer or passing a type argument can stop
  there. Start preparation at the first need for a definition, including
  a query or member lookup. Register each generic `impl` after its
  target definition and before the first preparation using that exact
  definition. Keep the triggering location for [err-late-impl](huc1/diagnostics.md#err-late-impl).
- Prepare fields, compile-time items and method headers once. During
  preparation answer native copyability and relocatability as true
  unless `nocopy` or `norelocate` respectively says otherwise. Match
  those flags on every ordinary structure forward and the definition.
  Union and generic family forwards take neither. All other type and
  layout queries need completion at the query.
- A property query can prepare a specialization with unfinished parts.
  Compute its answer from the parts, using early answers for unfinished
  types. Never restart in-progress preparation. Complete dependents after
  their by-value parts, before non-generic bodies written in the structure.
  Record answers only for the types actually queried. Check them at completion
  and keep the query site and dependency path for [err-early-answer](huc1/diagnostics.md#err-early-answer). A queried
  type must complete. C types keep their historical views.
- Reject captures of enclosing block `let1` values by methods.

**Receivers.**

- Encode receiver kind separately from ordinary parameter types.
- Track borrowed `self` and its direct fields inside the method. Require
  a whole receiver on return and leave cleanup to the caller. Owned
  `self` is the first by-value parameter (section 13.3).
- Mutability controls onward relocation, `drop`, and an assignment to
  `self.[active]`.
- Pointer-owned calls use ordinary unchecked extraction.
- Reject receiver-only overloads and method/static name mixtures.
- Resolve static calls through a type, and emit self syntax in HUC0 as well.

**Interning.** Types are interned: equivalent types share one canonical
compiler record.

```cpp
enum class TypeKind {
    Error,
    Void,
    Never,
    Bool,
    Integer,
    Float,
    Enum,
    Struct,
    Union,
    RawPointer,
    FixedArray,
    Function,
    MetaType,
    Symbolic,
};
```

**Native unions.** Use one nominal identity across matching
forwards and the definition. Reject cycles through fields stored by value, kind
mismatches and conflicting visibility. Store the member declarations at offset
zero. Take the maximum alignment, account for explicit alignment and check
rounding for overflow. Propagate packing restrictions through nested members
and arrays. A union is Basic and has an empty default. It has no implicit
methods. Keep the member types for ABI classification and diagnostics.

**Closed enums.** Keep the enum's own declaration identity, target
integer representation, ordered members and a map from each valid
value to its original member. Enter the enum name before reading its
members. Resolve qualified references against earlier members only.
Use exact integers to compute offsets and successors. Check range
before uniqueness. An alias points to the original value without
changing the next successor (HUC0 specification section 4.1.1).
Keep the enum type through overload resolution, comparison, specialization keys
and C signature checks. The representation determines layout and
native scalar transport. Imported C enumeration constants keep their
existing integer mapping.

**Case sets.** Evaluate a case value like any other number, as described
under "Numeric literals" below. For example, `-1u8` gives 255, `-128i8`
gives −128 and `-129i8` fails. Check that
the value fits the selector, then normalize it to the selector type
and remember the first source range for each value. Reject a second occurrence,
including aliases. Check complete coverage without enumerating a
large integer domain. Count distinct in-range values using enough bits
to represent the domain size, including `2^64`. For a missing case,
find a gap in sorted values or an omitted original enumerator. Only
a final `else` permits incomplete coverage.

**Enum casts.** `as<R>(e)` extracts the exact representation `R`.
`enum_as<E>(raw)` checks the operand's exact type and literal membership
after substitution. Evaluate a computed operand once. Reject an
invalid value reached during required constant evaluation or compiler
execution. Emit no implicit runtime membership test (HUC0
specification sections 2.2.3 and 5.5).

**Raw pointers.** A raw pointer has a canonical node containing its pointee
type and access permissions. HUC has no `const` type qualifier: fixedness and
`mut` are represented on the correct value, pointer-slot, and pointee layers,
never inferred from backend type spellings or LLVM pointer types.
Canonicalization preserves raw-pointer nodes at every indirection level.

**Unary `&`.** Unary `&` accepts an addressable place, preserves its mutation
permissions, and lowers to an address calculation. Evaluate the place once; do
not materialize a temporary, transfer its value, extend its lifetime, or update
cleanup state. Reject non-place operands, including function symbols.

**`ptr_as`.** `ptr_as<Target>` accepts exactly one value operand and permits
raw-pointer to raw-pointer, raw-pointer to `usize`, and `usize` to raw-pointer
conversions. Reject other pairs.

- Integer conversions preserve the target's unchanged-address round trip.
- Evaluate the operand once and never invoke pointee relocation or cleanup.
- The integer carries no permission or liveness metadata; the caller must
  preserve access rights and lifetime preconditions.
- Escape and alias analysis must account for exposed and reconstructed
  addresses.

**Address-taking and activation.** Address-taking is still subject to the
named-root activation check, including inside `ptr_as<usize>(&place)`. Do not
let a cast bypass that check. A pointer retained before a direct transfer may
address storage for manual reconstruction, but using it does not reactivate the
original name or register cleanup.

**Pointer copies.** Raw-pointer initialization, assignment, arguments, and
returns copy the address without modifying the source or touching the pointee's
lifetime. Check type compatibility and permit dropping pointee `mut`, but never
gaining it. HUC1's `auto` retains the inferred raw-pointer type; the printer
spells that concrete type in HUC0.

**Member access.** Member access preserves each layer's permissions. A fixed
object prevents replacement of a pointer field and mutation of a field.
It does not remove a field type's `mut` permission to mutate the separate
object that the field points to.

**`take`.** `take` requires a place.

- For a Basic type, type-check an ordinary read only: no writable access,
  address, or default `init` is needed. Bit-fields and under-aligned
  Basic fields retain their existing load rules.
- For an Advanced type, require writable addressable storage and a valid
  `T()`; apply existing named-root state checks. The actual indirect slot
  lifetime remains unchecked.

**The record of a concrete type.** Each concrete type records:

- size and alignment, including the effect of `align`, `pack`, and `bits`;
- its explicit alignment from `align`, including through fields, so
  `pack` can reject a cap below it;
- type category (Basic or Advanced);
- whether it requires drop;
- field layout;
- availability during compilation and in the program;
- a canonical identity for type comparison and specialization arguments.

This record is the only layout the backend uses (section 13.1).

**`init_at` and `drop_at`.** `init_at` requires exactly two
operands and `drop_at` one.

- Infer a complete runtime object type `T` from `mut T*`; reject
  read-only/non-pointer operands, invalid pointee types, and first-class or
  overload declarations for these intrinsics. Pointer-slot pointees are
  allowed. Neither operation has a HUC0 angle-delimited type operand.
- Type-check the second operand of `init_at` as an initializer for `T`,
  not as an ordinary call parameter. Apply normal built-in conversions,
  Basic/Advanced classification, source permissions, and relocation-state
  checks.
- Both intrinsics return `void`. `init_at` uses the lifetime boundary
  of HUC0 specification section 6.7.1. Only Advanced `drop_at`
  requires a live pointee. Evaluate the pointer once in either case.

**Arrays.** Intern `T[N]` by canonical element type and count.

- Require complete runtime elements, positive counts, and representable target
  layouts.
- Size is `N * size_of<T>()`; alignment and Basic/Advanced category follow `T`.
- Array literals use an expected array type or infer their default type from
  the elements. Validate counts and per-element initialization.
- There is no implicit conversion between existing array values of different
  element types.

**Target aliases.** Resolve the names `usize` and `isize`, also as literal
suffixes, to the fixed-width types of the target. They are never types of
their own, so identity, layout, overload choice and symbols see only the
fixed-width type. For [note-target-alias](huc0/diagnostics.md#note-target-alias)
compare the types of the two parameter lists as they are written.

**Numeric literals.**

- Keep unsuffixed numeric literals untyped until context or their default
  fixes the type. Typed operands decide before destination context.
- Recognize `f32` and `f64` only after a complete floating token
  (HUC0 specification section 3.2). Round the exact literal directly to
  its selected type, to nearest with ties to even, before any widening.
  Keep subnormal results and rounded zeros. Reject a literal that would
  round to infinity (HUC0 specification section 5.2.1).
- Compute each maximal expression of unsuffixed integers as one number of
  unlimited width, then check only that number. Use one evaluator for a known
  type, the default type, comparisons and candidate ranking. The type matters
  only below `~`.
- Report a shift count outside 0 through 127 when the expression is first
  seen, and also a zero divisor without `~`. No candidate can change either
  one. The limit on the count and the limit on nesting bound every number.
- Record whether each integer expression is literal-only and whether
  its value depends on a contextual `~`. A shift count is independent of
  the parameter. Keep the values used to infer a shared default type.
  Ranking an overload must leave them free for the selected parameter.
- Attach the value to the whole expression only. Its parts have types for
  editor queries but no values. Fold `old` inside an exact number after
  checking its position. Keep storage for a place such as `&(old 1)`.
- After a typed left operand, check a literal-only shift count against
  the width of that operand. Check the bound value of a literal-only
  divisor for zero. Recomputing `~` in an inferred unsigned type can
  change that value.
- In a comparison, type the operand beside a literal-only number first,
  also if only a default fixes that type. A `~` in the number needs it.
- A comparison with a number outside the type of the other operand has
  a known result if both operands return. Preserve their effects in
  order. The number needs no MIR storage. If no type holds it,
  `type_at` gives no type on its span. Mark the comparison as constant,
  so [warn-constant-comparison](huc0/diagnostics.md#warn-constant-comparison)
  repeats no range check.
- Take a minus together with a signed literal directly behind it.
- Find lossless common numeric types, handle mixed-sign integer comparisons
  without lossy conversion, and type shift amounts independently.
- Before the candidates of an init are ranked, look at every argument once.
  This finds each error that no parameter can change. Then a literal
  candidate must pass its fit and count checks.
- No inference crosses statement boundaries.

**`[noinit]`.** Accept `[noinit]` on a `let` with no initializer: a local
of any type, mutable or fixed, and a mutable field or global of any type.
Reject it on a fixed field or global, beside a declaration initializer, and
on a parameter. Suppress the default writes and the `init` call, not an
initializer entry (HUC0 specification section 4.9.8).

**`[result]`.** Accept `[result]` on a local `let`, also in the header of a
`for` loop, in a function or a method whose result type is neither `void`
nor `never` (HUC0 specification section 7.8). Reject it on a field, on a
global, and on a parameter, beside `[align(N)]`, and on a local whose type
is not exactly the result type. Check the scope rule on the block tree
alone:

- no result local is declared in the scope of another one;
- each `return` in the scope of a result local has that local as its
  operand, with or without parentheses. An inner local that hides the name
  does not count, and neither does `(old name)`.

Apply every check to a Basic type too. `return name;` is a use of the
local, so the place-state analysis rejects it where the local is Inactive
or MaybeActive.

**Declared inits and the fieldwise init.** Generate no `init`. A structure
with none is a valid type that cannot be built: report a constructor call,
and every place that needs its default `init`
(HUC0 specification section 4.6). For an `init` marked `[fieldwise]`:

- Match each parameter after the receiver to a field that the structure
  declares itself, above the init, and require field order. Match against
  that prefix when checking the constructor at the closing brace.
- Check it by its own rules, and build no long form to lower. A parameter
  has no `mut`, and `mut` before one is an error. A parameter may have
  a non-relocatable type. Each parameter must convert to the type of its
  field.
- Give a fieldwise init no parameter places. Bind each argument directly
  to its field in order. A constructor builds there. A factory returns
  its value under the ordinary call rules. An existing place is
  relocated or copied once. Apply any scalar
  conversion before storing. An argument for an under-aligned field is
  built at an aligned address first, and then copied in
  (HUC0 specification section 4.9.5).
- Lower what is left as a function that takes only the receiver: the
  default initialization of the base part, the table pointer, and the
  fields without a parameter, which get their initializer or their
  default. A `[noinit]` field without a parameter is left alone
  (HUC0 specification section 4.10.9). `inline`, `noinline`, and `cold`
  apply to this function.
- Reject entries, a body, a definition in an `impl`, and an argument of
  the attribute. Reject the attribute on anything but an `init` or a `copy`
  in a structure body.
- Keep the mark on the function's record. The constant-initializer test
  reads it, and the HUC1 printer writes a marked declaration whole in the
  structure.

**Byte arrays.** Byte arrays are Basic storage regions, not opaque Advanced
wrappers. Typed pointers may traverse their whole region without payloads
already being live. The programmer manages payload construction and
destruction; no runtime payload map is needed. Enclosing Advanced relocation
transfers live payloads at matching offsets; byte copying alone does not.

**Structure layout.** Compute a structure's layout from declaration order,
natural alignments, and its `align` and `pack` attributes (HUC0 specification
section 4.9.5).

- Lay out a base part as a first field. A structure marked `[virtual]` starts
  with one table pointer, and its derived structures share it (section
  13.8). Reject `pack` on a structure that is a base or has one.
- For a structure with a `bits` field, build an equivalent C record in Clang,
  with each bit-field typed as its C integer type. Use corresponding target C
  types for other built-ins and layout-only record/array descriptions for
  concrete HUC structures and fixed arrays. Do not translate their lifecycle
  methods.
- Preserve natural alignment and explicit alignment separately, including
  through nested types; size and alignment alone are not a sufficient layout
  description. An aligned byte-array replacement can wrongly introduce
  packing-resistant alignment on the Microsoft ABI.
- Apply maximum field alignment for `pack`, and explicit alignment only where
  HUC has it.
- Read Clang's record layout for offsets, bit positions, size, and alignment.
  Validate that each layout description also preserves embedding behavior
  under packing. Diagnose an unsupported representation rather than
  approximate it.
- Test against independently declared C records on each supported ABI,
  including packed records nested in other records.
- Mark fields that `pack` leaves under-aligned, and reject `&`, method calls,
  Advanced types, and `init` on them. Reject `&` on bit-fields.

**Bit reinterpretation.** Resolve aliases, type the operand without
using the destination as a hint and check both types against HUC0
specification section 5.5.1. Apply the element restriction recursively.
Check equal target sizes before lowering. Keep the source and target
types separately so a numeric conversion cannot replace `bit_as`.

For constant initializers and compiler execution, map each scalar's
bits to bytes in target order. Visit fixed arrays in increasing index
order at each dimension. Read the destination from that same byte
sequence using its own shape. Preserve floating bits exactly, without
passing through host arithmetic. During evaluation a missing value
bit gives [err-eval-unwritten](huc1/diagnostics.md#err-eval-unwritten).
When printing a floating value that a literal cannot preserve, use
the typed integer form in HUC1 specification section 5.8.3.

**Queries.**

- Compute `size_of<T>()`, `align_of<T>()` and `offset_of<T>(.field)`
  as target `usize` constants. For `offset_of` start with the supplied
  record and add the byte offset of each resolved field, including
  any base adjustment. Use the stored layout for packed and virtual
  structures and Clang's layout for C records. Under-alignment alone
  is valid. Reject a bit-field, method or traversal through a pointer
  or array at the offending component. Construct no object or address.
- Fold the four HUC1 property queries to booleans. A `meta::Code`
  fragment is Basic, relocatable and copyable without a default
  initializer. Reject property queries on names and blocks. None of
  the special forms has a runtime layout or implicit declarations.
  HUC0 rejects the four property query spellings.
- None evaluates a value operand.
- HUC1 evaluation and HUC0 lowering must use the same target layout and
  classification rules; retain the target layout inputs in the translation
  context.
- Only `is_copyable` and `is_relocatable` accept native types still
  being prepared, as in section 6.2.
- Preserve `size_of`, `align_of` and `offset_of` in ordinary
  expressions with the concrete type and any field path. The HUC0 compiler
  resolves them against the printed types. HUC1 evaluates queries needed for
  staging. Print array counts and integer attribute arguments as literals. A
  materialized compiler value follows the [usual printing rules](huc1/huc1-specification.md#5126-printing). Runtime
  counts are not valid type operands.

**Source positions.** HUC0 specification section 3.5 and HUC1 specification
section 5.10 give the rules.

- **HUC0.** The checker folds all four calls where it checks them. The
  line is that of the name token in the HUC input, and the file is the
  logical name of section 5.1. Fold before optimization: neither inlining nor
  debug settings may change the value. No runtime function, stack lookup, or
  Clang location is involved. After folding, the call is an ordinary
  constant, so HIR, MIR, and the backend need nothing new. The file name is
  emitted like any string literal, so equal names can share storage.
- **HUC1 source positions.** The checker folds `source_file()` and
  `source_line()` from the origin of the name token. For a token in a
  generated buffer, follow the origin to the generation site, and repeat
  until a source file is reached (section 10). Do this in every file of the
  HUC1 translation unit, including the bodies moved into `impl` blocks.
- **HUC1 staged positions.** The checker only types `staged_file()` and
  `staged_line()` and marks them runtime-only. It accepts them as constant
  initializers of runtime globals. The interpreter reports an error when it
  reaches one (section 8.4.1).
- **The printer.** It writes literals for the source pair and the unchanged
  calls for the staged pair. Lowering then uses the positions of those calls
  in the printed HUC0 text, never the HUC1 origin map or LLVM instruction
  locations.

### 6.3 HUC1 staging checks

Track whether an expression needs program storage or is available to
the compiler. Store captures as typed token sequences in a builder's
call frame. A capture has no place, value slot or cleanup. A parameter's
form is fixed by the selected declaration.

Examples of rejected edges:

- a runtime value used as an `if1` condition;
- a builder form stored in a field, array, pointer, container or
  specialization key, including through an alias;
- a captured operand read as a value, or `meta::expr` applied to
  anything except a capture belonging to the current builder;
- a reached operation that cannot run in the compiler (HUC1 specification
  section 4), such as a foreign call or runtime-storage access. This is
  checked on the executed path, not from the callee's signature;
- a compiler-only operation or binding left in a program body;
- an `@` in a function body that reads the body's parameters or `let` locals;
- a standalone `@` statement whose type is `meta::Code` (use `#`);
- reserved future `@this` contextual reflection in bootstrap HUC1.

Type the entire captured operand without running it. Preserve resolved
declarations, permissions, type facts and source positions. A program
body needs a HUC0 expression. A compiler body can reference its own
locals, including compiler storage where permitted. Check the original
declarations again at insertion (section 8.4.2).

For [err-phase-condition](huc1/diagnostics.md#err-phase-condition)
identify the operand and its declaration.

```text
error [err-phase-condition] 'if1' requires a compiler-known boolean
  --> file.huc1:18:10
   |
18 |     if1 (runtime_flag) {
   |          ^^^^^^^^^^^^ this reads a runtime parameter
note [note-declaration] 'runtime_flag' was declared here
```

### 6.4 Overload resolution

The resolver implements only the ranking specified by the language:

1. exact match;
2. lossless built-in numeric promotion;
3. pointer conversions: fewer steps up to a base first, then keeping `mut`.

The selected candidate is at least as good as each other one for every
argument, and better for at least one. Never add up the ranks of the
arguments.

Values and pointers do not implicitly convert to each other. A derived value
never matches a parameter of a base type: that conversion is the explicit
`as<Base>(value)` (HUC0 specification section 4.10.8).

Expand [forwarded lists](huc1/huc1-specification.md#forwarding-arguments)
before comparing arity or conversions. A parameter from a list has
the same rank as a written parameter. Prepare the chosen structure's
member signatures, including its expanded lists, before detecting
duplicates and selecting an init or method.

A generic call uses its primary for deduction and its complete
angle arguments for structural matching (section 9). A body-level
`if1` runs only after selection. A failure in the chosen body ends
the request.

### 6.5 Foreign names

**Lookup.** Resolve each `c::` name only in the module's C unit and its imports
([C integration](huc0/c-integration.md), sections 2.1 and 3.1). Require an
earlier C block or an imported declaration, and use each entity as C knows it
at that position: a structure is complete only when its definition is in an
earlier block. Take C types, layouts, qualifiers, link names, and signature
classification from Clang; never recompute them.

**Diagnostics.** Diagnose, when HUC code uses the name: a missing or later-only
declaration, a macro, a `static` function or global owned by another module, a
`static` function that its C unit never defines, and a C construct that HUC
cannot represent. Check each module's imports for two different C declarations
of one name, even when nothing uses the name (C integration section 3.2).

The missing `static` definition has three checks (C integration section 3.3).
For a use by HUC code, the answer is known at the use, because the whole unit
is parsed first. For a use by C code, turn Clang's warning
`-Wundefined-internal` into an error. As a net under both, after a C unit's
code is generated, its LLVM module must hold no bodiless declaration that
stands for a C function with internal linkage. Clang gives such a declaration
external linkage, so the linker could bind it to an unrelated function.

**One parse for each C unit.** Clang parses a module's C blocks as one
translation unit before the checker reads the module's first item. C
blocks stand only at module scope, and no code that runs later can add
one. Process units in import order because Clang reads the precompiled
module files (`.pcm`) of the C units they import. Clang keeps these files
in memory for this session only.

The first unit supplies target layout and ABI information even in a pure
HUC program. Later modules without C blocks keep their identity and import
edges without starting another Clang instance or producing a PCM.

- *Each block is its own file.* Give Clang a small main file that includes the
  blocks in order, each as a file held in memory. Place each block file in the
  directory of its HUC source file. A quoted `#include` then resolves as C
  integration section 2 requires. Start each block file with a `#line`
  directive of HUC's own, naming the HUC source file and the block's line.
  `__FILE__`, `__LINE__`, and Clang's diagnostics then use HUC positions, and
  a `#line` in the block's own text still overrides it. In a test, a quoted
  `#include` after a `#line` still resolved by the real directory of its
  file.
- *Not Clang's incremental mode.* That mode ends a small translation unit
  after every input. In LLVM 23.1.5, `Parser::ParseTopLevelDecl` runs the
  end-of-unit step whenever its input runs out, and that step completes the
  tentative definitions of the input. In a test, `int values[];` in one input
  and `int values[4];` in the next was a redefinition error. One C file
  accepts both lines.
- *What Clang checks at the end of a block.* Because a block is a file, Clang
  itself rejects a preprocessor conditional, a macro call, or a comment that
  runs past its end. It does not reject a declaration that does. In a test,
  `int x` at the end of one file and `= 3;` at the start of the next were
  accepted as one declaration. So check each top-level declaration: its first
  token and its last token, the closing `;` included, must lie in one block.

**C facts are recorded by block.** While Clang parses, the layer records what
Clang learns:

- Give Clang an AST consumer of HUC's own. In `huc0` it sits in front of
  Clang's code generator; in `huc1` it stands alone, because HUC1 compiles no
  C. Clang calls its `HandleTopLevelDecl` for each top-level declaration, and
  its `HandleTagDeclDefinition` each time a structure, union, or enumeration
  becomes complete.
- Record each call with its block: this entity was declared, or became
  complete, in block *k*. Find the block from the source position of the
  event: the block file that holds it, directly or through the headers that
  the block includes. For a position inside a macro expansion, use the place
  where the macro was called. What arrives through imports counts as block 0.
- Do not use "the block that Clang is reading when the callback fires". The
  parser reads one token ahead, so the callback for the last declaration of a
  block can fire after Clang has entered the next block.
- Keep immutable fact values for every declaration or completion event. The
  facts in force at block *k* are the latest recorded at or before *k*. A
  Clang declaration pointer can identify the entity, but is not a historical
  snapshot: Clang can later change that declaration's type or completeness.

Every lookup takes a position, "this name as of block *k*", and is answered
from this record. HUC1 needs positions far behind the checker: a deferred body
is prepared later, perhaps after the whole module was read, and must see C as
of its own definition. A C spelling written in a fragment uses the
insertion site. A substituted C type keeps its supplied view. No AST
snapshot or repeated C parse is required.

**The end of the unit.** Clang's end-of-unit step runs once, when the parse
ends. It can change a declaration. For example, a tentative `int values[];`
with no later bound becomes `int[1]`, and Clang reports that through
`CompleteTentativeDefinition`. Record such changes as end-of-unit facts, apart
from the block entries. They serve importers and code generation. They never
replace a block entry, so HUC code inside the module still sees
`int values[]`. The end of the parse is not the end of C code generation,
which waits for HUC's symbol requests (section 13.5).

**A name is resolved once; completeness is asked at each operation.** The two
kinds of C fact behave differently:

- *The declaration.* When the checker resolves a `c::` name, it takes the
  declaration in force at that position and stores it in the HUC node: the
  entity and its declared type. Later passes use the stored declaration and
  never look the name up again. A global declared `int a[]` above the use and
  `int a[4]` below it keeps the first type at that use.
- *Completeness.* A structure, union, or enumeration is one entity, complete
  or not. Its type handle carries identity only, and the record holds the
  block in which it became complete. An operation that needs a complete type
  asks with its own position. This includes `size_of`, `align_of`,
  `offset_of`, field access and by-value use. An alias written above a
  structure's definition gives field access below it, as a C typedef
  does (C integration section 2.1).

A pass that runs late must ask with the position of
the operation, never "as of now". Otherwise a layout computed late would see a
more complete C state, and would accept code that must be an error. Later
passes may still ask Clang for a fact that cannot change with the position,
such as the layout of a record already known to be complete.

In HUC1, a written C name uses the deferred body's definition context, or
a generated token's insertion site. An operation on a supplied foreign type
uses its completeness context: the module and historical position of the
request that supplied the type, with its imports. Forwarding the type through
a nested generic keeps that view. An alias names the same type; a fresh
request through it uses the new request's view. See C staging section 1 and
Declarations and preparation section 3.1.

Keep these views separate from canonical type IDs. Queries take an explicit
context, never an unqualified block number from another C unit or the final
AST state. Record the dependent facts a prepared body requires, and check
them at every request, including reuse of a complete preparation record.
An incomplete foreign view cannot borrow completion from another requester.

**Reference answer.** Tests need a second answer for "C as of block *k*".
Build a C file from blocks 1 to *k*, after the same imports, and end it with a
probe: one line of C that performs the operation in question, such as
`sizeof(struct node)`. Clang accepts or rejects the probe where it stands,
before its end-of-unit step, exactly as C code at that position would. Compare
that answer with the recorded history (section 17.6). Do not inspect the
finished AST of the shortened file instead: the tentative array above would
already have its bound. Test end-of-unit facts and their delivery to importers
separately.

**C-ABI functions.** Check each `callconv(c)` signature, each binding of a
function name to a C function-pointer type, and each C declaration of an
exported symbol (C integration sections 6.2 to 6.4). Reject an unmarked
function where C expects a function pointer.

**Printing.** The printer emits C blocks before concrete HUC declarations,
preserving each C unit's internal block order and the already-checked source
bindings. Above each block's text it prints a `#line` directive with the
block's source file and line, so that `__LINE__` and `__FILE__` keep their
values at lowering ([C staging](huc1/c-integration-staging.md), section 4).

**Values at the boundary.** Only C-representable values cross by value:
scalars, pointers, and C types. Reject HUC structures, Advanced/drop types,
compiler-only types, and compiler metadata there. A C function that C declares
non-returning has result `never`; `never` parameters remain invalid. Aliases
are checked after canonicalization so they cannot hide a forbidden boundary
type.

### 6.6 Which stage reports an error

HUC1 runs the complete shared check on all code it keeps, before it prints.
That includes the flow checks of section 12, so HUC1 builds MIR for every
retained body, not only for the bodies it runs. Errors covered by the shared
HUC frontend are therefore reported by HUC1, against the user's source, with
its specialization and generation chain. This is not a promise that staging
finds errors that require C code generation, target lowering, or linking.

The plan requires the shared HUC0 frontend to accept successful HUC1 output
within the supported subset, using unchanged inputs
([implementation plan](implementation-plan.md), section 11.7). The error
classification depends on which check fails, not just which compiler runs:

| What goes wrong | Handwritten HUC0 | Staged HUC0 |
|---|---|---|
| Shared HUC syntax, name, type, permission, lifecycle, or flow check | User error | Internal error if the input, settings, and supported subset are unchanged |
| C preprocessing or semantic error | User error | Normally reported during staging; a repeated failure with identical inputs and settings requires investigation of the compiler |
| C code-generation or assembly error | User error | User error: staging does not compile the C body |
| A recorded input changed (C integration section 8) | Does not apply | User error: a header changed after staging |
| Unsupported backend operation, target, or toolchain; link failure | User error or unsupported-feature diagnostic | Same classification; not automatically a compiler bug |
| MIR checker or LLVM verifier failure | Internal error | Internal error |

`huc build` promotes only the repeated shared HUC frontend failures above to
internal errors (section 4.3), with the origin chain. Preserve ordinary C and
toolchain diagnostics, including their C-block locations.
`huc lower` run by hand on the same file reports a source error,
because the file may have been edited.

**Warnings across both checks.** Report warnings from compiler bodies
and from the checked HUC0 text with the same settings. Map each report
to the source and keep its origin notes. Do not compare or merge
reports across evaluations, specializations, insertions or loop
iterations. A standalone invocation reports its own warnings.

For example, Clang accepts this C body during syntax checking but rejects its
nonconstant immediate operand during machine-code generation:

```c
int broken(int x) {
    __asm__("" : : "i"(x));
    return x;
}
```

That is a C source error, not evidence that HUC1 printed invalid HUC0. Section
13.6 says how such a message keeps its C position.

**The second check is not enough.** Reparsing catches output that HUC0
rejects. It does not catch output that HUC0 accepts with a different meaning:
a printed name that resolves to another declaration, a lost pair of
parentheses, or a literal that gets another type. Two measures cover this:

- *Print from the checked structure.* Print the canonical name of each
  resolved declaration. Apply the
  [grouping rules](huc1/huc1-specification.md#grouping-in-printed-huc0)
  equally to source and generated code. Decide parentheses from the
  grammar position, precedence, associativity and side of the operand.
  Separate tokens with whitespace where needed. Omit a block's braces
  only where its statements can stand directly in the enclosing scope
  with the same bindings, jump targets, lifetimes and cleanup on every
  exit. Keep source origins on the surviving tokens.
  Preserve the type of each materialized value. For example,
  use `12u32` when the destination has a different type. An `f32`
  value keeps its suffix in an `f64` destination because a bare
  literal would be read as another number. For a structure with
  several inits, keep the type of every argument and of every
  compiler value inside an argument. A function
  value or a typed null that needs its type prints inside `as<T>(...)`
  (HUC1 specification section 5.12.6).
- *Compare in tests.* A test mode compares what HUC1 held with what the HUC0
  compiler builds from the printed text: for each retained body, the same
  resolved declarations, operator grouping, expression types, constant
  values, control transfers and cleanup on each exit (section 17.6).
  A difference is an internal error. Compare the results afterward
  so the printed text remains the only input to HUC0.

## 7. Typed HIR

HUC0 HIR is expression-oriented, typed, structured, and fully concrete.

`ValueUse` distinguishes:

```cpp
enum class ValueUse { Read, Observe, Copy, Relocate, Place };
```

Every expression includes:

```cpp
struct HirExprHeader {
    HirExprId id;
    TypeId type;
    ValueUse use;
    SourceOrigin origin;
};
```

This distinction keeps the backend from having to rediscover transfer intent
from plain storage representations.

**Categories and operations.** Basic and Advanced are type categories; `Copy`,
`LogicalCopy`, and `Relocate` name compiler operations, not categories.

- Same-type Basic binding uses `Copy`.
- Relocation of an Advanced value uses `Relocate`: the destination becomes
  active and the source lifetime ends without `drop`.
- Explicit duplication through a type's `copy` method, with a body or
  fieldwise, uses `LogicalCopy`.

Representative HIR operations:

```text
LoadCopy(place)
LoadRelocate(place)
Take(place)
AddressOf(place)
SlotAddress(place)
PointerFromAddress(address, raw_pointer_type)
LogicalCopy(value)
ConstructInPlace(destination, constructor, arguments)
InitializeAt(pointer, initializer)
DestructAt(pointer)
DropLocal(path)
SetActive(root, value)
Call(function, arguments)
Replace(destination, initializer)
```

**`ConstructInPlace`.** It is not shorthand for “construct a temporary, then
relocate.”

- A direct constructor uses its immediate destination. Array literals build
  elements in order and a conditional forwards its destination to the
  selected arm (its temporary outside direct-result positions).
- A fresh relocatable argument is handed to its parameter at call entry;
  a relocatable result is handed to its caller at return. A written copy
  method is a call. Fieldwise and array copies just apply each part's rule.
- An unmarked local copies or relocates as usual. A marked non-relocatable
  local is the result object. For a marked relocatable local, record
  handover and end it at return, even if lowering reuses
  the same physical storage
  (HUC0 specification sections 6.2 and 7.8).

**`Replace`.** It is the cleanup of the destination, and then the
initialization of the same place. It keeps no plan of the right side across
the cleanup.

- Evaluate the destination place once. Drop the old value if the place is
  active. Then lower the right side as the initializer of that place, with
  the rules of `ConstructInPlace` and of a declaration.
- Array literals drop old elements in reverse, and then finish each new
  element before the next one starts.
- While the right side is lowered, a tracked root is Inactive. So the
  ordinary use check rejects a right side that names its destination.
- Preserve this order through inlining.

**`old` operands.** The parser accepts `old` only right after the opening
parenthesis of a parenthesized expression or of an argument list, and the
operand is the whole expression in those parentheses. Before a full
expression is lowered, collect its `old` operands in source order, and
evaluate each one first (HUC0 specification section 5.1). The form then
lowers as the same parentheses with that value in them: `f(old e)` is the
call `f(t)`, and `(old e)` is the parenthesized `(t)`.

- The form means a hidden local `t` with the operand as its initializer,
  and `t` in the same parentheses. Where the form is itself a by-value
  argument of a function or an owned receiver, `t` is the prepared argument.
  The parameter receives it at call entry under the ordinary handover rule.
  Everywhere else `t` is a place of its own that ends with the full
  expression. That includes a marked argument of a fieldwise init, which
  has no parameter places: copy or relocate `t` into its field when the
  call binds that argument. A place operand is a relocation or a copy out
  of the place. `&(old e)` is the address of `t`.
- Check the operand where the form stands. Its type context is that of
  the same expression with no `old`: a literal takes its type from there,
  the same conversions apply, and the type of `t` follows.
- Keep the temporaries of the operand alive to the boundary of the full
  expression. At that boundary, destroy the hidden locals that still hold
  a value and the remaining temporaries in one reverse order of completed
  initialization. Take that order from the order of evaluation, and not
  from the order of the source text: the `old` operands are built first.
- Where the form is the whole right side of a `Replace`, or the whole value
  of an `InitializeAt`, `t` is a place of its own too: relocate it into
  the destination after the cleanup, or copy it for a Basic type.
- Before folding runtime conditions, walk the prepared full expression.
  Record the enclosing right operands of `&&` and `||` and the two
  value arms of `?:`. A marker anywhere inside one of them, including
  in a nested call, gets [err-guarded-old](huc0/diagnostics.md#err-guarded-old).
  Point at the marker and the guarding operator. Reset this context at
  a new full expression. A guard inside a marked operand retains
  ordinary short-circuit evaluation.

**Direct array addresses.** For a direct `&a[i]` with an addressable
array, look through parentheses and check the base, permissions,
alignment and index type as usual. Evaluate the base and then the
index once, producing a pointer without a load or an intermediate
element access. Use `0 <= i <= N` for this address and `0 <= i < N`
for an element ([warn-array-bounds](huc0/diagnostics.md#warn-array-bounds)).
In `&a[i].field` the field projection requires a real element.
Carry the selected array's bounds into the interpreter. No implicit
runtime bounds test is needed.

**Sources.** HIR records whether a source is a tracked root, a pointer
dereference, or a direct subobject.

- Transferring from a named root requires `mut` before its name; extraction
  through a pointer requires pointee `mut` instead.
- A fresh function result, explicit `copy` result, or unavoidable constructor
  temporary can be transferred once without a source declaration marked
  `mut`. Direct construction in the destination remains preferred and creates
  no such temporary.

**Relocation.** Evaluate the writable source once. HIR preserves the
distinction between direct field selection and addressing through a
pointer, index or union. A direct Advanced transfer from a local,
parameter, `self` or any nested or inherited field cancels cleanup
for that place. In particular `value.field` and `*(&value.field)`
have different cleanup behavior. Neither inlining nor a known address
changes it.

A pointer, element, global, union member or field of a temporary has no
separate flag. The lifetime check in section 12.1 can reject a proven
second use or cleanup without altering any of these obligations.

**Indirect destinations.** Indirect destinations may be replaced when their
validity and activity preconditions hold. Containers manage their backing
storage and initialized element ranges explicitly.

**`Take`.** `Take` of a Basic type lowers to `LoadCopy`, including ordinary
bit-field or under-aligned loads. It leaves the source unchanged. For Advanced
`T`, relocate straight into the enclosing expression's destination, then
default-construct in the source. Do not introduce a temporary to handle
aliasing. A call receiving or returning the result still observes handover.
When the enclosing expression needs a temporary, that temporary is the
destination itself and follows the ordinary full-expression cleanup rules.
Examples are a discarded `take src;` and a receiver, as in
`print((take text).view());`.
Do not drop the old value, clear its bytes, or change automatic source cleanup
state. The constructor sees the source slot's actual address.

`Replace` treats Advanced `Take` like every right side. After the old
destination is destroyed, evaluate the source place, relocate the source
straight into the destination, and emit the default construction in the
source slot immediately after it. Do not allocate a second result, and do
not branch on address equality when the two pointers might alias: an
overlapping `*p = take *q` is undefined behavior
(HUC0 specification section 6.6.1). These operations must keep their order
without inlining.

**`InitializeAt` and `DestructAt`.** `InitializeAt` represents `init_at`:
evaluate the pointer once, then initialize its slot from the second operand
using `Copy`, `LogicalCopy`, `Relocate`, or destination construction. The
result is `void`. Do not create a by-value initializer parameter or drop an
old destination. Evaluate nothing of the second operand before the pointer,
except its `old` operands. `DestructAt` evaluates its pointer once.
Only an Advanced pointee is destroyed. Both operations leave aliased
cleanup flags unchanged. A directly moved source updates its own
state normally.

**`DropLocal` and `SetActive`.** Both use a writable direct path.
`DropLocal` destroys an Advanced place now and makes it Inactive.
`SetActive` updates the cleanup state of the selected subtree without
accessing the object or changing its lifetime. A Basic operand ignores
both operations except for flag writes to mutable `[noinit]` locals.

## 8. Compile-time evaluator

### 8.1 Initial strategy

Compile-time work has two parts:

- The **preparer** walks a selected body in source order. It runs the
  compile-time items it meets and keeps the runtime code. It never runs runtime
  code (section 8.3). It lives in `huc1`.
- The **interpreter** executes final MIR with concrete values, in-process
  (section 11.2). It runs typed HUC1 compile-time code and ordinary-function
  bodies. It lives in `huc_interp`.

Lower ordinary bodies to the same sequenced MIR the LLVM backend uses (section
11), extended with compiler-only values, so evaluation order, relocation, and
cleanup cannot drift from generated code. Do not:

- generate and compile a temporary C++ program for every compiler call;
- execute arbitrary host C++ plugins;
- represent metadata as source strings;
- use host addresses as stable identities.

An interpreter is slower than native execution, but makes it much easier to
provide repeatable results, inspect execution, and report errors
at source locations. Bytecode can improve performance later.

### 8.2 Values

```cpp
struct CtPointer {
    CtBlockId block; // the null ID for a null pointer
    CtPathId path;   // slot index and subobject path within the block
};

using CtValue = std::variant<
    bool,
    CtInteger,
    CtFloat,
    CtStringId,           // constant literal bytes, with length
    CtNameId,             // validated spelling for substitution
    CtCodeId,             // tokens, bindings, origins and block requirement
    CtListId,             // a list in the compile-time heap
    CtStructId,           // a structure in the compile-time heap
    CtPointer,
    TypeId,
    SemanticId>;          // internal stable identity
```

There is no symbolic value. The interpreter only ever runs concrete values;
runtime code that stays in a prepared body is never run by it (section 8.3).

**Heap.** The evaluator owns a compile-time heap with deterministic object IDs.
Its allocation order is not observable except through equality defined by HUC.
The stable semantic-ID case is an implementation facility for family
selection and residualization; it is not yet a public reflection API.

**Builder inputs.** Keep each capture's represented type, tokens,
fixed compiler values, lexical bindings and written origins on the
call frame. The body can query the type, then during execution inspect
the spelling, forward the capture unchanged or substitute it.
A block parameter records a requirement, never the caller's statements.
See section 8.4.2.

**Names and strings.** An incoming name can produce a fresh string.
At `meta::Name(view)` validate and copy the entire view before the
owner dies, even when the name is never used. A fixed local permits
only substitution. Keep views returned by `meta::expr` in read-only
translation storage. Handle `std::String` as an Advanced owner and
`std::StringView` as a borrow. Strings returned by `str()` and
`render()` follow normal cleanup and leak checks. Release translation
storage on errors and cancellation as well as success.

**Blocks.** Every compile-time object lives in a block: a frame slot, a `let1`
object, a string literal, or a `meta::allocate` allocation.

- A pointer is a logical block ID plus a path to a slot or subobject, resolved
  in the current compiler state, never a host address.
- Each block version records its type, written bytes, and live objects,
  including payloads constructed in byte regions.
- In each native union, track the live member declaration or the
  empty state independently of the binding flag. Keep the member
  path on pointers. For a Basic store select nested members from
  the outside in after evaluating the right side. Preserve written
  parts of an unchanged member. End replaced lifetimes and reset
  written parts on a switch. Apply the
  [evaluator checks](huc1/huc1-specification.md#584-native-unions)
  to each reached operation, including a copy or handover. None of
  this bookkeeping appears in printed HUC0 or runtime storage.
- Check every executed dereference, `init_at`, Advanced `drop_at`,
  extraction and deallocation against HUC1 specification section 4.1.
- For `init_at`, evaluate the `old` operands, then the pointer. Finish
  a scalar read or plain Basic copy before ending the old lifetime.
  For an in-place build, end it before evaluating the initializer.
- Relocating an enclosing object that carries a live `[norelocate]` payload,
  and `drop` of a root that was already ended as a whole, are evaluator
  errors. Record the end of a whole root separately from the state of its
  parts, and separately from its active flag.
- `SetActive` never fails by itself. A root with missing fields, with only
  a base rebuilt over the base part of a virtual derived object, or one that
  was destroyed as a whole may still have its flag set to false
  (HUC0 specification section 7.7). A read, a cleanup, or an Advanced
  assignment that finds no live value where the flag is true is an
  evaluator error. So is a use of a `[noinit]` field or global that was not
  built, and a copy or relocation of a value that holds a HUC structure
  that was not built (HUC0 specification section 4.9.8). Make that check
  at each of the three whole-value operations: `Copy`, `LogicalCopy`, and
  `Relocate`. So the ordinary Basic copy in `let b: Frame = frame;` is
  reported, and a written `copy` method does not escape the check either.
- Whole-aggregate transfers carry unwritten bytes without typed reads.

At call entry, give each fresh relocatable argument a distinct parameter
object. At return, hand a relocatable result to a distinct destination
before running cleanup. Check the value's live subobjects and any payloads
in its byte array at each handover, then end the source. For a
relocatable non-scalar result, reserve the destination from call entry
through cleanup, including against independent `init_at` and `drop_at`.
The callee can pass the address of its own live result to a helper before
return. A non-relocatable result uses one logical object throughout.

**Pointers.**

- Pointer arithmetic follows array/allocation slots or the whole byte-storage
  region, including one-past addresses. A pointer to any other object behaves
  like a pointer into a one-element sequence.
- A direct `&a[N]` forms the array's end. For a nested array, preserve
  each row's bounds. Reject an executed access through the end pointer.
  Check actual offsets, remaining bytes and target alignment for every
  scalar load, scalar store, `init_at` and Advanced `drop_at`, including cases
  where static warning evidence was unavailable.
- Ordering pointers into different blocks and converting a pointer to an
  integer are diagnostics.
- Actual `u8` and `c8` objects are ordinary values; viewing an object of
  another type through `u8*` or `c8*` remains an error until
  representation inspection is supported. This does not prohibit constructing
  and using typed objects in byte-array backing storage; that only needs
  target offsets and typed payload records.

**Numbers.** Integers use target widths. Floats use strict IEEE
binary32 or binary64 arithmetic, independent of host settings.
In compiler execution, canonicalize a NaN at the operation that
produces it. This applies to binary `+`, `-`, `*` and `/` and to
conversions between `f32` and `f64`. Construct the prescribed quiet
NaN in software (HUC1 specification section 4.1).

Copies, `bit_as`, unary `+` and a floating cast to the same type
preserve the bits. Unary `-` toggles only the sign bit. In
`-(x + y)`, if the sum is a NaN, canonicalize the sum and then
flip its sign. A later load, store or print preserves that result.

### 8.3 Preparing a function body

Use the same preparer for program and compiler bodies. A request
for a generic function in the program queues its body for the end of
the requesting file. Save the checked program body for the printer.
A compiler call needs a compiler body now. Lower that body to MIR
and run it with the call's arguments (section 8.4).

During preparation, ordinary parameters have types but no values.
Walk the selected body in source order.

- an operation scheduled for compiler execution evaluates with concrete
  inputs: the preparer gives it to the interpreter;
- program code is checked and kept, and the printer can print it
  as HUC0;
- In an `if1` chain, test each reached condition as a compiler `bool`.
  Prepare only the selected body.
- `if`, `switch`, `for` and `while` stay in the kept body.
  Prepare every written branch, arm and body. Resolve labels, jumps
  and named loop exits after all selected local insertions, before
  folding ordinary conditions. Keep the name on the exit when printing.
- `for1` initializes its optional header binding once in a loop-local compiler
  scope, tests the condition, and prepares and inserts its body once per
  iteration; after each completed iteration it evaluates the update list in
  order before testing again. Neither the binding nor its scope is emitted;
- a standalone `#` inserts the result into this body. Only preparation
  of the program can publish declarations at the anchors of section 10.

### 8.4 Compiler calls

An `@` operand must produce a compiler result. An ordinary call in
compiler code already has that requirement.

- Each compiler call prepares and executes its own compiler body.
  All local insertions belong to that body.
- Intrinsics act in the current preparation. For example,
  `meta::for_program()` needs no separate body.
- Bind ordinary parameter values only after preparation. A builder
  receives its captures, names and fragments at that point.
- Concrete evaluator inputs do not become family binders or affect mangling.
- An unresolved value needed during actual evaluation is an error.

A captured operand may mention a program variable without loading
it (section 8.4.2). Its description is available when the builder runs.
A result used as a program value must have a HUC0 representation.

**Printing.** A compiler call never schedules the called function for
printing. A retained program reference requests its definition even
if the compiler already ran it. Keep program records separate from
the frame of a compiler call. Retain non-generic user functions even
when uncalled. Print non-generic functions of the supplied `std` only
on demand. A builder has no program body.

#### 8.4.1 Calls to functions

Code executing in the compiler may call a `fn` without another `@`.
An explicit `@` can also enter this evaluation from runtime source. Resolve the
call normally, require its HUC definition, and evaluate its prepared, checked
body under HUC1 specification section 4.1. Local variables keep
their `let` spelling; their storage is evaluator-owned for this call.

**What runs.** Accept the runtime language: every scalar type including `c8`
and floats, Basic and Advanced structures with constructors, methods, `copy`,
relocation, and `drop`, pointers to compile-time objects, raw storage with
`init_at`, `drop_at`, `take`, and pointer/field/element extraction,
and compile-time allocation. Execute them over the checked block model of
section 8.2. Deferred compiler helpers and builders can use compiler
intrinsics and assign `let1 mut` storage. Reject compiler-only operations
that survive into the program.

**Rules while running.**

- Support local mutation, control flow, and nested calls with shared
  instruction and the fixed 512-active-call limit. Apply the same rules in
  callees, including concrete generic `fn` bodies.
- Check executed operations, not merely the outer signature. An untaken
  ordinary branch may contain an unsupported operation, but must still pass
  ordinary syntax and type checking.
- Never invoke arbitrary native or foreign code.
- Report an error with the call stack when execution reaches `staged_file()`
  or `staged_line()`. Their values exist only when the staged file is lowered.
- Reject accesses to runtime storage, a non-generic function naming `let1 mut`
  storage, and untracked external inputs.
- A non-generic function may change `let1` objects through pointers or borrowed
  receivers it receives.
- Immutable compiler-known constants are readable and become dependencies.

**Arithmetic and errors.** Use target widths. Unsigned arithmetic wraps
and integer narrowing keeps the low bits. For floating-to-integer
conversion, reject nonfinite input and check the range after truncating
toward zero (HUC0 specification section 5.5). Show the evaluation call
stack on failure, as for signed overflow, integer division by zero,
invalid shifts and memory errors (section 8.2). Unsupported operations
and exhausted budgets also stop evaluation with an error. A forced
call cannot fall back to runtime execution.

**Preparation comes first.** Parse local insertions into the
compiler body before executing it. Reject either module action
when reached in that body. A later program request must still
produce its own module output. These rules grant no permission to
execute arbitrary native code.

#### 8.4.2 Capturing builder arguments

**Select by spelling.** For `f(x)` and `@f(x)` resolve `fn`. For
`#f(x)` select the `fn1` family with that name. Never switch groups
after a failure. Process arguments from left to right. A `fn` needs values. A
builder gets one typed capture per ordinary parameter, even for a literal or a
call without program inputs. The header identifies block, name and fragment
parameters. No per-call classification or extra overload ranking is necessary.

**Type the operand.** Use the unevaluated lookup of `type_of`.
Apply any explicit or deduced parameter type as context. Check
pointer permission exactly after resolving `mut?`. Keep angle
arguments, explicit `@` results, declarations, source positions
and C completeness facts. A call can require a concrete signature.
Only a use retained in the program requests the callee's program
body.

**Fix available compiler values.** A local of the body being
prepared keeps its declaration. A nested builder call while that
body runs in the compiler snapshots existing local values. Use
a HUC0 spelling of the same type for each fixed value. Reject
compiler aggregates, addresses into compiler storage and other
unprintable values. Capture never invokes a user copy or borrow.
Leave calls and member operations in the operand. A builder capturing
`tick()` leaves the call for each inserted use. `@tick()` forces
the call during preparation.

**Use and forwarding.** A capture has no runtime object or active
flag. Reject reads, writes, address-taking, storage and `fn` calls on a
capture. Only an unchanged parameter, possibly parenthesized, can forward the
original operand to another builder. A builder's own standalone insertion
occurs before its arguments are available. Returning a nested builder call
forwards during execution.

**Spelling.** An executing builder can ask `meta::expr(x)` for a
stable read-only `std::StringView` of the parenthesized operand.
Keep canonical paths and concrete specialization names. Resolve
`source_file()` and `source_line()` at the written argument.
Keep the staged pair as calls. A nested `@meta::expr(x)` cannot
inspect the incoming capture while preparing the builder.
Substituting the view produces a quoted literal.

**Insert.** Substitute the parenthesized expression, preserving
resolved declarations. If a captured local has been hidden or
gone out of scope, report the original and intervening declarations
and the insertion. Do ordinary lookup for plain generated names,
name substitutions and the caller block.

**Lifetimes.** A capture owns no represented object. Generated bindings
can own Advanced temporaries. Apply ordinary cleanup at the resulting
scope boundaries. Repeated insertion can repeat effects.

### 8.5 Resource control

The evaluator tracks:

- executed instruction count;
- call depth;
- allocated compile-time bytes;
- generated-byte count;
- specialization depth.

Limits are configurable and included in diagnostics. The implementation should
print the most recent evaluation frames rather than a C++ stack trace. HUC call
frames live in the interpreter's own stack, not on the host stack (section
4.3).

### 8.6 Effects and dependencies

**No ambient effects.** The bootstrap interpreter has no filesystem,
process-environment, network, clock, random, or host-process APIs. It executes
permitted changes to compiler storage in source order.

- Record the tokens, bindings, insertion point and origins at `#`.
- A reached `meta::error` fails translation. Reject output operations
  such as `std::print_line` in compiler execution.
- Constructing a fragment publishes nothing. `meta::for_program()`
  reads the purpose of the active preparation.
- These operation contracts do not require whole-function caching analysis.
- Track loaded HUC1 modules, the versions and contents of the bundled
  interface and library, private C inputs and target settings.
  Any future explicit external-input API must return
  a dependency record with its value and is part of the separate
  compiler-library design.

**Allocation.** `meta::allocate<T>(count)` creates a block of `count`
empty slots. `meta::deallocate<T>(slots, count)` requires the
original pointer, type and count. Reject a live Advanced value even
inside a union or byte buffer. Release ends all Basic lifetimes and
runs no cleanup. Reject either call in runtime output. After each
top-level evaluation report every allocation unreachable from live
`let1` storage as a leak.

**Where `let1` objects live.** Keep a function-local `let1` alive until its
program body is ready or its compiler call finishes. Module-level bindings
belong to the active module's compiler state,
indexed by stable declaration identity. Allocation IDs identify logical blocks,
not host addresses. The current state maps each ID to a complete block version:
values, alias targets, initialization and lifetime status, and cleanup
information.

**Merging at imports.** Start a module with only its own dependencies. On each
direct import, merge the dependency's completed state into the importing state
in source order.

- Replace conflicting block entries with the later version, even if unchanged.
  Keep nonconflicting entries.
- Treat a structure or allocation as a whole block, not a collection of
  independently merged fields.
- Distinct allocations remain distinct; imported paths to one shared
  allocation retain one logical ID.
- An import does not run language-level assignment, relocation, a `copy`
  method, or `drop`.

**A saved version cannot change.** A state is a map from block ID to block
version. The types enforce that a saved state is never changed:

- A saved state holds only frozen versions. Each is a constant shared object,
  such as `std::shared_ptr<const BlockVersion>`, so no code path can write to
  it.
- The current compiler state may also hold working versions that it alone owns,
  and may change those in place.
- The first write to a block that is still frozen copies it into a working
  version. A merge overwrites entries of the importing state's map; it never
  touches a version.
- Saving a state freezes its working versions. A fresh view of a saved state
  is then a cheap copy of its map.

Preserve aliases, private supporting objects, empty slots, and deallocation
records. Prune unselected versions only when no surviving entry or pointer
needs them; discarding compiler metadata is not a user-language leak or cleanup
event.

**Reads and writes.** All evaluator reads and writes resolve through the
current compiler state. Calls inherit that state even when the callee is
imported; lexical lookup still resolves names in the callee's source. No effect
or caching analysis is needed. Check mutation permissions and lifetime validity
exactly as for local compiler objects. Executing HUC assignment or destruction
performs the usual cleanup in that state; it cannot change another module's
completed state.

**Which state a preparation uses.**

- Prepare a program definition or canonical type from its defining
  module's current compiler state, or a private working view of its completed
  state after the module finishes. It does not inherit the requester's merged
  values.
- Each distinct late preparation gets a fresh view, never a view changed by a
  previous preparation.
- Compiler calls share the enclosing view; a nested request for another
  retained definition gets its own.
- Recursive references to in-progress definitions do not create new
  preparations.
- Retain views through dependent work and queued insertion, then clean them
  privately.
- Prepare and execute a compiler call in the caller's current compiler state.
- Retain already prepared program definitions without adding state to mangled
  names.
- Preserve these context distinctions through nested requests and delayed
  generation; insertion records retain their actual insertion context.

**Read-only fallback.** For a resolved module-level object missing from the
current compiler state, consult its declaring module's completed state through
a read-only fallback.

- Supporting allocation records can be borrowed from the same provider.
- Never bypass an entry in the current compiler state, including an inactive or
  deallocated one, and never borrow from an unfinished module or from a
  sibling's modified state.
- Missing or invalid saved entries diagnose with the
  specialization/evaluation chain.
- Track borrowed provider entries separately from owned working-state entries.
  Every mutating operation, including relocation, lifetime changes, and writes
  through aliases, checks the read-only flag.
- Retain provider references for borrowed pointers.
- Borrowing creates no import, visibility, merge entry, or cleanup obligation;
  record it as a dependency for future artifact validation.

**Teardown.** At the end of translation, visit completed module states in
reverse processing order. In a private working view of each, destroy all
remaining live module-level values, including inherited values, in reverse
recorded initialization order, then check for leaks.

- Separate states have separate lifetimes. Cleanup may write accessible
  mutable objects within that view but never publishes changes back to other
  states.
- Saved results used for imports are the pre-teardown states.
- Call-local and otherwise unreachable leaked allocations keep the existing
  diagnostic rules.
- Per-state teardown can repeat inherited cleanup many times. Sharing backing
  blocks is not permission to skip user destruction or its diagnostics. There
  is no new cleanup-sharing analysis.
- Avoid destructor work for Basic values. A cleanup failure names the affected
  state and ends the translation.

**Names generated late.** Fix ordinary module name availability when it
finishes. For ordinary declarations generated later, record the preparations
that generated them (including identical-declaration sharing). Such names are
visible only within those preparations; state merging does not broaden their
visibility. A compiler body rejects module actions. Late specializations
and impls apply prospectively under the late-request rules; they can make
request/import order observable.

**Future packages.** Future package serialization preserves per-module state,
shared logical object IDs, aliases, lifetime records, and existing prepared
definitions. Its content fingerprints include those values and ordered
dependencies. Source and saved imports must merge identically. Ordinary
compiler-call caching remains disabled.

### 8.7 Staging contexts

**Compile-time control flow.** `if1`, `for1`, and `while1` execute while HUC1
prepares code and may occur at module, type-body, function, or nested-block
scope. Selected output must be valid declarations/members at module or type
scope and may be declarations or statements at function/block scope. During
compiler execution, `if`, `switch`, `goto`, `for` and `while` in prepared
functions execute in the evaluator. Follow the same edges and cleanup as at
runtime and charge executed operations against the evaluation limits. A jump
cannot repeat preparation.

**Storage and requests.**

- `let1` marks explicit compiler storage. Fields and working locals use plain
  `let` and belong to the evaluator or runtime according to the call/type
  request.
- Compiler-only requests do not demand HUC0 definitions.
- Angle headers do not automatically erase types or functions without
  compiler-only parts if runtime code needs them.
- `@` opens a compile-time evaluation island and never qualifies a type.

**Generic `let`.**

- A selected generic `let` specialization must leave exactly one ordinary
  runtime `let` with the family name and no other program statement.
- Code insertion remains forbidden inside a generic `let` selection body as a
  separate language restriction. The ban on `#` in the selection body also
  covers attribute entries there.
- Generic `let` is permitted at module and function/block scope, but never as
  an instance field.
- Every generic `let` uses a selection block, including empty-binder primaries
  and partial/full specializations. Reject direct-declaration shorthand and
  require the family's name on the inner `let`.
- The outer header has no attributes, `mut` on the name, type, or initializer.
- Prepare the inner `let` and its attributes when reached, using the
  bound parameters and compiler locals available there. Apply the normal
  attribute checks to that one list; no header/inner merging is needed.

## 9. Specialization engine

HUC1 indexes one primary family per name and scope for generic `struct` and
generic `let`, and one primary family per name and scope for generic `fn`.
Syntax is retained in these distinct parts:

```huc
struct Buffer<T: auto, N: usize> { ... } // primary binders
struct Buffer<T: auto, N: usize><T*, N> { ... }
struct Buffer<><Widget, 8> { ... } // full specialization

fn convert<T: auto>(mut value: T) -> T { ... }
fn convert<T: auto><T*>(value: T*) -> T* { ... }
fn convert<><Widget>(mut value: Widget) -> Widget { ... }

let selected<T: auto> { let selected: T = T(); }
let selected<T: auto><T*> { let mut selected: T* = null; }
let selected<><Widget> { let selected: Widget = Widget(); }

let value: Buffer<i32, 16> = Buffer<i32, 16>(); // request
let result: i32 = convert<i32>(input);
use(selected<Widget>);
```

**Headers.**

- After a declaration name, `<` starts a deferred header; `(` starts a
  function's parameters.
- The first list always declares binders. `<>` alone is a zero-binder primary.
- A second list supplies a specialization pattern: empty binders mean a full
  specialization; nonempty binders mean a partial one.
- Diagnose `<T>` in a declaration with a hint for `<T: auto>` or `<><T>`.
- The completed header is followed by its body. Reject declaration-level `if1`
  conditions on primaries and specializations; `if1` remains valid inside
  bodies.
- Parenthesize angle comparisons in value arguments and defaults.
- These header choices do not need name lookup. At expression use sites,
  retain ambiguous angle postfixes until resolution as before; the lexer emits
  separate angle tokens.

**Patterns.** Patterns may contain concrete types and values, binders, pointers
whose `mut` must agree, family applications, array suffixes `T[N]`, repeated
binders, and family binders such as `C<T>`.

- Match repeated binders by canonical identity. For `C<T>` bind
  the requested family to `C` and compare its expanded arguments.
- Match each fixed position, then each explicit entry. A final
  list binder takes the remainder, including an empty sequence.
  Apply the same walk inside a family application or function type.
  Check lengths exactly where there is no tail. Only a primary
  with a single list binder admits the full pattern `<><>`.
  Check the same intersections at file completion as at a request.
- Ranking remains "matches a strict subset".
- Record each resolved request so that a later specialization that would have
  been selected for it, or made it ambiguous, is diagnosed; a later
  specialization that would still lose is accepted.

**Families and overloads.** A name can have a non-generic `fn` overload set or
one generic `fn` family. The same module can declare one separate `fn1` family
with that name. A function or builder specialization keeps the expanded
parameter forms and types. It can give its own names to entries from the
primary's list. Check headers even for builders that never execute.

**Binders and deduction.**

- A `T: auto` binder's entity kind is inferred from use; a binder used in a
  type position must hold a type, while typed non-type binders use ordinary
  types.
- Deduce from the primary. For `fn1` use each capture's represented
  type (section 8.4.2). For an operand naming a function specialization,
  expand its header first. A unique signature can supply context to
  the enclosing call, as in [`signal(on_tick<>)`](huc1/use-cases-and-examples.md#451-factory-functions).
  This step requests no function body.
- Non-deducible, non-defaulted binders require explicit angle arguments.
- Resolve `f()` and `f<>()` to the same zero-binder family. Type and variable
  requests retain angles, including `S<>` and `v<>`.
- Call syntax never includes a second list; family selection chooses the
  specialization.
- Only primaries may give defaults to the last binders before the list.

**Structure construction.** Resolve the type request before
preparing fields and inits. An added init may depend on a field
list generated by `for1`. Generate no deduction guides. For
a [factory](huc1/use-cases-and-examples.md#451-factory-functions)
deduce from its primary like any other function.

**Processing a list.** Use the same ordered entries for
[deduction](huc1/huc1-specification.md#deducing-a-list), selection
and expansion. Keep each resolved type or eligible value, its index,
declaration and operand origin. Keep any supplied C view and import
path. A whole list can recur in a call. Each occurrence contributes
the same bindings. Account for every expanded position before
allocating the concrete signature.

1. Expand each known list in place before matching, even across
   the leading parameters of a family or C call. An empty list
   contributes nothing. Use the same rule for angle arguments
   and function types. No boundary survives expansion.
2. Bind the leading angle arguments from the left. Any remaining
   entries supply the complete list. Otherwise deduce it from the
   primary's parameters. Match the leading parameters before counting
   operands for an expanding parameter. Collect deductions from typed
   operands, including a tuple or callback, before resolving literals,
   untyped nulls and overloaded names. Reject conflicting lengths or
   types. Preserve evaluation order and run each explicit `@` once.
3. Expand the header. Apply [pointer levels](huc1/huc1-specification.md#pointers-to-list-entries)
   at each position. Check arity, match nested types exactly and
   resolve each `mut?` independently. Check value conversions or
   exact captures. Select the specialization from the completed angle
   arguments. Only the C declaration determines where C default
   argument promotions begin.
4. Give `args[i]` and its expanded name one parameter identity. Check
   a reached index once, including inside `mut<args[i]>`. The permission
   query reads the selected parameter's permission without evaluating
   its operand. A value has one place and cleanup state. A capture has
   one typed operand and no storage slot. The program receives only
   ordinary parameters and arguments.

**Definition and completeness contexts.** Resolve outside names and
free-call candidates in the selected definition's saved environment.
Use the HUC members and facts available at preparation. For each
supplied C type, preserve the request's view across dependent types and
nested requests. Validate C requirements even on reuse. Do not replay
overload selection or compiler effects. Contexts are independent of
the specialization key and mangled name.

**Selection.** Selection first matches argument count and structural angle
pattern, then binds variables. No separate condition filters candidates. Exact
patterns outrank partial patterns, structurally more specific partial patterns
outrank broader ones, and the primary is the fallback. Declaration order never
resolves a tie. A condition or diagnostic inside the selected body does not
retry selection.

**Placement.** The primary must precede its specializations, and HUC requires
every specialization in the primary's namespace.

- Check placement locally at each specialization: its file must declare the
  family, or declare a type in the pattern that comes before every binder in a
  left-to-right walk of the pattern, including nested type arguments.
- Use canonical types, so an alias gives no ownership, and give built-in types
  no owner.
- When a file finishes, compare each specialization it declared with the same
  family's specializations from the files it depends on. Two that unify, with
  neither matching a strict subset of the other and no specialization for
  exactly their overlap, are an error in the finishing file.
- Only the selected body is parsed.

**Printing.**

- Declare a concrete function before its first printed use. Print
  queued bodies at the end of the requesting file in queue order.
  Preserve the function or type namespace.
- Forward-declare a selected type when needed. If only its name reaches
  runtime code, stop there. Print its definition after the types held
  by value and the declarations that its field defaults need, and before
  the first use requiring the definition.
- Print every method and static function body in an `impl`. Keep a
  declaration in the structure, with signature attributes. If an
  ordinary method needs a later signature type such as an enum, put
  its forward in an `impl` once that type is visible. Put constructor
  entries on the definition. Non-generic bodies written in the structure follow
  the structure and their dependencies, including any module-before
  declarations.
- Keep `copy`, `drop`, virtual, fieldwise and abstract declarations.
  For generic types omit unused ordinary method bodies and their headers.
- Keep local generic variables at their family positions. Start each
  module-scope variable at the selected declaration or after the first
  requesting file's imports for an imported declaration. Wait for its
  type and directly named globals. At a shared position, pick the ready
  variable with the earliest selected declaration in depth-first source
  order. Break ties by first request from the program. Exclude valid self-links.
  Report [err-variable-cycle](huc1/diagnostics.md#err-variable-cycle)
  and the chain for a direct cycle. Indirect reads through calls retain
  the global-order warning.
- The printer records deterministic concrete names and source-header comments;
  it never repeats lookup.
- Print the declarations that HUC1 added to a structure at the end of its
  body, as one group after the line `// generated`: the fieldwise init
  with parameters, the default init, and the fieldwise copy
  (HUC1 specification section 5.15.6).
- Print a fieldwise init and a fieldwise copy whole in the structure,
  written or added. No part of one goes into the `impl`. Print a written
  init as it was written, and never add `[fieldwise]` to it.
- A compiler call alone requires no printed definition.

See [Declarations and preparation](huc1/declarations-and-preparation.md),
section 3.5, for deferred members and dependency ordering.

### 9.1 Keys

```cpp
struct SpecializationKey {
    DeclFingerprint declaration;
    std::vector<SerializedCtValue> compile_time_arguments;
    std::vector<bool> write_permissions; // Expanded mut? positions, receiver first.
    TargetFingerprint target;
    FeatureFingerprint features;
};
```

A key identifies a definition in this translation. Record dependency
inputs separately for reproducibility. Serialize arguments in binder
order after conversion to the binder type. Encode a list as its count
and each entry's kind and canonical identity in order. Direct, deduced
and forwarded forms of the same list yield identical bytes. An empty
list contributes zero permission bits. The key excludes operand types
before conversion, capture tokens, expression text and source positions.

- A type or family contributes its canonical identity. Reject
  `meta::Args` and the three special builder forms as types or
  values, including through aliases or deduced arguments. Values
  must be Basic with no data pointer. Check recursively, including
  union members outside their lifetimes and table pointers. A callback
  signature stores no data pointer.
- Encode the resolved type and the value. Keep target bits for floats,
  the enum and its representation value for closed enums, and the
  concrete declaration and kind or null for functions. Include hidden
  permission arguments. Use the C entity identity for foreign functions.
- Traverse an array in order, and a structure's base before its fields.
  A native union contributes its empty state or its live member and
  value. A C union has no such selection. Reject missing keys or required
  unwritten parts. Ignore padding. Never call a user comparison.
- Use one comparison for defaults, patterns, repeated binders and
  requests. A supplied C view remains a requirement checked on each
  request. Keep it outside the key, along with captured operands,
  host addresses, rendered code and map iteration order.

See [HUC1 specification section 1.11](huc1/huc1-specification.md#111-identity-recursion-and-determinism).

### 9.2 State machine

Each program definition and canonical type has a construction record:

```text
Absent -> InProgress -> Complete
```

**In progress.** Requesting the same `InProgress` runtime function
specialization from its own body creates a recursive call edge. Compiler
execution uses the evaluator call stack and budgets instead: an in-progress
evaluation is not a result. Requesting an `InProgress` type layout before
indirection makes its size finite is an infinite-size diagnostic.

**Failure.** A failed construction ends the translation (section 4.3), so no
record needs a failed state.

**Compiler calls.** Each call needs a fresh compiler body and execution
frame. Resolve it using declarations already published and checked at
that call. Never reuse a previous call's result.

**Requests for program bodies.** Keep a single queue per requesting file,
shared by generic functions and methods, including `<>`, full specializations
and every method of a generic structure. The file whose processing led to a
request owns it, even when a library requests it on that file's behalf.

- The first request for a program body fixes its signature. For a generic
  function a forward provides it, including `callconv`. Reject `export`. Check
  definition attributes once at that request if visible, otherwise with the
  body.
- Queue a concrete program body once and save its initiating request.
  Count calls and function values in the program, implicit calls and
  calls in field defaults and fieldwise inits. A compiler-only call,
  `type_of` or a name alone requires no program body.
- At the first need in the program for a structure definition, request its
  `copy`, `drop` and virtual bodies in declaration order. A compiler
  query can already have prepared the type without requesting these
  bodies. Reuse its headers and layout.
- Drain in first-request order at file end. Append new requests to the
  back. Each body uses its defining module's working state or a private
  view of its saved state (section 8.6). Finish the queue before final
  checks and saving the module. Trace errors through the requests that
  first queued the bodies. Count specialization depth along that chain.
- Print non-generic user functions even when uncalled.
  Include only needed runtime dependencies of the supplied `std`.
  Retain ordinary branches, including ones known never to execute.
  Track `runtime_needed` and `module_output_published` separately from
  evaluation requests.

**Publication.**

- Publish ordered module output once per translation unit and owning
  function/specialization; do not skip distinct insertions or compile-time loop
  iterations within it.
- Distinct `#` statements remain distinct.
- Share a generated module declaration only in the same namespace
  and lexical context with identical tokens and bindings, including
  the distinction between a resolved name and one left for lookup.
  Retain every origin. Validate the C requirements and source positions
  for each. Never share a generated `let1`. Report conflicting
  declarations with both origins.

### 9.3 Naming

Generated HUC0 specialization names use a reserved readable prefix plus a
stable hash:

```text
_HU3app4math6select__A7F19C2E5D0B3F61
```

**The hash.** The hash part keeps at least 64 bits of a stable hash of the
canonical key, which is 16 hexadecimal digits. A hash can still collide, so
the specialization-name table checks every new name. A name that already
belongs to a different key is an internal error, never a silent reuse.

**What the name depends on.** The HUC0 name is deterministic for the defining
family, canonical arguments, and target-relevant ABI identity. Resolve every
alias first, also `usize` and `isize`: with 64-bit pointers `Vector<usize>`
and `Vector<u64>` share one name, in either request order. Use the
argument encoding in section 9.1, including aggregate parts, signed
zero and NaN payloads. The choice of body, dependency fingerprints
and ambient compiler state do not enter the mangled name.

**Symbols.** The LLVM backend maps this identity to a deterministic,
target-linker-compatible symbol in a reserved HUC mangling namespace. It need
not be a C identifier.

- Distinguish HUC internal names from explicit foreign symbols and platform
  C/C++ mangling conventions (including the Itanium `_Z` prefix), accounting
  for target symbol decoration.
- Detect conflicting emitted definitions and foreign symbol declarations
  rather than assuming a prefix alone rules out every user-chosen foreign
  name.
- Preserve readable source names through debug information and origin maps.
- Exact symbol spellings remain implementation details until a native HUC ABI
  is specified.

**The name table.** Assign the canonical qualified HUC0 name when
a concrete signature is resolved. Keep the association with its
specialization. Captures and substitutions retain the selected binding
across namespace changes. Descriptions can show its concrete spelling.
Neither a name reservation nor a rendered string requests a program body.

A retained program reference requests its definition through the normal
queue. A compiler call needs the declaration and definition at the call.
Keep pending module declarations invisible. Emit ordinary declarations
with the matching concrete names so HUC0 can resolve them independently.
No hidden name table crosses the output boundary.

**Imported families.** An imported family may receive a caller-defined type
without a reverse import. Substitution carries canonical type identity.

- Body names resolve in the source context of the file that wrote the selected
  definition: the family's file for the primary, or the owning file for a
  specialization. That file's import environment, aliases, and private
  declarations apply, and its `#` statements belong to it.
- Unqualified names resolve in the family's namespace.
- The concrete function keeps the family's namespace; declarations and bodies
  follow the placement rules for the first request from the program. Module
  actions use the anchor of the body being prepared.
- Reopen namespace sections for that output and print canonical references; do
  not invent caller-side lookup for the function body.

**Order.** Preparation follows deterministic source and depth-first import
order. The file-end queue preserves first-request order. The flattened
output depends on every specialization the program needs and the
order in which their declarations become visible. Compute both for
each compilation, including requests from importing files.

## 10. Code generation and insertion

The implementation composes HUC1 tokens. Text is an inspection
result or literal data. Never re-lex a rendered string as code.

```huc
fn1 counter(name: meta::Name) {
    return meta::local { let mut $name: i32 = 0; };
}
let1 code: meta::Code = #counter(.generated);
#code;
```

**Preparation.** Scan matching braces with the deferred-body scanner.
On selection resolve each `$identifier` and check its use. The outer
construction supplies substitutions even in nested braced code. Ignore
comments and literal contents. Keep skipped source compile-time bodies opaque.

For a list substitution, prepare the first index expression once per
reached use. `$args[i][j]` leaves `[j]` for the receiving code.
An ordinary `$table[i]` leaves the entire index for that code.

**Construction.** Snapshot substitutions when the braces execute.
A capture contributes parenthesized tokens. A name contributes
one identifier. A type, family, enum value or function contributes
its resolved identity. Preserve that identity
separately from the spelling, including a C argument's completeness
context. Copy the exact bytes of a compiler string, view or complete
literal into one escaped literal. Keep negative signs separate, print
target-width types and preserve floating bits.

- Scan a whole identifier after `$`. Only adjacency in the same
  fragment permits an identifier ending. Accept a name or a
  nonnegative integer in decimal. Preserve token boundaries through
  substitutions, including an empty one. Never splice literal contents.
- For a whole `$args` or `$Types`, store the ordered substitutions
  as one bound item, even for an empty list. Keep its spelling for
  `render()`. At insertion require a whole argument or a complete
  parameter type in a function type. Expand after parsing the
  surrounding list. Apply each pointer in `Tuple<$Types*>` to
  every entry. An empty list leaves no comma. Preserve each entry's
  origin through splices.
- Record a placeholder for a reference to the block parameter. The
  resulting fragment requires a block if its producer declares one,
  it has a placeholder or it splices a fragment requiring one. Preserve
  the producing call and relevant origins, including across copies
  and replacements. A generated `if1` cannot hide a bad substitution.
- Store immutable chunks and references to earlier fragments. Appending
  a chunk can reuse the old prefix. Traverse them in order with an
  explicit stack, so a long chain needs no repeated prefix copies or
  recursion on the host stack. Charge storage and expanded output to
  the evaluator's limits. A copy kept halfway retains its exact prefix.
- `render()` returns a fresh `std::String` even for an incomplete
  fragment. Use one ASCII space between logical tokens and none at the
  ends. Preserve adjacent operators and literal bytes. Show the
  placeholder spelling, never the caller's statements. Two separate
  `>` tokens stay separate. Rendering loses binding information.

**Actions.** Constructing `meta::local { … }` never publishes code.
An expression call returns a fragment and a standalone insertion
consumes one. Keep the direction of `#meta::module { … }` and
`#meta::module_before { … }` on the action node. Neither is an
expression. A builder may return a fragment containing actions,
including actions whose substitutions it has already performed.

**Preparation context.** Record the owner, destination, generation
site, namespace, module anchor and ordered output queues.

- For a program body, insert local code into the body. Publish module
  items only under the anchor rules below.
- For a compiler call, push a fresh context. Insert local code into
  its compiler body and reject reached module actions. Restore the
  previous context after the call.
- A type owns its member scope and module anchor. Prepare its layout
  once for the program, even when a compiler call first needs it.
  Never inject fields into the requester's block.

**`meta::for_program()`.** Return true while preparing the program,
including shared layouts, and false while preparing or executing a
compiler call. The intrinsic reads the current context. A generated
`if1` reads it at insertion. This choice never changes structural
specialization selection.

**`meta::error`.** The bootstrap diagnostic operation
`meta::error(message)` accepts one compiler-known string literal or
`std::StringView`. Its result type is `never`.

- When reached, it produces an evaluation failure with the supplied text,
  operation location, request site, and compiler call/specialization chain.
- It does not return, construct a code value, or emit a runtime call.
- Apply it during preparation of either body and during compiler
  execution. A skipped `if1` arm or unreached call has no effect.
- Do not turn this failure into candidate rejection or fallback.

See HUC1 specification section 3.6 for the source-level contract.

**Local insertion.** Use an ordered token cursor over immutable
chunks. Keep the caller block separate from the fragment.

- A direct call checks its header before execution. A saved or selected
  fragment checks its stored requirement. Require a colon and one
  braced block exactly when needed. A semicolon ends an insertion.
- At each reached block placeholder, parse a fresh statement block
  with the saved braces, aliases and positions. An unused block stays
  opaque. A compile-time body has separate braces. Preserve labels, exits
  and cleanup in each copy.
- Reject forwarding the block, including through a `meta::Code`
  argument with the block requirement. A result with that requirement
  needs a block parameter on its own header. Check nested literals,
  module actions and arguments or attached blocks of other insertions
  after splicing. Report the producing header and offending use.
- An attribute entry requires a comma-separated list and no block.
  Reject a block requirement with
  [err-generated-attributes](huc1/diagnostics.md#err-generated-attributes).
- Parse complete items before advancing. Make each new declaration
  visible to the next item.

**Module output.**

- For module-after output, finish the anchor before publishing its queue.
  The anchor of a method is its explicit or implicit `impl`. A queued
  function is its own anchor. A structure is the anchor for the compile-time
  items in its body and in its generic `impl` blocks. A module-scope action
  anchors itself.
- For module-before output, process the tokens when the site finishes,
  publish names from that source point onward, then print declarations before
  the anchor and bodies after it.
- Reject further module generation while processing before-output.
  A body queued by that code can generate module code when it runs later.

**Checking generated HUC1.** Parse the resulting stream as HUC1,
including compile-time items, families, `impl` and `specialize`.

- Keep skipped bodies opaque, run selected compiler items in order
  and enforce resource limits. Reject generated imports, foreign
  module sections and C blocks.
- Resolve generated paths canonically. Preserve the caller block's
  aliases and the original declarations in captures. Reject a capture
  hidden by a new declaration. Apply ordinary cross-file `pub` checks
  to written names. Preserve bound identities and C completeness facts.
- Enforce file ownership and foreign-namespace action restrictions.
- Reject publication from a compiler body. Pending output cannot
  supply a definition for a call.
- Late ordinary names are preparation-local; late specializations and impls
  apply prospectively, with the usual late-request checks.
- Preserve source and request order; do not promise import-order independence
  for late generation.

See [Declarations and preparation](huc1/declarations-and-preparation.md),
sections 3.4 and 4.3, for private-state let1 lifetimes.

**Origins.** Keep a span and origin chain per token. Include the
generation site, module anchor, namespace, import and builder chains,
specialization requests and receiving body. A node can have multiple spans.
Point to the offending token and add the insertion site. For a caller's
block, point directly into its source. Add final HUC0 ranges when
printing, without changing earlier offsets.

**Positions in generated text.** Follow the origin chain to the
generation site for a generated `source_file()` or `source_line()`.
Caller blocks and captured arguments keep their written positions.
An operation executed by a builder uses its own source position.
It can substitute that line number as an ordinary typed value.

**Positions in shared declarations.** A shared generated declaration has
several origins. A written position that is read through it must be the same
for all of them (HUC1 specification section 5.10).

- Only a resolved call counts. Comparing tokens and bindings for
  sharing substitutes no positions. A call in an unselected branch or
  an unrequested deferred body adds no requirement. Never open a skipped
  body to look for one (section 5.5).
- During normal preparation, record which file or line values depend on the
  declaration's insertion site, including through nested fragments.
- Check in both directions. When such a value is first needed, compare all
  origins recorded so far. When another origin joins, compare it with the
  values already needed.
- Report a difference at both sites.
- Do not run a builder twice, or prepare a deferred body, only to compare
  positions.
- The staged pair needs no such check: it is one printed call with one line.

**Limits of the interface.** The bootstrap has no public parser for
computed strings, structural syntax API or automatic fresh-name service.
A string or view can contribute quoted data only.

Keep declaration indices internal during bootstrap. A later
[reflection interface](huc1/huc1-specification.md#22-future-reflection-model)
can expose selected indices and read-only queries once the compiler
establishes which identities stay stable during preparation.

A builder can use `meta::expr` and substitute the operand without
a public AST. The inserted code follows ordinary lifetime rules.

**Inspection.** The inspection mechanism is the ordinary stage output:

```text
huc stage app/main.huc1 --out-dir build/huc0
```

Its printable translation unit is the exact input consumed by the HUC0 compiler.

## 11. Concrete HIR and MIR

Successful HUC1 output contains no numbered construct, `@`, `import1`,
compiler-only declaration, family binder, specialization request,
builder call, `$` substitution or insertion. Every local has a
concrete type. The four property queries have become boolean
literals. Counts and integer attribute arguments are literals.
Unresolved inferred parameters or results are also rejected.

### 11.1 Statements and terminators

The concrete HIR is lowered to a control-flow MIR:

```cpp
struct BasicBlock {
    std::vector<MirStatement> statements;
    MirTerminator terminator;
};
```

Representative MIR statements:

```text
StorageLive place
StorageDead place
Copy destination, source
LogicalCopy destination, source
Relocate destination, source
AddressOf destination_raw, source_inline
SlotAddress destination_usize, source_place
PointerFromAddress destination_raw, source_usize
ConstructInPlace destination, constructor, parameter_places
DropIfActive place
Drop place
Call result_destination_or_none, callee, parameter_places
```

Representative terminators:

```text
Goto
Branch
Switch
Return
Unreachable
```

`Drop` always runs. `DropIfActive` marks a point where cleanup is due and
leaves open whether it runs; it exists only before the final stage (section
11.2).

Create a block for each label just before its statement. Validate every
source `goto` using the identities of all lexical bindings at the source
and target. Reject a target with a binding absent at the jump, including
an uninitialized or shadowed local. Route the edge through the cleanup
for the bindings it leaves (section 12.3).

For each loop record its condition, first update if any, exit and
the scope boundaries for cleanup. A name on a loop can select three
destinations. `goto` targets the statement entry before initialization.
`continue` targets the first update or the condition. `break` targets
the exit. Resolve each to a direct edge with its own cleanup. No
runtime label dispatch or flag to signal an outer exit is needed.

Lower a `switch` to a single saved selector and one successor per arm.
Map all values in a case list to that arm. A final `else` supplies the
remaining successor. Without it the case set must be exhaustive. If the
backend requires a default edge, that edge is impossible for a valid
selector and contributes no path to the source join. Branch normally
completed arms to the join after their cleanup, never to the next arm.
Keep all surrounding loop targets available inside every arm.

MIR semantics are sequenced. The LLVM backend must introduce temporaries when
necessary to preserve HUC's left-to-right order.
HIR and MIR retain the full-expression cleanup boundary of each materialized
temporary (HUC0 specification section 6.5.1). A temporary or instruction that
the backend creates does not create a new HUC lifetime boundary.

### 11.2 Three stages

The MIR of one function passes through three stages. Each MIR body records its
stage, and each pass states which stage it takes and which it gives.

| Stage | Made by | What holds |
|---|---|---|
| **Built** | Lowering from HIR | Order, places, temporaries, and full-expression boundaries are explicit. A `DropIfActive` stands at every point where cleanup is due (sections 12.3 and 12.5). Nothing has decided yet whether it runs |
| **Checked** | Automatic cleanup state (section 12.1) | Direct uses, field paths, receiver obligations and pending cleanups have been checked |
| **Final** | Drop elaboration (section 12.2) | Every pending cleanup has become a skip, an ordinary or guarded drop, or a sequence of part cleanups |

The second lifetime check reads final MIR without changing it. Run
both checks in `huc check` and every build before optimization.
The backend and interpreter consume the same cleanup instructions.

### 11.3 The MIR checker

HUC0 [verifies](../src/front/mir/Verify.cpp) each function in
[all three stages](../src/front/mir/Builder.cpp) in every build.
Checking the built body catches malformed control flow before
analysis. Checking it again after analysis validates the state
information before cleanup is made explicit. The final check covers
the instructions passed to the lifetime checker and backend.
A failure is an internal compiler error (section 4.3).

It checks:

- **Structure.** Every block ends in one terminator, and every branch target
  exists.
- **Storage.** A place is used only between its `StorageLive` and its
  `StorageDead`.
- **Types.** The operands of each statement have the types that the statement
  requires, and a `Call` matches its callee's signature.
- **Stage.** Built and checked MIR have no runtime flags. In
  checked MIR the entry is reachable. Each reachable block has an
  incoming state for every place and all its successors are reachable.
  Cleanup elaboration discards unreachable blocks and relies on those
  states. Final MIR has no `DropIfActive` and no `SetActive`.
- **Cleanup, on final MIR.** On every path, a `Drop` runs only on an active
  place, and a flag agrees with the state of its place wherever it is tested.
  At every `Return`, no tracked root owes a local cleanup on that path.
  A returned marked root is active before return binding. Handover ends
  a relocatable root; the non-relocatable result stays live for the caller.
  Neither receives a local `Drop` on this exit.
  Together these mean exactly one cleanup for each value that a tracked root
  holds. A path that ends in a call with result `never`, or in `Unreachable`,
  is exempt (section 12.5).
- **Profile.** The rules of section 11.4.

Write the cleanup check apart from the elaboration pass. It must not call that
pass's code or reuse its results; it works out the place states again from the
final MIR alone. Drop elaboration is the most delicate pass, and this gives it
a second, independent reader.

Reconstruct the state of each direct part, including untouched siblings.
Check that a guarded drop tests every required ancestor and no unrelated
flag. A partial cleanup must discharge the remaining parts before
`EndParts` and cannot skip a user `drop`. Check that a borrowed receiver
is whole at return. A verifier failure is a compiler error. Proven
source lifetime violations are reported by section 12.1 instead.

### 11.4 Two profiles

MIR has two profiles:

- The **runtime profile** is what the LLVM backend takes. It is fully concrete:
  no compile-time construct, no compiler-only type or value, and no compiler
  intrinsic.
- The **evaluation profile** is what the interpreter takes. It is the same MIR,
  extended with compiler-only values (section 8.1). A compiler-only operation
  appears as a `Call` to an intrinsic that `huc1` registers with the
  interpreter, so MIR needs no statement kinds of its own for staging.

A program body requires the runtime MIR profile. A compiler body
may use the evaluation profile. The MIR checker requires the runtime
profile at the LLVM boundary.

### 11.5 Operation rules

**`Relocate`.** `Relocate` is the complete destructive-relocation operation,
not one half of an operation that requires a later `Deactivate`. It moves the
representation and ends the source lifetime, including the lifetimes of its
subobjects. It never calls source `drop`, performs source component cleanup, or
requires source fields to be cleared.

Relocating a tracked place cancels cleanup for that place and its
parts. A move through a pointer, index, union or global leaves automatic
state unchanged. The destination receives the value in either case.
A temporary holding the source address never owns a second value.

**Overlap.** `Relocate` and Advanced `LogicalCopy` require different,
non-overlapping source and destination storage. Basic `Copy` retains
read-then-store self-alias behavior.
Advanced assignment adds no address comparison. Direct self-assignment
fails the state check. The lifetime check also rejects proven reads
after destruction through a fixed pointer binding. Uncertain aliasing adds no
diagnostic or fallback.

**State changes.** `ConstructInPlace` makes the destination active once its
constructor obligations succeed. `Call` takes arguments already bound in
source order. At entry it hands fresh relocatable arguments to their
parameters together, so writes performed by a later argument remain visible.
A non-relocatable result is built in the caller's destination. A relocatable
result is handed over at return binding, before temporary and local cleanup,
even when the backend uses the same storage on both sides. `Drop` makes its
place inactive.

**Assignment.** Lower an assignment in order: the `old` operands of the full
expression, the destination place, the drop of the old destination according
to its state, and then `ConstructInPlace`, `Call`, `LogicalCopy`, or
`Relocate` into that destination.

- A source temporary for `copy make_source()` is created after the drop, and
  it survives through the copy.
- A nested copy argument runs after the drop, and a selected conditional arm
  forwards the slot.
- A tracked destination is Inactive during the build. Its ancestors
  stay Active but cannot be used as whole values.

**Manual operations.** Evaluate early operands and then the pointer.
`BeginInit` records where `init_at` ends any old lifetime without
cleanup. Keep the slot and source span in final MIR.

- For scalar destinations compute the value before `BeginInit`.
  A divergent expression never reaches the marker.
- For a plain Basic aggregate copy use `Observe`, `BeginInit` and
  `CommitCopy` in sequence. Verify the source and target match.
  The backend can implement the sequence with one overlap-safe
  transfer, without a full-sized temporary.
- For every other initializer emit `BeginInit` before building, even
  if the initializer never returns. A successful build restores the
  slot.

An Advanced `drop_at` lowers to an indirect `Drop`. For a Basic type,
keep only evaluation of the pointer. Neither intrinsic changes
automatic state, even for `&local`.

Neither operation allocates, deallocates or clears storage. Verify
lifetime evidence on final MIR before passing the body to the backend.

**Arrays and byte storage.** Array initialization builds each element in
increasing index order. Array copying does likewise; destruction goes in
reverse. `[noinit]` omits the default writes and the `init` call of a
declaration, of any type. Byte storage has no payload cleanup. Enclosing
Advanced relocation transfers payload lifetimes and unwritten bytes without
scanning them or reading empty slots. The evaluator tracks these
lifetimes for host safety; runtime MIR needs no per-payload flags. Library
length or tag state controls explicit cleanup.

## 12. Lifetime and drop elaboration

### 12.1 Place state

[Automatic cleanup state](../src/front/mir/Flow.cpp) runs on built
MIR. Track Advanced named roots, borrowed receivers, owned temporaries
and direct fields. Of the Basic bindings, only `[noinit]` locals need
state checks. Their first whole store builds the value and a fixed
binding permits that store only while Inactive.

**Places.** Resolve field paths using the root and field declarations,
including a separate level for each base. Neither a byte offset nor an
arbitrary projection instruction identifies a field. Split a path only
where a move, drop, replacement or flag write can change it independently.
Include the ancestors of each such path. Other fields follow their
parent. Stop at pointers, indices and union members.

**Joins.** Use two bits per tracked place, seen Active and seen
Inactive. Both bits mean MaybeActive. Combine incoming paths with OR
until loop and jump states settle. A parent that is absent or Inactive
contributes zero bits to its children. A MaybeActive parent carries
their facts from its Active paths. Thus a conditional move of all of
`box.inner` never makes the fields of a surviving `inner` uncertain.
Rebuilding a place resets its descendants to Active. A flag write sets
the selected state throughout that subtree without touching the object.

**Result locals.** A local marked `[result]` is tracked as every root is.
`return name;` is a use of it, and it must be `Active` there. On that exit
exclude the root from local cleanup. End a relocatable root at handover; a
non-relocatable root stays in the caller's place and must still hold a live
object after other cleanups. On other exits it has ordinary local cleanup.
A `continue` keeps the selected `for` header binding in scope. It
leaves all intervening headers, including any result local they
declare. The flow checker does not track arbitrary aliases
(HUC0 specification section 7.8).

**Uses.** Check each containing object from the outside in. A
`Select` requires an Active owner. A whole use requires every tracked
part as well. Recheck the containing paths after evaluating the
right side of a field store. Borrowed `self` starts Active, including
in an `init`, and must be whole on each return. A constructor entry
builds its field without a drop.

**Replacement.** Evaluate `old` operands first. Select the destination
once, destroy its remaining value if active and build the right side.
The destination is Inactive during the build. Direct transfers in
`self.buffer = grow(old self.buffer);` cancel the old cleanup before
the call.

**Calls.** Compare resolved paths. Reject an argument move that overlaps
a borrowed receiver or another argument's direct address in either
order. A prefix in either direction overlaps. Siblings do not. Include
nested transfers, `old` operands and the direct address forms listed
in HUC0 specification section 6.12. An address consumed by a nested
call does not itself become an argument of the outer call.

**Reporting.** Diagnose the first invalid operation after the fixed
point. Name the field path and point to the responsible move or drop.

**Control flow.** The analysis processes operations in conditions but does not
fold their results or infer relationships between them. Consider both
successors of a `Branch` and every written arm of a `Switch` possible.
Combine every incoming
`goto` edge with fallthrough at the target after removing bindings
that ended on the edge. Iterate over the full graph, including cycles
with multiple entries, until the states stop changing. Only then report
invalid uses. A `goto` contributes to the label's join. Only edges
that reach the switch exit contribute to its join. Each `break`
edge joins the selected loop's exit, bypassing all intermediate
loop joins. A call whose result type is `never` has no
successor. Unreachable code is exempt from this state check, not from ordinary
parsing, name resolution, or type checking.

**`for` loops.** Lower `for` with a loop scope, initialization, condition block,
nested body scope, ordered update blocks, and exit. Both normal body
completion and a `continue` targeting this loop reach its first update
after body cleanup, or its condition if there are no updates. Every
exit leaving this loop bypasses its updates, including a `continue`
to an outer loop. Track relocation through each update and condition
before joining the back edge.

**When it runs.** Run the check on each concrete HUC0 function, including every
specialization printed by HUC1, before runtime constant folding
removes branches. Active flags remain a cleanup mechanism: no runtime test of a
flag is added to permit a use of an Inactive or MaybeActive root. This guarantee
covers tracked state, not lifetime changes through unchecked pointer aliases.

#### Lifetime evidence in final MIR

[Check lifetime evidence](../src/front/mir/Lifetimes.cpp) independently
for each final body. Skip a body when no operation can end a lifetime or
when cleanup analysis has covered all relevant uses. Include in-place
construction and changes of union member in this decision. A method call
can use its receiver without a separate dereference.

For local storage, compare the earliest possible destination with the
latest addressed local in declaration order. A newer local cannot
outlive an older one. Follow direct fields and array elements to their
root. A temporary can end even before a fresh fixed pointer. When the
order is inconclusive, run the full check.

Follow the selected edge of a constant condition or switch using the
target's constant evaluator. Otherwise follow all outcomes. Stop at
`never`. Number the reachable blocks in reverse postorder.

Record each place's storage and value together. A constructor writes
the slot addressed by its receiver. Classify each instruction once.
Number pointers and integers that can contribute to an address. If a
value needs a load from mutable storage, index possible writes and
calls after identifying published addresses. Only then repeat value
numbering with the load information.

- Give a place an address. Give a pointer or integer stored there a
  separate value. Represent each as a constant plus a sum of unknown
  values with coefficients. Apply the target width to arithmetic.
  A narrower operation can wrap, so retain its operand and result
  types when numbering it. A saved copy keeps its original value.
- For a load, look back to the last possible change. Identify a value
  across a join only if all ways agree. Equal addresses can come from
  different union members or from a typed step and an integer. Retain
  only the common facts about the variable, array, member and layout.
  Each iteration can create a new value even for an immutable local
  read through its address. Stop using a value at its definition.
  When a changing term cancels out of the address, discard the array,
  member and layout facts that may still depend on it.
- Two byte ranges are apart if no difference permitted by the target
  address width can make them overlap. Include the address modulus
  when computing the common divisor of the unknown coefficients.
  Separately, an in-bounds typed step moves by whole elements. Retain
  field offsets within an element, starting a new level for each nested array.
  An integer conversion discards this layout evidence.
- Record when a local address becomes available to other code.
  Globals and caller storage are available from the start. This includes
  non-relocatable parameters and results built in their final storage.
  An initializer, field default or user destructor can save `&self`.
  A user destructor runs before the lifetime ends. A later call may
  restore the value. Never inspect another function body.

A `Dead` ends storage. If the depth-first tree gives any path to the
access without such an exit for that root, skip the storage check.
Otherwise walk back from the read or write to the first `Live` or
`Dead` on each path. Reject only if all paths reach `Dead`. Include
method receivers and `init_at` destinations. Point [note-ended](huc0/diagnostics.md#note-ended)
at the exit or full expression.

At a use, walk back on every incoming path until a matching lifetime
end, a possible repair or the start of the value's scope. Count only
paths on which every guard permits a guarded cleanup. Flag writes and
`[noinit]` supply no lifetime evidence. A move, destruction or
`BeginInit` can end a lifetime. Building a native union member ends
the others. A payload in byte storage has a lifetime separate from
that storage.

A finished part is usable. One store can start a scalar array or a
C object. A HUC record needs construction as a whole. For arrays of
HUC records count the maximum coverage of completed elements. Merge
overlapping known ranges. Credit a construction at an unknown index
once. A repeated construction with a changing index can cover the
array. Outside loops, before crossing a back edge, a wide join can
keep the largest coverage bound of the incoming alternatives. A bound
for a whole array proves nothing about a particular index. For records
retain all possible repairs of fields. If a walk would need more than
16 distinct histories at a block and cannot combine them, it gives up
the proof.

Index overlapping lifetime ends. An exact activation can answer a
later use in the same block until the next overlapping end. For an
unguarded use, a path in the depth-first tree from the activation or
its sole forward successor to the use also suffices. This path follows
increasing block numbers even in a loop. An uncertain match falls back
to the walk. If a walk cannot establish absence, stay silent.

Report [err-empty-slot](huc0/diagnostics.md#err-empty-slot) at the use
only when every relevant path proves the value absent. Give a cause.
Leave cleanup, flags and generated code unchanged.

#### 12.1.1 Evidence for default warnings

Run the [default warnings](huc0/diagnostics.md#default-warnings) in
the shared checker. Preserve source expressions in HIR, consult the
sequenced operations for each body, and finish the global check on the
whole translation unit. Use the selected target. These facts never
alter the required state check, inserted cleanup, flags or generated
code. Prefer a required error to a warning for the same cause.

For [warn-discarded-value](huc0/diagnostics.md#warn-discarded-value),
inspect the typed outer operation of each reachable expression
statement and `for` update. Include compiler-only bodies.

**Constant conditions.** Apply the constant test for globals (section 6)
to conditions, `switch` selectors, indices and byte offsets. Evaluate
each from its source expression so unrelated globals cannot affect the
answer. A symbolic address can decide a truth test even when its bits
are unknown for a `switch`. One operand can decide `&&` or `||` while
the other needs run time. Each MIR branch or switch names its source
expression by ID. A synthetic branch has no such ID.

**Undefined operations.** For
[warn-undefined-operation](huc0/diagnostics.md#warn-undefined-operation)
and [warn-array-bounds](huc0/diagnostics.md#warn-array-bounds) evaluate
each full expression once, in functions and in runtime initializers.
Visit both arms of a runtime condition. At a fieldwise call check the
arguments. Check each field default separately, once for all constructors.
For a local object, and for a field behind an unknown pointer, use the
offset and the bounds inside the object. The address itself stays unknown.
Collect each undefined operation by its expression ID. Report it only if
the operation can run. An unfinished Basic `=` never uses its destination.
If [warn-byte-slot](huc0/diagnostics.md#warn-byte-slot) reports the
access, give only that.

**Code that can run.** All warnings share one reachability analysis.
Follow the selected edge of a known branch or switch. Walk reachable
MIR blocks in reverse postorder so the definition of a fixed pointer binding
precedes its uses even at a label. Use the recorded start and end blocks of
each statement and the update block of each loop. A dead `goto` cannot make its
target reachable. Only a `break` leads out of an endless loop. A fact from
before the loop must still hold after each round that can finish.

Track local boolean values through stores, copies and tests. At a join
keep a value only if all incoming paths agree. Taking the address of a
flag can expose it to other writers. Drop its value for the rest of that
lifetime. Revisit loop edges until the facts settle. These facts affect
only warnings. They never make a stored value a constant initializer.

Within a full expression, visit the `old` operands first. A call that
never returns stops subsequent operands and later `for` updates. Keep
checks on operations that already ran, including cleanup before the
right side of an Advanced assignment. A Basic `=` stores last, so an
unfinished right side leaves the destination untouched.

**Check storage and addresses.**

- [warn-byte-slot](huc0/diagnostics.md#warn-byte-slot) starts from
  `u8[N]` or `c8[N]` storage. Follow fixed bindings and
  address-preserving casts. Scale each pointer step by the pointee
  size at that step, without wrapping. An integer address moves in
  bytes and wraps. The offset can stand on either side of `+`. At byte
  offset `k` in `0..N`, exactly `N - k` bytes remain. Outside that
  range the address itself violates bounds. With guaranteed base
  alignment `B` and required alignment `A`, both powers of two,
  misalignment is certain when `k % min(A, B) != 0`. If `B < A`,
  weaker alignment alone proves nothing. Report size and alignment
  separately on the same typed use.
- [warn-self-address](huc0/diagnostics.md#warn-self-address) looks
  for an init of a relocatable type storing `&self` or the address of
  a subobject into a field, global or through a pointer.
  [warn-result-alias](huc0/diagnostics.md#warn-result-alias) uses
  the actual reserved slot of a relocatable non-scalar result.
  An argument can be an independent path even when `old` saved it.
  Mere address comparison is legal.
- [warn-return-local-address](huc0/diagnostics.md#warn-return-local-address)
  follows addresses of automatic storage through parentheses, `old`,
  address-preserving casts, arithmetic, fixed bindings, either value
  arm of `?:` and the parts of an array literal or a fieldwise
  construction. Include fields and elements, owned `self` and
  `&(old x)`. Stop at indirection. `&x.data` can expose a pointer slot
  in the frame while `x.data` may designate a separate allocation.
  Borrowed `self` refers to caller storage. No inference of a view
  method's contract is needed. The two checks above follow a stored
  value or an argument the same way.

These checks share the origin of each address. Visit each file's range
of expressions in module dependency order, operands first. A fixed copy
keeps its origin across imports. An offset, tag or mask can preserve the
lifetime dependency without preserving the exact byte offset.

Converting a known null pointer to an integer gives the ordinary number
zero. An integer as wide as a pointer can hold an address. Unary `+`
keeps the address. `+`, `|` and `^` keep it when exactly one operand
holds an address, `-` when only the left one does. `&` keeps it when
the mask is a constant with bits above the low 32 or is written as
`~x`. `|` and `&` also keep it when both operands are the same address,
as in `n | n`, possibly through a fixed copy of `n`. Any other
arithmetic or bit operator gives an ordinary number.

**Check global order.** For
[warn-global-order](huc0/diagnostics.md#warn-global-order), follow
statically resolved calls from each initializer through available
bodies. Use the same address inputs as the self-link check. For
`&ring[which()]`, follow `which()` without counting the array
as a read. Visit a recursive cycle once per search and report a call
chain to a later global. A runtime branch may skip that use. Do not
require resolving indirect calls or analyzing foreign bodies.

### 12.2 Active flags

The three states of a place are one flag, its active flag
(HUC0 specification section 6.12). The analysis knows it statically. Drop
elaboration decides where it must also exist at run time.

Drop elaboration replaces `DropIfActive` in checked MIR. Skip an
Inactive place. Use the ordinary destructor for a whole value. For a
partial object, emit the remaining field cleanups in reverse order and
then the base part. Apply the rule recursively. Restore the table
pointer before a base's user `drop` runs. Reject a partial receiver
at any level requiring a user `drop`.

Use a boolean only for a MaybeActive place whose cleanup depends on
it. A `GuardedDrop` tests every enclosing guard, including its own
where needed. `EndParts` closes a split cleanup after its last part.
A whole activation also resets descendant flags. Activate a borrowed
receiver at function entry, so the flags of its parts start true. Lower
`SetActive` to flag writes only and preserve this distinction for the
lifetime check. A Basic value never needs a runtime flag.

A conditional flag belongs to one MIR storage place. It is stored separately,
as a local or guard state, never as a field of the HUC type. It therefore does
not change `sizeof(T)`, field offsets, or foreign-interface layout.

### 12.3 Cleanup edges

MIR building places a `DropIfActive` before:

- return;
- break and continue;
- a `goto` leaving bindings, including a backward edge across a
  declaration in the same block;
- a normal exit from a switch arm;
- normal scope exit;
- assignment over a live destination.

It also places temporary cleanup at every completed full-expression boundary,
including condition and individual loop-update boundaries (section 12.5).
For a `for`, body cleanup precedes updates. A `continue` to this loop
keeps its header storage. For a named exit to an outer loop, clean
up each intervening body and then its active header storage. Clean
up the selected body too. A `break` also leaves the selected header.
The condition-false edge must clean up active header storage even
when the body never ran.

For a jump, leave scopes from the inside out. Clean up the removed
bindings in reverse declaration order within each scope, testing
conditional active flags where needed. A `goto` never transfers a
result to the caller. A label on a `for` precedes its initializer,
so a jump to it from the body ends the old header binding and bypasses
the updates. A label on a declaration starts a fresh instance each
time execution reaches it.

There are no exception cleanup edges; HUC has no exception unwinding.

Explicit MIR cleanup is mandatory for the LLVM backend:

- it implements HUC destruction order independently of backend storage
  placement;
- it supports deterministic MIR dumps in compiler tests and debug builds;
- it handles HUC temporaries, abandoned initialized prefixes, and conditional
  liveness without implicit backend cleanup;
- it provides the same semantic input to future backends.

The backend may share cleanup tails through labels and branches or emit
equivalent calls directly on each exit. Static analysis removes unnecessary
flags; remaining flags belong to storage places, not nominal value layouts.

### 12.4 Special-operation elaboration

Semantic analysis classifies a structure as Basic when every field and its
base part, if any, are Basic, it declares neither `copy` nor `drop`, and it
has neither `[nocopy]` nor `[norelocate]`. Otherwise it is Advanced.

An abstract structure never supports whole-value copying, even if it is
Basic. For other types, `is_copyable` is true for a Basic type, an Advanced
structure that declares a `copy` method, with a body or as a fieldwise
copy, or an array whose element type supports copying.

A type is non-relocatable when it is marked `[norelocate]`, has a
non-relocatable field or base part, or is an array of such elements. An enum
supports default initialization exactly when it has a named zero. Other scalars
and raw pointers have defaults. A non-abstract structure needs a default
`init`. An array needs a default for its element type. `is_relocatable` is
false for non-relocatable types; `is_basic` reports the category. Both answer
for an abstract structure as for any other. The `is_copyable` and
`is_default_initializable` queries report whole-value operations: both are
false for an abstract structure. When checking a fieldwise init or a fieldwise
copy of a derived structure, check whether the base part can be initialized or
copied in place instead of consulting either whole-value query.

Generate no `copy` method. Check a fieldwise copy when the structure
completes, under HUC0 specification section 6.6: every named field supports
copying, the base part, if any, can be copied in place
(HUC0 specification section 4.10.11), and the structure is not `[nocopy]`.
A failed check is an error that names the field or the base part. Build
the body from the structure: it copies the base part, then the named fields
in order, directly into the destination fields, with no `init` and no
temporary. The declaration counts as a `copy` declaration, so it makes the
structure Advanced. It is valid beside a `drop` and in an explicitly
`[norelocate]` structure, and the promise that it carries is not checked.
In an abstract structure it only records that the part can be copied in
place. The properties need no runtime metadata and must survive HUC0
printing.

HUC1 preparation decides which declarations to add, by the conditions of
HUC1 specification section 5.15, and asks the same checks. It adds a
declaration only when the checks would pass, so an added one never fails
through a choice that HUC1 made. That includes the rule for packed
fields: compute the layout first, and leave the default init out when it
would run an `init` on an under-aligned field
(HUC0 specification section 4.9.5). An added init can still fail through
the author's own text, such as a declaration initializer that builds a
structure in an under-aligned field. Report that at the field.

Elaboration handles the operations as follows:

- same-type Basic binding becomes `Copy`, an ordinary copy of the value;
- `copy` of an Advanced structure that declares a `copy` method, with a
  body or as a fieldwise copy, becomes `LogicalCopy` into the copy
  expression's result place; a type that does not support copying,
  including a `[nocopy]` type, is an error. Direct copy assignment uses
  the destination slot after old-value destruction;
- copying `T*` copies only the observer address and permits null;
- any relocation of a non-relocatable type is an error, whatever its
  source; direct results still construct in their final place;
- binding from an Advanced value becomes one fixed representation-transfer
  `Relocate`, which ends the lifetimes of the source and its subobjects without
  clearing any bytes. Direct fields participate in automatic state. Element and
  pointer extraction leave cleanup due,
- a fresh unnamed Advanced result can be transferred directly;
  relocation from named root storage requires `mut` before its name;
- extraction through `*pointer` requires `mut T*`, not a writable pointer
  binding, and does not modify the pointer's address value;
- preserve the difference between `x.part` and `*(&x.part)`,
- `take` becomes a Basic copy, or an Advanced relocation straight into the
  actual result slot followed by default construction in the source slot;
- Advanced assignment evaluates the `old` operands of its full expression,
  drops the old destination if it is active, and then initializes its slot
  from the right side;
- `destination = copy source` drops destination, then evaluates the source
  place and runs `LogicalCopy` there. `destination = make(args)` drops
  destination, binds arguments, then receives the factory result;
- a call of a fieldwise init binds each argument in its field, and then runs
  what is left of the init on the receiver;
- `drop` destroys a whole Active Advanced place. It leaves a Basic
  value unchanged. `SetActive` updates an Advanced place and its parts
  or a mutable Basic `[noinit]` local. Other Basic writes have no effect.
- A `[noinit]` local starts Inactive. A field follows its object and
  a global gets no flag.
- a whole store to a root that is not known to be Active builds the value,
  and sets the table pointer of a virtual structure. For a Basic root whose
  state is MaybeActive it does so on every path;
- Basic assignment keeps its ordinary copy behavior, including self-aliasing;
- destruction calls user `drop`, then drops fields in reverse order, and
  then destroys the base part, if any, in the same way;
- for classification, copying, and relocation, a base part counts as a
  field; a fieldwise copy copies it first;
- `as<Base>(value)` becomes a Basic copy of the base part, or, for an
  Advanced value, destruction of the derived parts followed by `Relocate` of
  the base part; section 13.8 gives this and the handling of the table
  pointer.

`LogicalCopy` means an independent logical duplicate whose two live values
can be destroyed independently. A user `copy` method must duplicate owned
resources or
establish an explicit independent share, but it need not recursively duplicate
objects reached only through raw observers. This is a semantic contract the
unchecked compiler cannot prove.

Field fixedness affects source-level assignment, not this compiler operation.
Once an eligible source has the required writable storage permission,
`Relocate` transfers the whole representation, including its fixed fields.

Relocation leaves an empty source slot. Old bits can remain.
Cancel automatic cleanup for a tracked direct move. Keep it due
for a move through a pointer, array index or union member. An
`Inactive` direct destination can be rebuilt by assignment.
Indirect assignment of an Advanced value requires a live destination.
Use `init_at` for an empty indirect slot.

No HIR or MIR operation performs overload resolution for relocation. A
relocation helper emitted for backend convenience is compiler machinery, not
a HUC customization point. See
[Value Semantics and Special Operations](huc0/value-semantics.md).

The compiler does not repair self-pointers or other address-dependent
invariants during bitwise relocation. Such values must remain in
directly constructed fixed storage, use a suitable future stable-address
container, or use other stable-address storage. Violating that contract and
then relying on invalidated addresses is undefined behavior.

A relocation needs no separate proof that source clearing can be
omitted. The source lifetimes end even if the backend uses registers
or removes the memory copy. Preserve layout, valid LLVM memory
operations, the source lifetime boundary and exactly-once cleanup.
Padding gains no defined meaning.

### 12.5 Temporary cleanup boundaries

Track the active temporaries belonging to each full expression. At its end,
destroy the ones still active in reverse order of completed initialization.
Temporaries consumed by `Relocate` are inactive and receive no cleanup there.
Directly constructed locals, fields, parameters, and return results belong
to their destination lifetimes, not the temporary list. Basic temporaries
need no drop call, but any materialized storage must remain valid until the
specified lifetime boundary if its address can be observed.

Preserve these boundaries during lowering:

- expression statements: after evaluating the entire expression;
- local initializers: after the destination is initialized;
- conditions: save the result, clean up temporaries, then branch on the saved
  result; this applies to both outcomes and every loop-condition evaluation;
- a switch selector, after saving the value and before entering the
  chosen arm. Keep `old` operands in an arm with their full expression.
- `for` initialization: clean up helper temporaries before the first condition,
  without destroying the header binding;
- each `for` update expression: clean up before the next update or condition;
- field initializers: after the field is initialized, before the next field
  or constructor body;
- returns: bind the result, clean up return-expression temporaries, then
  clean up remaining locals and parameters before returning to the caller.

Nested expressions, call arguments, and short-circuit operands share their
caller's enclosing full-expression boundary. Do not drop a receiver
temporary immediately after its method returns, or an argument's helper
temporary when parameter binding finishes. Calls still perform their own
internal cleanup, including cleanup of by-value parameters still due for
cleanup before returning; a consumed argument is not a caller-owned temporary
anymore.

For conditional evaluation, register cleanup only on paths that initialized
the temporary. Branch-local cleanup paths or separate active flags may be
used; no flag belongs inside the nominal type. In particular, lowering `?:`
must not clean an arm's unconsumed temporaries before the enclosing expression
ends, and unevaluated operands receive no initialization or cleanup.

For `print(make_text().view())`, keep the caller's `Text` temporary active
through the `print` call, then drop it. For
`let view: View = make_text().view();`, drop that temporary after binding
`view`. Its observer does not extend the lifetime. LLVM lowering must preserve
these HUC boundaries independently of instruction scheduling and stack
allocation.

On a fatal runtime error, pending cleanup need not run.

## 13. LLVM lowering

The initial backend constructs LLVM IR directly from concrete, sequenced HUC
MIR. No generated C or C++ source sits between HUC0 and LLVM. Keep LLVM's
in-memory module behind the backend API, with textual `.ll` output for
inspection and optional `.bc` serialization. IR validity is checked with LLVM's
verifier; HUC correctness still needs semantic and execution tests. See the
[LLVM language reference](https://llvm.org/docs/LangRef.html#well-formedness)
for the IR contract and verification rules.

This chapter states in plain words what the backend conveys to LLVM.
Section 13.10 lists the LLVM name for each fact.

### 13.1 Runtime representation

**Target first.** Choose the target triple, CPU/features, and data layout
before resolving layout queries or emitting code. HUC layout calculations and
the emitted module must agree on sizes, alignment, field offsets, and pointer
widths. LLVM's
[object-code tutorial](https://llvm.org/docs/tutorial/MyFirstLanguageFrontend/LangImpl08.html)
describes the target-machine and data-layout setup used for object emission.

**One target description.** Take the triple, the CPU and features, and the
data layout from the embedded Clang's description of the target. The same
description serves the C units, whose modules are joined with HUC's (section
13.5). Do not build a second description by hand, even for a program with no
C block. In LLVM 23.1.5, the IR linker only warns when two modules disagree
about the triple or the data layout.

**The type model owns layout.** The layout record of section 6.2 is
authoritative. HUC computes its native layouts and records Clang's layouts
for foreign types and bit-fields. The initial backend uses byte storage and
offsets, rather than asking LLVM to choose an aggregate layout:

- Lower scalars to matching LLVM value types.
- Give a structure, union or array storage by size and alignment,
  for example as an aligned array of bytes. Do not build an LLVM structure type
  for a HUC structure.
- Address a field as the base address plus the field's byte offset, a
  `getelementptr` over `i8`.
- `T[N]` has the target layout of `[N x T]`, including nested arrays: element
  *i* is at the base address plus *i* times the size of `T`.
- Copy and relocate aggregates as memory, with the size from the record.

This is an initial lowering strategy, not a permanent ban on LLVM aggregate
types. A later representation may use them if its size, alignment, field
offsets, and array stride are checked against the type-model record and its
value operations preserve HUC semantics. LLVM must never silently redefine
that layout. C signatures may already need LLVM aggregate types supplied by
Clang's classification (section 13.3).

**One access helper.** Every load, store, and memory transfer that the backend
emits goes through one helper. The helper takes the place: its type, its
actual alignment, and whether it is volatile. Do not call LLVM's instruction
builder for a memory access anywhere else. A forgotten alignment on an
under-aligned packed field would otherwise be a silent wrong-code bug.

**Permissions stay in HUC.** HUC pointer types and their `mut` permissions
remain in HIR/MIR even when LLVM represents their addresses with opaque `ptr`
values. Storage is allocated with the target-required alignment; the backend
must not infer source ownership or permissions from an LLVM pointer.

**Unwritten bytes.** Emit no default writes for `[noinit]`. Byte arrays
provide backing regions for typed objects but add no payload cleanup or
runtime metadata. Aggregate copies and relocations must carry unwritten
representation without turning it into typed scalar reads or poison-dependent
behavior. Use memory transfers or equivalent lowering that preserves this
contract. Only enclosing Advanced relocation transfers payload lifetimes; a
Basic byte copy does not.

### 13.2 Operation mapping

| HUC operation | LLVM lowering responsibility |
|---|---|
| `T*` / `mut T*` | Address values; HUC checks permissions before lowering |
| `&value` | Address of the retained storage place, materializing storage when required |
| Pointer arithmetic / field access | Target-scaled address calculation with HUC bounds and layout rules |
| Pointer/integer conversion | Target-supported conversion preserving HUC's specified address round trip |
| Constant address | Emit the target relocation or equivalent data, preserving the full offset through casts and nested aggregates |
| Address of a C thread-local object | Obtain the current thread's address when the expression runs. Preserve a saved pointer instead of recomputing it at a later read |
| Address of a weak C symbol without a definition | Emit a weak reference. Never fold a test for null |
| Native union | Use shared storage at offset zero. The empty default emits no store. Transfer the representation without a runtime tag or payload scan |
| Basic binding | Scalar or aggregate copy; source remains active |
| Advanced relocation | Representation transfer without source clearing; update cleanup state only for tracked-root sources |
| `take place` | Basic read, or Advanced relocation into the immediate destination followed by default construction in the source slot. Preserve the source's cleanup state |
| Call through a plain function value | One indirect call, with the signature and convention of the function type |
| Call through a `fn [virtual]` value | Load the table pointer, load the entry at `table + value - 1`, and call it (section 13.9) |
| `copy value` | Resolved `copy` method call when required by the source type |
| `init_at(pointer, value)` | Evaluate early operands then the pointer. Place the lifetime boundary according to section 11.5. No old cleanup runs |
| `drop_at(pointer)` | Evaluate once. For Advanced types destroy without freeing storage or updating aliased flags. Dispatch only for a virtual `drop` |
| Call to a virtual method | A direct call on an exact place; otherwise load the table pointer and the table entry, then call (section 13.8) |
| `as<Base>(value)` | Copy the base part, or destroy the derived parts and then relocate the base part |
| Floating unary signs and same-type casts | Keep all bits for unary `+` and a cast to the same type. Toggle only the sign for unary `-`, including on NaNs and zeros |
| Numeric `as<T>(value)` | Keep the low bits when narrowing an integer. When widening, zero-extend an unsigned source and sign-extend a signed one. Convert floating to integer by truncating toward zero with no range check. Round a conversion to a floating type once, to the destination format (HUC0 specification section 5.5) |
| Destruction | Run the user `drop` if present, then the required field cleanups in reverse declaration order, then the base cleanup. |
| `T(arguments)` | Run the initializer on its immediate destination. Section 13.3 governs any subsequent handover |
| Array literal / Advanced array copy | Direct element initialization or copying in increasing index order |
| `drop name;` | Destroy a whole Advanced place and cancel its cleanup. Basic operands emit no code |
| `name.[active] = true;` / `name.[active] = false;` | Update the flags kept for the selected subtree |
| Array destruction | Reverse element cleanup |
| `[noinit]` | Omit the default writes and the `init` call; no startup step for a global; preserve aggregate representation-copy rules |
| `[result]` local | Non-relocatable: use the caller's place. Otherwise choose registers, frame or result storage; hand over at return before cleanup independently of placement |
| Direct-result `?:` | Branch on the condition once and forward the destination to the selected arm |
| `switch` | Branch once on the saved selector, with one target per arm. Split each arm's weight across its values. Without `else` the cases cover every valid value, so convey that no other edge is taken |
| `bit_as<T>(value)` | Evaluate once at the normal operand position. Transfer the exact bits using the target layout. Respect the actual alignment of the source and destination. No pointer alias, payload construction or numeric conversion is needed |
| `size_of`, `align_of`, `offset_of` | Target `usize` constants from the shared layout. No object access or runtime call |
| Under-aligned packed field access | Loads and stores with the field's actual alignment |
| Bit-field read or write | Load the bytes of its run of bit-fields, then shift and mask; a write keeps neighboring bits and never touches a plain field |
| `[inline]`, `[noinline]`, `[cold]` | Inline every required direct call or diagnose failure, prevent inlining where forbidden, and treat infrequent calls as a hint |
| `[likely]`, `[unlikely]`, `[unroll(N)]` | Convey branch likelihood and the requested loop unroll factor |
| `[noalias]` parameter | Apply the access restriction to memory modified during the call (HUC0 specification section 4.9.7) |
| `[callconv(gpu_kernel)]`, `[launch_bounds]` | Use the target's kernel entry convention and enforce the supported launch limits and hints (HUC0 specification section 4.9.7) |

**Switch hints.** Choose a relative weight once per arm. Divide it
evenly among the case values leading to that arm. An explicit `else`
receives its whole weight on the default edge. For example, if
`case [likely] 1, 2, 3` and `case [likely] 4` each receive weight 90,
their four edges get 30, 30, 30 and 90. Scale the weights together
before integer rounding. An implicit impossible edge has zero weight.
With no hints, the backend can omit weights altogether.

Use loads/stores or memory-transfer intrinsics only where their alignment,
overlap, and initialization requirements fit the HUC operation. Advanced
assignment's distinct-source precondition needs no implicit address check.
Do not generalize it into a no-alias promise for all function parameters or
reachable resources. Neither a raw write nor a lifetime intrinsic performs
HUC destruction or updates ownership.

Methods and lifecycle helpers become concrete functions with explicit receiver
and destination parameters where needed. Allocation and release still follow
the chosen library contract. Pointer extraction does not alter automatic
cleanup through aliases; this remains the programmer's responsibility.

### 13.3 Sequencing and calling conventions

Emit each argument expression and its parameter initialization before starting
the next argument. Hand fresh relocatable arguments over together at entry;
a later argument can still observe an earlier fresh value before that point.
A pointer-based bootstrap may use this physical sequence:

```text
evaluate first(); initialize parameter place 0
evaluate second(); initialize parameter place 1
call implementation using those initialized places
```

A call of a fieldwise init has no parameter places
(HUC0 specification section 4.6). Evaluate each argument and initialize
its field before starting the next argument. The MIR call passes only
the receiver.

```text
evaluate first(); initialize field 0 of the destination
evaluate second(); initialize field 1 of the destination
call the rest of the init on the destination
```

Keep that call in MIR for [lifetime checks](../src/front/mir/Lifetimes.cpp).
Before emitting any caller, [identify fieldwise inits](../src/huc0/CodeGen.cpp)
whose final MIR body is a single block that only activates and checks
`self` before its `return`. [Omit the direct call](../src/huc0/Abi.cpp)
in this case.
This lets the optimizer split a record into fields without first
having to eliminate a call that takes its address. A base initializer,
method table store, field initializer or zeroing still requires the call.

An `old` operand is evaluated before all of this, at the start of its full
expression (section 7).

By-value parameters belong to the callee and are cleaned up before it returns,
unless transferred onward. Caller-owned helper temporaries stay alive until
the enclosing full-expression boundary. Use the HUC0 calling convention in the
[HUC0 ABI reference](huc0/abi.md#3-huc0-calling-convention).

| Type | By value | Result |
|---|---|---|
| Non-relocatable | Address of final parameter place | Final result address; independent live aliases allowed |
| Relocatable native structure without fields, base or virtual table pointer | No machine argument | No machine result |
| Relocatable, register-eligible on this target | Register value(s) | Register value(s) |
| Other relocatable aggregates | Address of the bound value | Reserved result address |

Keep the layout, evaluation and cleanup of empty objects even when
nothing crosses the call. For the remaining relocatable aggregates,
use the target's result classification of a corresponding plain C
record for each type, then assign argument registers
([ABI section 3.1](huc0/abi.md#31-argument-classification)).
For a native union, describe all the members as a union to the
classifier, including in a nested aggregate. An array of bytes
with identical size and alignment can use different registers.
Preserve unwritten scalar bytes without evaluating them as scalars. A marked
relocatable local can live in private storage or in the result place.
An all-address bootstrap must preserve exactly the same source rules.

**Indirect native arguments.** At call entry the callee has exclusive
access to the [slot of a relocatable argument](huc0/abi.md#41-indirect-argument-storage).
Convey both the exclusive access and the full readable byte count at
definitions and calls. Bytes can still be unwritten. These guarantees
do not extend to pointees of fields, to a borrowed receiver or to a
non-relocatable value with a stable construction address.

**Indirect native results on x86-64 Linux.** Pass the destination as the
first ordinary pointer argument, before any receiver. The callee
writes the result there and returns no machine value. It need not copy
the address into a return register. A factory can therefore
finish with a jump to a compatible initializer when no cleanup or other
work remains.

Derive this convention and the storage requirements in section 13.4 from
the signature and the target layout. Use the same rule for definitions,
direct calls, calls through HUC0 function values and virtual dispatch.
The `[result]` mark is local to the body. It cannot change the signature.
Rebuild HUC0 callers and callees together when the convention changes.

**C calls and entry points.** Apply Clang's classification of every foreign
signature, including structures passed and returned by value and variadic
calls ([C integration](huc0/c-integration.md), section 5.1). The
[three-word record example](huc0/abi.md#7-c-interoperability) shows why
the same record can have different transport rules at the two boundaries.

Lower a `callconv(c)` function with the C ABI from the start, using the same
Clang classification for its incoming parameters and its result. Generate no
adapter or thunk. Give an exported function external linkage under its C name,
and any other `callconv(c)` function internal linkage (C integration sections
6.2 to 6.4).

A C function declared never to return has result `never`. Mark its
declaration and every call as non-returning. End the call's block there,
without a result or a normal cleanup or return edge. A foreign
implementation that returns violates the source contract. Independently,
foreign code must never unwind through a HUC frame.

The target C ABI determines whether to extend a narrow integer or boolean
with its sign bit or with zeros. Match parameters and results at both
declarations and calls, including HUC functions entered from C. Equal
pointer widths on Apple arm64 and x86-64 System V do not imply identical
extension rules.

**Clang classifies; HUC applies.** Clang's
[CodeGenABITypes interface](https://clang.llvm.org/doxygen/CodeGenABITypes_8h_source.html)
classifies a foreign signature. It takes Clang AST types and a code-generation
context, which the embedded Clang supplies; linking LLVM or converting HUC
types to LLVM types is not enough.

The classification is only half of the work. For each parameter and for the
result, Clang answers with a kind. The code in Clang that applies a kind
belongs to Clang's own code generator and is not a library interface. So the
HUC backend applies each kind itself, in three places: where HUC code calls a C
function or a C function pointer, at the entry of a `callconv(c)` function, and
where either one returns.

| Kind | What the backend does |
|---|---|
| Ignore | Pass nothing: a `void` result or an empty record |
| Direct | Pass the value in the LLVM type that Clang names. When that type differs from the stored form, convert through memory. When Clang marks it as flattened, pass each member as its own argument. Honor the offset, padding, and alignment that Clang gives |
| Extend | As direct, with the sign or zero extension that Clang names |
| Indirect | Provide the argument copy with the alignment and placement required by the target. For a result, supply the destination address and honor any requirement to return that address |

These four kinds cover the default C calling convention on the three
validation targets (C integration section 10). In LLVM 23.1.5, Clang uses its
other kinds on those targets only for vector calling conventions and scalable
vector types. Support these four first. Any other kind is an error that
names the target and the kind; never guess a lowering. A `callconv(c)`
signature holds only scalars and pointers, so it needs only ignore, direct,
and extend.

For a declared C function, preserve the calling requirements of Clang's
declaration (section 13.5). For a C function pointer or a `callconv(c)`
definition, derive those requirements from the signature classification.

**Unsupported kinds.** Diagnose an ABI kind that the backend does not yet
support. Do not generate a C wrapper as a fallback. That would add another
lowering path, require textual spellings for foreign types, and depend on
inlining to preserve the direct-call contract. Extend the explicit lowering
and its target tests when another kind is needed. `callconv(c)` definitions
also remain direct, with no adapter (C integration section 6.2).

### 13.4 Explicit lifetimes and cleanup

MIR determines the cleanup edges for scope exit, return, loop control,
temporary boundaries, and assignment replacement. Emit calls and branches for
those decisions. A direct move makes the tracked place `Inactive`.
An indirect move leaves any cleanup of an aliased root due.

Conditional active flags are separate compiler storage, never fields of a
nominal HUC type. Stack allocation and SSA promotion are representation choices;
neither changes the source lifetime. LLVM lifetime markers are optional
optimization information, not constructors or destructors, and may be added
only where the MIR lifetime proves them valid.

**Native result storage.** Enforce the
[caller obligations](huc0/abi.md#53-storage-for-an-indirect-result) when
selecting the destination. Convey the guaranteed alignment at the
definition and every call, including when forwarding a result. A fixed
binding alone proves neither immutable storage nor exclusive access.

For a nonempty relocatable aggregate returned indirectly, make the
following facts available to the optimizer before it analyzes the call.

- At entry the pointer is valid and non-null. The entire target layout,
  including padding, is accessible. A non-atomic read and write-back of
  the same bytes at entry cannot trap, cause a data race or produce an
  observable side effect. Unwritten fields remain uninitialized.
- The destination is reserved throughout the call (HUC0 specification
  section 6.2). Independent accesses are forbidden. A pointer derived
  from the result may still reach a helper through a global. The
  callee's own access ends at handover, before its remaining cleanup.
- No defined execution unwinds through the frame. Consequently no
  caller can depend on writes to the destination on an unwind path.
  Preserve all effects observable on normal return.

Keep the result of a Basic assignment separate wherever the right side
can observe the live destination. Use an aligned temporary for a
relocatable result if the actual field is under-aligned. The same
storage checks apply to `init_at` and forwarded destinations. Do not
infer a positive byte count from a zero-size layout.

A non-relocatable result must occupy its final place. Independent aliases
may access it once live, including during cleanup after return binding.
Only claim stronger facts if they follow independently. C interfaces
continue to follow section 13.3.

A checking build can choose distinct places for relocatable handovers, end
the source at handover, and reserve the destination until the call finishes.
Check actual lifetimes and payloads in byte arrays at handover. Address
comparison is legal and may prevent a bad access from executing: a clean
checking run is not proof that another permitted placement is safe.

**Optional storage fill.** A checking build may fill vacated private
storage with a recognizable byte pattern after its last legitimate use.
For a relocation, finish the representation transfer first. For
destruction, wait for field and base cleanup. Skip a fill if a live
destination shares the physical storage or if the write could be
observed in a defined execution, including through shared or device
storage. Restrict writes to allocated, writable bytes. A flag change
alone ends no lifetime.

The same conditions apply to an empty private result slot or fresh
`[noinit]` storage. A pattern neither builds an object nor makes
unwritten bytes readable. It can look like a valid value, and a stale
store can overwrite it. Use separate lifetime records to diagnose the
actual operation. The evaluator already has those records.

### 13.5 Names, translation units, and artifacts

One HUC translation unit normally produces one final LLVM module. Clang
compiles each module's C unit into its own intermediate LLVM module, and the
LLVM linker joins them with HUC's module in four steps: request the symbols
that HUC code uses, protect internal symbols, link, and restore internal
linkage ([C integration](huc0/c-integration.md), section 7.2).

**Finish C code generation last.** Keep each C unit's code generator open
while HUC code is lowered. Asking Clang for a symbol is also what makes Clang
emit the body of a `static inline` function that only HUC code calls. Once
the code generator is told that the unit has ended (`HandleTranslationUnit`),
it generates no more code for that unit. So HUC's consumer holds that call
back. The parse itself ended much earlier, with Clang's semantic end-of-unit
step and the fact record (section 6.5); the code generator's end is not a
boundary for source visibility. The emission order is fixed: check and lower
all HUC code, asking Clang for each C symbol as it is used; then finish every
C unit; then join the modules in the four steps.

**One definition per symbol.** An importer's C unit reads the imported
module's declarations from a module file, and Clang would emit that module's
external definitions again (C integration sections 2.2 and 7.2). HUC's
consumer stands in front of the code generator, so it holds them back. It
does not pass on an imported definition that would emit an external symbol,
nor the completion of such a tentative definition. In LLVM 23.1.5, these
reach a consumer through `HandleInterestingDecl` and
`CompleteTentativeDefinition`. Classify emission with Clang's semantic
linkage, accounting for the dialect, attributes, and all redeclarations;
`FunctionDecl::isInlined()` alone is not the test.

In particular, C23 `extern inline` can require an external definition. It
stays in the owner's unit just like an ordinary external function. Clang's
`isInlineDefinitionExternallyVisible()` distinguishes this case under C inline
rules, including redeclarations. Internal `static` definitions keep their
per-unit copies. An optimization-only inline body may be retained with
`available_externally` linkage, or omitted, but must not emit another external
definition or become a private replacement for that symbol. A non-inlined
call still needs C's external definition. The importer then refers to the
owner's symbol; inlining is not required for correctness.

**Shared target settings.** Use Clang's target defaults for HUC functions
in the same program, including processor selection and enabled instruction
sets. Apply HUC's own requirements on top of those defaults. Incompatible
settings can prevent inlining across the C boundary. Each target defines
which combinations are compatible.

```text
build/llvm/app/main.ll
build/llvm/app/main.bc       # optional
build/llvm/app/main.huc.map
build/obj/app/main.o         # platform object extension may differ
```

Source imports are already flattened or processed; namespaces do not create
separate object files. Deterministic symbols distinguish modules, overloads,
methods, and generated helpers. Forward declarations are LLVM declarations,
not generated C headers. `pub` controls HUC name lookup, not linkage: only
the entry point and functions exported to C need symbols visible outside the
program, so other HUC definitions may use internal linkage.

Emit the hosted entry-point adapter with the selected target's C ABI. It calls
the configured root module's HUC `fn main() -> i32`. Runtime libraries and
startup objects are selected and linked explicitly for the target.

### 13.6 Diagnostics and source mapping

The HUC frontend diagnoses source-language errors before backend emission.
Verifier failures in generated IR are compiler bugs, not user type errors;
report them through the internal-error path of section 4.3.
Keep HUC1/HUC0 origin sidecars alongside LLVM instruction origins and debug
locations. Linker and foreign-symbol diagnostics should name the corresponding
HUC declaration where possible. Preserve original and generated source buffers;
LLVM output must not renumber earlier HUC locations.

**Diagnostics from LLVM.** LLVM reports some C errors only while it generates
code, such as an inline-assembly operand that does not fit its constraint
(section 6.6). Two things need work:

- *Failing.* Without a handler, LLVM 23.1.5 prints such a message and goes on
  (`LLVMContext::diagnose`). Install a diagnostic handler on the LLVM context.
  An error that it receives fails the compilation as an ordinary diagnostic.
  It is never just text printed beside a build that succeeds.
- *The position.* Clang marks inline assembly, and calls to functions with an
  `error` or `warning` attribute, with `!srcloc` metadata. Each value is a
  position in the source manager of one C unit and means nothing in another.
  Clang's own backend consumer decodes it, but HUC runs the backend itself, on
  a module that joins several C units. So when HUC takes a C unit's LLVM
  module from Clang, it replaces every `!srcloc` value by an index into a
  table of its own, which holds the C unit and the position. LLVM hands the
  value back unchanged with the message, and inlining copies it with the
  call. The handler then finds the C block and line.

In a test, the same failing function run through LLVM without Clang's consumer
gave "at line 34" for an error on line 2: the raw value, not a line.

### 13.7 Optimization boundary

No LLVM optimization may change defined HUC behavior. In particular:

- preserve unsigned wrapping; add overflow assertions only when justified;
- preserve pointer/address semantics for supported targets;
- use strict floating-point lowering by default, with no contraction or
  reassociation and the fixed default environment described below;
- do not read empty raw storage as initialized values;
- do not invent alias, memory-effect, or lifetime guarantees;
- retain every observable cleanup and evaluation-order effect.

Derive each optimization from a source guarantee or a separate proof.

| Source guarantee | What the optimizer can use |
|---|---|
| Signed overflow is undefined for addition, subtraction and multiplication | The corresponding operation at its HUC width cannot overflow in a defined execution |
| Unsigned arithmetic wraps | Exclude wrapping only with a separate range proof |
| Object bounds constrain indexing and pointer offsets | Each defined step stays in its storage region, including its permitted end. The target index type must represent each byte displacement |
| Access through incompatible types is restricted | Preserve compatible accesses and the byte-access exceptions for `u8` and `c8` |

Arithmetic introduced by the compiler needs its own proof. A pointer
cast alone establishes no object bounds. Resource ownership alone
establishes no exclusive access to the resource. Preserve every defined
HUC execution when translating facts into the backend's representation.

For the fixed default floating-point environment, use ordinary `fadd`, `fmul`,
and related operations without fast-math flags. Explicitly disable contraction
and reassociation in backend configuration. Constrained intrinsics are not
required by this contract; reconsider them if HUC later supports dynamic
rounding or observable floating-point exception behavior. Foreign calls must
restore HUC's required environment before returning to HUC arithmetic.

Initially support only targets that meet the strict contract. For an initial
32-bit x86 floating-point backend, require SSE2 or reject the target; do not
silently use x87 excess precision or switch to relaxed math. Test each supported
target's rounding, subnormal handling, and non-contraction behavior.

**Optimization levels on x86-64 Linux.** Apply the following policy to
automatic transformations. Every level preserves the same evaluation,
cleanup and floating-point rules.

| Level | Policy |
|---|---|
| `-O0` | Use the unoptimized pipeline. Perform required lowering, including mandatory inlining. |
| `-O1` | Favor compact code. Disable automatic loop vectorization, straight-line vectorization, loop unrolling and loop interleaving. |
| `-O2` and `-O3` | Enable argument promotion, loop vectorization and superword-level parallelism (SLP) for independent straight-line operations. Let the optimizer choose profitable transformations. |

For private functions whose callers can all be rewritten, argument
promotion can replace an incoming address with the fields read by
the callee. Run it before function simplification so redundant stores,
loads and forwarded returns can disappear. A `[noinline]` call can
still benefit. Preserve externally callable and escaping signatures.

These settings do not prohibit vector instructions for record copies.
A source `[unroll(N)]` remains a hint. Verify the policy on
[a variable-length loop](../tests/execute/vectorization.huc0) and
[R4's fixed-size computation](../tests/abi/costs/results.huc0). Inspect
the generated code and verify the values, including overlapping buffers
where the program permits them.

Verify IR before optimization and verify optimized output in tests. Run the
same defined programs at unoptimized and optimized settings. LLVM verification
alone cannot establish these source-level guarantees.

### 13.8 Dispatch tables and the table pointer

HUC0 specification section 4.10 gives the rules. A plain structure needs
nothing here: its base part is laid out as a first field, and every operation
on it is a direct one.

**Layout.** The type model lays out a base part as a first field, at offset 0
(section 6.2). A structure marked `[virtual]` gets one table pointer before
its first field. Its derived structures share it and add none, so in a
virtual hierarchy the pointer is always at offset 0. `size_of` and `align_of`
include it.

**Tables.** Each virtual structure has one read-only table. The compiler
generates it, and code cannot name it.

- The table holds one entry for each virtual method, in declaration order,
  with the base's entries first. A derived structure's table starts as a copy
  of its base's table, with the overridden entries replaced.
- A virtual `drop` has an entry like any other virtual method. It points to a
  function that destroys the whole object. A derived structure replaces it
  with its own whole-object cleanup.
- An abstract method's entry points to an implementation-provided handler
  for a [fatal runtime error](huc0/huc0-specification.md#65-destruction-order).
  The handler reports the error and terminates the process without
  looking up any source-level function.
- A table is complete when its structure body has been checked. An `impl`
  never changes it.
- Emit each table once, as a private constant of the translation unit.

**Dispatch.** HIR records, for each call to a virtual method, whether its
receiver place is exact (HUC0 specification section 4.10.5).

- A call on an exact place is a direct call.
- A call on an inexact place loads the table pointer from the object, loads
  the entry, and calls it with the object's address. The receiver needs no
  adjustment.
- A call that names its structure, such as `self.Base::method()` or
  `pointer->Base::method()`, binds to that structure's version while the
  call is checked. Emit a direct call, with no load from the table
  (HUC0 specification section 4.10.5).
- A dispatched call may become a direct call when the dynamic type is proven.
  That changes no behavior.

**Storing the table pointer.**

- Each `init` of a virtual structure stores its table's address after its
  base entry and before its own fields.
- Each destruction step stores it before that structure's `drop` body.
- A fieldwise copy stores it after its base part is copied and before its
  own fields are.
- The optimizer removes most of these stores.

**Whole-value operations on a base part.** These rules cover an inexact
place, including one written as `*as<mut Base*>(&object)`
(HUC0 specification section 4.10.7). Exact places need none
of them.

- A read, a Basic copy, or a relocation out gives the result the table
  pointer of its own structure. A Basic copy may skip the pointer, or copy
  all bytes and then store it, as long as no user code sees the wrong table.
  An Advanced `copy` still calls the `copy` method.
- An assignment and an Advanced `take` keep the object's table pointer. Load
  it before the old value is cleaned up, and store it back when the replacement
  is complete. When the object's structure is known, as for `*as<mut
  Account*>(&savings)`, store that structure's table directly. A Basic
  assignment can simply skip the pointer.
- `init_at` never reads an old table pointer. It builds exactly its
  pointee type.

**`drop_at`.** It is a dispatched call only for a `[base]` structure with
a virtual `drop`. Otherwise it is a direct call, and no code at all for a
Basic structure.

**Value conversion.** `as<Base>(value)` on an Advanced value runs the
destruction steps of the derived structures, the most derived first, and
stops before the target base. It then relocates the base part, and in a
virtual hierarchy it stores the base's table address. A tracked Advanced
source root becomes Inactive (section 12.1). In an Advanced replacement,
keep the conversion in the build step of `Replace`, after destination
cleanup, unless an explicit `old` operand evaluates it early. For a Basic
value, copy only the base part, set its table address if virtual and leave
the source live.

**The evaluator.** Each compile-time structure value carries its dynamic
type, including while `init` and `drop` run, and virtual calls use it. The
undefined cases are diagnostics there (HUC1 specification section 5.11).
If dispatch reaches an abstract slot, report
[err-eval-panic](huc1/diagnostics.md#err-eval-panic) at the call and
stop evaluation. Never invoke the runtime termination handler in the
compiler process.

**HUC1.** A generic structure's base clause is kept as an opaque span and
resolved when a specialization is prepared (section 5.5). The printer writes
base clauses, attributes, base entries, calls that name their structure, and
`as` casts unchanged.

**The pointer cast.** `as<P>(pointer)` emits no code. The root checks look
through it wherever they look through `&` (HUC0 specification section 6.12).
They do not follow a saved pointer.

Nothing here needs run-time type information or a new linker feature.

### 13.9 Function values

HUC0 specification section 4.11 defines two kinds of function type. They
lower differently, and neither needs a tag or a generated forwarding
function.

**The type.** The canonical type key is the kind (plain or virtual), the
calling convention, the parameter list, and the result type. Parameter
names, `mut` on the name, and source attributes such as `[noalias]` are not part
of it.

**Plain values.**

- A plain value is a code address. Null is the null address.
- A non-virtual method value uses the method's existing entry point, with
  the receiver first. No adapter is needed.
- An indirect call takes its signature and its convention from the function
  type. A result destination is passed as for a direct call.
- A `callconv(c)` call through a value uses Clang's lowering of the
  signature, as a direct C call does.
- A function whose code address is used is emitted even if it has no direct
  calls. An `inline` function that is used as a value also gets a body of
  its own.
- Raw pointers of every type lower to one pointer type. So two function
  types that differ only in pointers lower to one signature, and a call
  through the other type needs no extra code
  (HUC0 specification section 4.11.12). This is a promise to keep: the
  backend must pass all raw pointers alike. In a test with Clang, a function
  that takes a `Window*` and a call through a type that takes a byte pointer
  both had the LLVM signature `void (ptr)`.

**Virtual method names.** Resolve a name by the place where it stands
(HUC0 specification section 4.11.6): to the selected implementation's
existing entry point where a plain value is asked for, including in
`ptr_as`, and to its slot everywhere else. `as<F>` emits no code: its
operand is resolved as for a destination of type `F`. Naming an abstract
slot does not require a method body.

**Slot values.**

- A `[virtual]` function value is the byte offset of the method's entry in
  the table, plus one. So null is zero, as for a pointer, and the default of
  a slot is a zero fill, like every other scalar default. On x86-64, C++
  stores a pointer to a virtual member function in the same way, but in a
  full word.
- The value is stored in 32 bits, with the size and alignment of a `u32`,
  and it must be below 2^31. The compiler knows every offset when it lays
  out a table. A table with an entry beyond that limit is a compile-time
  error, so nothing is checked at run time. With eight-byte entries the
  limit allows over 268 million methods.
- A call loads the table pointer, widens the value to the width of an
  address, loads the entry at `table + value - 1`, and calls it, with no
  null check. Mark the widening as never negative (`zext nneg` in LLVM),
  which the limit makes true.

In tests with Clang 20 at `-O2`, against a full-word slot with the plain
offset:

| Cost in instructions | x86-64 | AArch64 | RISC-V 64 |
|---|---|---|---|
| The `- 1` of the encoding, for each call | 0 | 1 | 0 |
| A 32-bit slot that is loaded from memory | 0 | 0 | 0 |
| A 32-bit slot that arrives in a register | 1 | 0 | 0 |

Storing the plain offset would save the AArch64 instruction, but zero would
then name the first method and could not be null.

**Targets with no indirect calls.** A target that cannot call through an
address rejects a call through a function value with a diagnostic.

**HUC1.** The HUC1 specification says how function values act as compiler
values and how they are printed (HUC1 specification section 5.12).

### 13.10 LLVM names

Sections 13.2 to 13.7 state each fact in plain words. Keep the
corresponding LLVM names in this table and review them when the pinned
version changes. The
[ABI comparison study](huc0/abi-comparison.md#33-constructing-the-three-target-models)
is an exception. It records the exact names used in each experiment so
readers can reproduce the measurements with the original toolchain.
The [LLVM language reference](https://llvm.org/docs/LangRef.html)
defines the attributes and the metadata.

| Fact or source construct | Name in LLVM 23.1.5 |
|---|---|
| String literal storage | Emit a private constant with a significant address. [`unnamed_addr`](https://llvm.org/docs/LangRef.html#global-variables) permits duplication, which can change pointer comparisons. |
| Address of an imported C thread-local object | [`llvm.threadlocal.address`](https://llvm.org/docs/LangRef.html#llvm-threadlocal-address-intrinsic) on the thread-local symbol at runtime, before applying field or element offsets |
| Weak C symbol without a definition | Linkage [`extern_weak`](https://llvm.org/docs/LangRef.html#linkage-types) |
| `[inline]` | Function attribute `alwaysinline` |
| `[noinline]` | Function attribute `noinline` |
| `[cold]` | Function attribute `cold` |
| `[likely]`, `[unlikely]` | Branch weights in `!prof` metadata |
| `switch` | The `switch` instruction. List the default edge's weight first, then the shares of the arm weights in case-value order (section 13.2). Without `else` the default block ends in `unreachable` |
| `[unroll(N)]` | Loop metadata `llvm.loop.unroll.count` |
| `[noalias]` parameter | Parameter attribute `noalias` |
| Native indirect argument of relocatable type | Apply [`noalias`](https://llvm.org/docs/LangRef.html#parameter-attributes) to the slot address and `dereferenceable(N)` for a slot of `N > 0` bytes |
| `[callconv(gpu_kernel)]` | Calling convention `ptx_kernel` on NVPTX, `amdgpu_kernel` on AMDGPU |
| `[launch_bounds(N, M, K)]` on NVPTX | Function attributes `"nvvm.maxntid"="N"`, `"nvvm.minctasm"="M"` and `"nvvm.maxclusterrank"="K"`. Omit an attribute whose value is 0 or left out |
| `[launch_bounds(N, M, K)]` on AMDGPU | Function attribute `"amdgpu-flat-work-group-size"="1,N"` |
| Sign or zero extension of a narrow C integer or boolean | `signext`, `zeroext` |
| Indirect C argument that Clang marks by-value | `byval`, with Clang's type and alignment |
| C result written through an address | `sret`, with Clang's type and alignment |
| Function that never returns | `noreturn` on the declaration and on each call. `unreachable` ends the call's block |
| Native result address: guaranteed alignment | `align` |
| Native result address: valid, non-null, with `N` accessible bytes at entry | `nonnull`, `dereferenceable(N)` |
| Native result address: safe read and write-back at entry | `writable` |
| Native result address: reserved destination | `noalias` |
| Native result address: no dependence on writes along an unwind path | `dead_on_unwind` |
| A result-derived pointer may reach a helper | Use `captures(none)` only with an independent proof that the result address is never captured |
| Signed overflow is undefined | `nsw` on `add`, `sub` and `mul` |
| Unsigned arithmetic wraps | No `nuw` without a range proof |
| `bit_as<T>(value)` | For equal-width scalar representations use the value directly or use `bitcast`. For arrays preserve the target byte sequence, for example by copying into correctly aligned result storage. An aggregate is not an LLVM `bitcast` operand |
| Integer `as<T>(value)` | `trunc`, `zext` and `sext`. Narrowing is defined for every input. Put `nuw` or `nsw` on `trunc` only with an independent proof for each flag. Use `nneg` on `zext` only with a range proof |
| Floating unary signs and same-type casts | Use `fneg` for unary `-`. Subtraction from zero can change the result for signed zero and NaNs. Reuse the operand for unary `+` and a same-type floating cast |
| Numeric `as<T>(value)` involving a floating type | `fptosi`, `fptoui`, `sitofp`, `uitofp`, `fptrunc` and `fpext`. Use `nneg` on `uitofp` only with a range proof. An out-of-range `fptosi` or `fptoui` result is poison. The language leaves that conversion undefined, so no runtime check is needed |
| Indexing and pointer offsets stay within the storage region | `inbounds` on `getelementptr` for each single scaled step on x86-64 Linux |
| Access through incompatible types is restricted | Type-based alias metadata, `!tbaa`. This is a later optimization |
| Clang's target defaults on a HUC function | `addDefaultFunctionDefinitionAttributes` of Clang's CodeGenABITypes interface. It sets `target-cpu` and `target-features` |
| C function definition at `-O0` (section 4.2) | Clang adds `optnone` by default. Exceptions include functions marked `always_inline` or `minsize` |
| Optimization-level policy | `PipelineTuningOptions` fields `LoopVectorization`, `SLPVectorization`, `LoopUnrolling` and `LoopInterleaving` |

Every indirect native result carries `align`. The four rows after it
apply to a nonempty relocatable result only (section 13.4).

An [index](../src/huc0/Emit.cpp) and the pointer offsets `p + i`,
`i + p` and `p - i` use the same [element address calculation](../src/huc0/Arithmetic.cpp).
This includes `p += i` and `p -= i`. The
[array](huc0/huc0-specification.md#474-indexing-and-addresses) and
[pointer](huc0/huc0-specification.md#53-pointer-operations) rules keep
the base and result of each step in the same storage region, including
its permitted end. The region can include
[slots without live values](huc0/huc0-specification.md#675-byte-arrays-as-object-storage).

On x86-64 Linux each such byte displacement fits in a signed 64-bit
index. Extend the integer according to its signedness before negating
it for subtraction. Emit one
[`getelementptr inbounds`](https://llvm.org/docs/LangRef.html#getelementptr-instruction)
per step without a runtime check. A [step back from the end](../tests/execute/index-bounds.huc0)
can be valid, so these rules alone do not justify `nuw`. Subtracting
two pointers gives an element count. Arithmetic on addresses converted
to `usize` follows the unsigned integer rules.

For `trunc`, `nuw` requires the discarded bits to be zero and `nsw`
requires them to match the retained sign bit. Violating either promise
makes the result poison. For `as<u8>(x)` with `x: u32`, the types alone
justify neither flag. If the only use is a `select` that takes the
truncated result when `x <= 127` and zero otherwise, both flags are
safe. With `x <= 255` alone, only `nuw` follows. The initial backend
sets neither flag itself, because LLVM's optimizer adds them where
it can prove them.

The GPU rows record the names for later. No backend implements GPU
kernels yet. LLVM's NVPTX backend emits the cluster limit only from
`sm_90` on.

## 14. Other backends and C++ interoperability

Alternative emitters can later consume the same HIR/MIR without rebuilding HUC's
staging or ownership analysis. They are not required for the LLVM-first plan. C
ABI adapters can connect to C++ code; direct C++ bindings need explicit rules
for foreign types, lifetimes, allocation, and exceptions. LLVM IR is not itself
a C++ interoperability solution. [C integration](huc0/c-integration.md) embeds
Clang for C code only; it does not make C or C++ a HUC backend.

## 15. Driver and build pipeline

### 15.1 Commands

```text
huc lower <root.huc0> --out-dir <llvm-dir>
huc stage <root.huc1> --out-dir <huc0-dir>
huc build <root.huc1> --out-dir <build-dir>
```

`stage` produces HUC0; `lower` checks HUC0 and emits LLVM IR. The root
may open any namespace; imported files may reopen only their own. Imports and
file privacy are checked normally. There is no flattened input flag. `build`
writes staged source and lowers it, then emits and links
objects. It never hands a private HUC1 AST to the runtime backend. Repeated
shared HUC frontend failures on unchanged staged input are internal errors;
C code-generation and toolchain failures keep their ordinary diagnostics
(section 6.6).

The request fields of section 4.2 that these commands do not show yet, such as
C include paths, C definitions, the dependency record, and the optimization
level, get options whose spellings are still open (C integration section 11).

`stage` also writes the dependency record for the program's C blocks, and
`lower` takes it as an explicit input (C integration section 8).

### 15.2 LLVM and target toolchain

Link the compiler against a pinned, supported LLVM build and the matching Clang
libraries. Record its version,
enabled targets, selected target triple, CPU/features, data layout, optimization
settings, and runtime/linker configuration. Use LLVM's target code generator
for object emission. Discover or configure a target-compatible linker and
sysroot/startup libraries separately.

The Clang and LLVM interfaces that this document names were checked against
LLVM 23.1.5. Check them again whenever the pinned version changes, because
Clang's C++ interfaces are not stable across releases.

**Licensing.** HUC's own code remains [MIT-licensed](../LICENSE).
The [pinned LLVM license](../third_party/llvm-project/llvm/LICENSE.TXT)
is Apache 2.0 with LLVM exceptions. Check file-specific notices for
third-party code. When redistributing LLVM sources or libraries, include
the applicable licenses and notices and identify modified files as
required by [section 4](https://www.apache.org/licenses/LICENSE-2.0).
The compilation exception covers portions embedded in object code
by compilation. It does not generally exempt redistribution of LLVM
libraries or tools.

**The C configuration.** Build Clang's configuration for a C unit with Clang's
own driver logic (`createInvocation` in LLVM 23.1.5). Give it a command line
that names the target, the C settings, the optimization level, and HUC's fixed
choices such as `-std=c23`. Do not fill in a `CompilerInvocation` by hand. The
driver adds what the platform expects and what a hand-written list forgets:
the system include directories, the level of position-independent code, and
the Microsoft extensions that it turns on by default for Windows targets with
Microsoft's headers (C integration section 2).

The dependency record holds the result, and lowering compares it with its own
(C integration section 8). Compare what the C frontend can see: the text of
the predefined macros, the target options, the header search paths, and every
language option that Clang does not mark as benign. Take the options from
Clang's own tables, which classify each one, not from a list written for HUC.
The optimization level reaches the C frontend only through predefined macros.
So levels 1 to 3 compare equal, and level 0 differs from them.

**Clang's own headers.** Ship the builtin headers of the pinned Clang, such as
`stddef.h` and `stdarg.h`, with the compiler. Always pass their directory to
Clang as its resource directory. Never search for the copies of another
installed Clang or GCC: they belong to another compiler version.

**What the record lists.** Record every file that Clang reads for a C unit,
through preprocessor callbacks: headers, files named by `#embed`
(`EmbedDirective`), and the builtin headers. Record every file test too, with
its answer, including "not found" (`HasInclude` and `HasEmbed`). A test whose
answer changes can change the C code although no listed file changed.

An optional bootstrap alternative is to write textual `.ll` and invoke a pinned
LLVM tool such as `llc` for object emission. This still lowers directly to LLVM;
it does not restore the C-source backend or delegate C ABI classification. It
requires correct IR syntax, types, SSA names, escaping, and verification. Keep
the LLVM C++ API as the planned interface: it already supports printing `.ll`
for golden tests. Use the external-tool alternative only if it simplifies the
initial dependency setup, behind the same backend boundary.

There is no `--cc` selection for compiling generated HUC C source, because no
such source is emitted. A Clang or platform compiler driver may still be used
to invoke the linker or build foreign sources; that is a separate toolchain
role. Unsupported target/ABI combinations must produce explicit diagnostics.

### 15.3 Build artifacts

```text
build/
  huc0/          flattened staged source and origin/dependency sidecars
  llvm/          textual IR, optional bitcode, maps, and debug information
  obj/           target object files
  bin/           linked output
```

Generated HUC0 and LLVM IR remain inspectable artifacts. Compiler-build
metadata such as `compile_commands.json` is separate from these user-program
outputs. Normal builds remove generated artifacts only through an explicit
build-system operation.

## 16. Compilation records and reproducibility

### 16.1 No caching

Do not implement frontend, staging, evaluation-result, preparation, or
build-artifact caches. Do not classify functions by whether their results can
be reused. Each build processes its sources and produces its artifacts afresh,
including the flattened HUC0 file before invoking the public HUC0 compiler.
The textual boundary remains mandatory. Rebuild every C unit from the recorded
inputs on each compilation as well (C integration section 8).

Each compiler call prepares a compiler body and runs it with the
call's arguments, including repeated identical calls and recursion.
Repeat its compile-time work and permitted compiler-state changes. Discard
the frame after cleanup, retaining returned values and origins.
Intrinsics operate directly in the active context. Ordinary parameter
values become available when execution starts.

Keep per-translation declarations, canonical types, recursion states
and program publication records. Prepare each required program body
once. Retain its origins and module output. Publish at the specified
anchors (section 10). Repeated program references reuse the definition.
A compiler call never satisfies a later program request.

A builder runs on every call. A `let1` may keep a fragment. Every
insertion, including a later compile-time loop iteration, performs its own work.
Use the comparison in section 9.2 for generated declarations. Running
the program never replays preparation.

Source/dependency hashes may still support reproducibility, stable identities,
and diagnostic records; they do not enable result reuse or become ambient-state
inputs to name mangling. No record carries evaluation results between builds.

**When to revisit module caching.** Defer saving individual HUC modules
between builds and precompiling common C headers for reuse across modules
or builds. Revisit either only when slow compilation disrupts the edit-build
cycle of a large HUC project. For a typical edit, check how much work goes
into rebuilding unchanged modules or reparsing the same headers before
choosing what to reuse.

### 16.2 Interface files

A future HUC0 interface format may contain:

- runtime signatures;
- type layouts where ABI-visible;
- definition and dependency fingerprints.

Separately compiled packages come after 0.1. Their required rules, including
isolated completed module states, saved generic bodies, reuse of a dependency's
existing copies, and definition fingerprints, are set in the
[compilation model](huc1/compilation-model.md), section 13.
HUC1 package metadata preserves shared logical object IDs, aliases, and lifetime
records for each module's state. Saved and source imports merge identically.

HUC1 family records and future compiler-reflection metadata must not be
passed to HUC0 semantic analysis. Until interface
serialization is stable, lower whole HUC0 programs without promising a stable
generated ABI.

### 16.3 Reproducibility

Canonical serialization sorts maps by stable IDs, normalizes paths relative to
the project root where possible, and excludes allocator addresses. Generated
symbol hashes must be identical across processes for identical inputs.

## 17. Testing strategy

### 17.1 Unit tests

- tokenization, including `&`, `<`, `>`, `@`, and numbered keywords;
- angle-binder declaration lookahead, zero-binder primaries, full and partial
  patterns, and bodies immediately after complete declaration headers;
- pattern forms: `mut`-sensitive pointers, pointer chains, family
  applications, array suffixes, repeated binders, and family binders, with
  strict-subset ranking and late-specialization errors;
- `let1 mut` assignment order within its module, preparation-time reads fixed
  into prepared bodies versus current-value reads in executing compiler code, a
  separate function-local `let1` per preparation, and `let1` redefinition
  errors;
- isolated state: imported objects may be changed by direct writes, pointers,
  methods, and compiler calls without changing saved dependencies or siblings;
- ordered imports: later complete values win, including unchanged values;
  unrelated names and independently allocated objects remain distinct;
- aliases and object merging: direct and pointer reads agree, entire structures
  and allocation blocks are selected, inactive/deallocated entries win too,
  and merging neither replays initializers nor calls copy methods or drop;
- staging contexts: compiler calls inherit the caller's current compiler state;
  program definitions and canonical types use the defining module's state;
  delayed insertions preserve the appropriate context without changing
  mangling;
- read-only fallback: a type-file specialization can read its completed
  module's missing object and supporting memory; active lifetime records take
  priority, unavailable states diagnose, and direct/aliased writes diagnose;
- late views: each preparation starts fresh, compiler calls share its writes,
  nested retained definitions do not, and saved counters cannot allocate
  globally unique names across preparations;
- teardown per state: cleanup runs once per live value in a private view,
  including inherited objects; it cannot alter any other saved state;
- fixed module names: a declaration that a deferred body generates into its
  finished module is usable by that preparation and by preparations that
  share it, but naming it from another file, or from a later evaluation,
  diagnoses in either import order. Use `meta::for_program()` for a
  compiler body that can run independently.
- list deduction from an operand sequence, a tuple or a function
  type, with empty lists, defaults, conflicting lengths, late context
  and fully supplied lists. Reject an extra operand instead of
  extending a supplied list. Compare forwarded and direct keys for
  `join(args)`, `Row<Types>` and lists of pointers. Check
  names at zero and eleven entries and a second transfer through an
  indexed parameter's printed name.
- specialization placement: family-file and type-file specializations, the
  left-to-right condition including nested arguments, alias and built-in
  types giving no ownership, and the end-of-file clash check with and without
  a specialization for the overlap;
- specialization source context: a specialization written in a type's file
  uses that file's imports and private helpers, and a module action there
  is rejected;
- rejection of parenthesized generic binders, removed suffix-2 spellings,
  declaration-level `if1` conditions, and mixed generic-family/ordinary-overload
  names;
- `in` accepted as an ordinary identifier;
- valid and invalid numeric separator positions in all supported bases;
- name-first declarations, `mut` on the name and in the type, and generic `let`
  headers;
- optional trailing commas in nonempty single/multiline lists, and rejection
  of a comma in an empty list;
- required control-flow braces, `else if`, and three-part `for`/`for1` headers;
- empty and expression initializers, loop-local `let`/`let1` initializers,
  optional conditions, and ordered update lists with optional trailing commas;
- rejection of multiple initializer declarations, initializer expression lists,
  condition/update declarations, and comma operators outside update lists;
- rejection of old `T&`, type-first declarations, and range-based loop headers;
- Pratt precedence and ambiguous angle postfixes;
- the stop at the first error, in the lexer, the parser and each later pass;
- prefix `&` versus binary `&` and `&&`, including postfix field/index binding;
- pointer chains, alias-expanded chains, and typed pointer-slot addresses;
- typed `&` addresses and explicit pointer/integer casts, each evaluating its
  operand once without transferring a pointee;
- addresses of value and pointer slots, including fixed bindings;
- invalid non-place address operands and pointer/`usize` cast type checking;
- Inactive/MaybeActive root address rejection even inside integer casts;
- canonical type interning;
- array type interning, mixed pointer suffixes, literal HUC0 counts and
  compiler-expression HUC1 counts, layout overflow, recursive layout
  diagnostics, and target queries;
- array literals in contextual and inferred positions, nested literals,
  deduction and overload ranking, no decay, and copying uncopyable elements;
- contextual numeric literals, exact literal-only arithmetic beyond every
  type, `~` in each type, signed minima, typed overflow, independent shift
  amounts, mixed-sign comparisons, and fit diagnostics;
- `usize` and `isize` as names of the target's fixed-width types, in pointers,
  function types, C signatures, init choices and duplicate inits;
- fieldwise inits and their long forms, parameter matching and its errors,
  an argument that is built in its field, `mut` before a parameter as an
  error, a parameter of a non-relocatable type, `field = expression`
  entries, and `[noinit]` placement and unwritten reads;
- raw-pointer copying, including null, with no source changes or pointee
  cleanup;
- HUC1 raw-pointer inference for `auto`, concrete output types, and
  permission-dropping conversions;
- rejection of incompatible pointer types and added pointee `mut`;

- unqualified intrinsic resolution, with no former-spelling compatibility
  aliases;
- the four source-position intrinsics: the line of the name token, the
  logical file name, equal results for both pairs in HUC0, and rejection of
  arguments, address-taking, assignment, and use as a literal token;
- lifetime-intrinsic arity, writable-pointer inference, initializer checking,
  result types, and rejection of first-class or overloaded uses;
- overload ranking;
- C-linkage signature acceptance and rejection;
- availability during preparation and execution;
- specialization keys;
- evaluator arithmetic and resource limits;
- deferred-body delimiter scanning;
- insertion points for `#` in program and compiler bodies;
- tracked roots and nested fields versus manual and indexed storage,
- acceptance of writable direct field/element sources, with rejection of
  fixed fields and read-only Advanced pointer sources;
- `take` source-place checks and Advanced default-constructor selection;
- drop-state analysis and relocation-state diagnostics for both `Inactive`
  and `MaybeActive` uses, covering branches, short-circuit operators, `?:`,
  loops, later arguments of the same call, and receiver or `&` arguments
  of a call that relocates the same root, as in `f(&x, x)` and
  `f(x, (old &x))`.

Compile-only assignment tests must reject a tracked root that is used in the
right side of its own Advanced assignment: `x = x`, `x = copy x`,
`x = Text(x.size())`, `x = wrap(x)`, and `x = make_replacement(&x)`. They
must accept the same lines with `old` before the part that uses `x`. For a
fixed pointer binding reject a proven read of the destroyed value. Unknown
aliasing alone cannot justify rejection. Repeat with warnings disabled.
A tracked source relocated into an indirect
destination becomes Inactive. Preserve errors for already
Inactive/MaybeActive sources, incompatible types, missing `copy` support,
fixed sources, and containing-root relocations such as
`packet.field = make_field(packet)`. Reject an `old` inside the operand of
another `old`, and `old` before a `void` operand. Reject `old` with no
opening parenthesis before it, as in `x = old e;`, and beside another
argument, as in `f(old a, b)`. Accept one trailing comma, as in
`f(old a,)`. Accept `&(old x)`. Reject a marker inside either value arm
for every type, as in `f(c ? (old A(1)) : (old A(2)))`. Accept
`f(old c ? A(1) : A(2))` even for non-relocatable `A` passed by value.
Reject a marked non-relocatable argument of a fieldwise init, also for
a new object. For a fieldwise `init` with a `u8` parameter and a `u32`
field, accept `Counter(old 200)`
and reject `Counter(old 300)`: `old` does not change the type of a
literal. In `f(a().read(), (old b().read()))` with a `read` that borrows
its receiver, check that the temporary of `b()` is destroyed after that of
`a()`.

Do not run undefined-behavior cases expecting a particular crash or output.

Use the [diagnostic cases](implementation-plan.md#diagnostic-cases)
to check that only proven lifetime violations outside the direct state
rules are rejected. Verify that a direct field tracked as `Inactive` accepts
assignment and its untouched siblings are destroyed exactly once.

Ordinary lowering tests should use possibly aliasing parameters to check the
absence of an implicit comparison or fallback; optimizers need not preserve
a particular instruction sequence after establishing undefined behavior.
The evaluator keeps its general invalid-access checks to protect the compiler
host, without adding special assignment alias analysis or runtime guarantees.

### 17.2 Golden tests

Store input plus expected:

- diagnostics, as codes with their locations and named arguments (section
  4.3); a small set of rendering tests also fixes exact message text;
- printable flattened HUC0 with namespace sections;
- concrete HIR;
- MIR;
- unoptimized LLVM IR and selected optimized IR.

LLVM IR goldens require deterministic symbols and local numbering for the
pinned toolchain; normalize only documented nonsemantic toolchain metadata.

Relocation goldens must show whole-value `Relocate`, including for nested
Advanced aggregates, with no recursive source-field transfers or null stores.
Replacement goldens must show the `old` operands, the destination cleanup,
and the initialization in that order, with no implicit alias comparison. Check
nested copies that run after the cleanup, selected conditional arms that
forward their result slot, array literals that drop in reverse and then finish
each element in turn, an argument bound early by `old`, an `old` operand
that waits in its hidden local, and the active flags for `x = wrap(old x)`.
Address-taking goldens include
`&place` for pointer slots and `ptr_as<usize>(&place)` for integer conversion.
The latter must reuse the ordinary address calculation and its permission and
activation checks. Pointer-extraction goldens must evaluate the source address
once, create a live destination, and emit no source clearing, alias-driven
flag updates, or runtime ownership lookup. Inlining must preserve the source
cleanup mode. Temporary-lifetime goldens must distinguish full-expression
cleanup from parameter and local cleanup. Check that condition results and
return values are retained before cleanup and that generated helper statements
do not end HUC temporary lifetimes early. Manual-storage goldens must show
pointer-before-initializer sequencing, direct construction at the supplied
address, and complete manual destruction without deallocation. Verify that
direct Advanced sources become Inactive but aliased destination roots keep their
existing tracked state. Byte-storage goldens must show aligned LLVM backing
arrays, omitted writes for `[noinit]`, no implicit payload destruction, and no
per-element flags. Test payload transfer inside a relocated container, typed
pointer arithmetic through unused capacity, and address casts without
uninitialized byte reads. Check both `init_at` orders in final MIR.
Keep `old` operands first. No old drop runs and no pointer result
is produced.

### 17.3 Execute tests

Use [the standalone assignment example](huc0/examples/assignment-order.huc0)
for initial sequencing and placement checks; it returns a nonzero code on
failure. Run it without optimization and with optimization, retaining its
`noinline` boundaries. It contains no executed self-aliasing violations.

Compile and run small programs that record:

- argument evaluation and by-value parameter-binding order;
- direct-construction `&self` addresses for locals and suitably aligned
  fields, and across calls for non-relocatable parameters and results;
- temporary receivers staying live through an outer observing call, followed
  by reverse-order temporary destruction;
- cleanup after discarded results, declaration initializers, condition
  evaluations on both outcomes, `for` initializers and each update, and field
  initializers;
- loop-local binding visibility, left-to-right updates and body cleanup
  before updates on normal completion and a `continue` to that loop;
- nested exits from an ordinary body or a switch arm, checking the
  selected loop, skipped updates, header cleanup and the distinct
  targets of `goto rows;`, `break rows;` and `continue rows;`;
- header cleanup after a false first condition, `break`, and `return`, with
  updates skipped by the latter two and no cleanup of relocated header values;
- short-circuit and conditional expressions creating and destroying only
  the temporaries on evaluated paths, at the enclosing expression boundary;
- return-result binding before temporary, local, and parameter cleanup;
- by-value parameter cleanup before call return, without double cleanup of
  the transferred source at the caller's full-expression boundary;
- destructive-relocation and copy-method counts;
- copying fixed and writable raw pointers without modifying the source;
- relocation of nested Advanced aggregates with cleanup only through the live
  destination;
- extraction from manually managed slots followed by initialized-range
  updates, including a pop-style return with exactly one destination cleanup;
- extraction through a fixed `mut T*` binding without changing its address;
- Basic pointee copying and explicit pointee copying leaving sources active;
- direct local-field, pointer-field, nested-field, and indexed extraction
  followed by reconstruction or removal from a container's live range;
- Basic `take` from fixed scalars, pointers, structures without `T()`,
  bit-fields, and under-aligned fields, with no source changes;
- Advanced `take` through locals, fields, pointers, and indexing, with one
  source evaluation, in-slot `T()`, and unchanged automatic source cleanup;
- `destination = take source` order: the old destination is destroyed, the
  source moves in, and the source is then refilled. Unoptimized MIR for
  `*p = take *q` has one relocation, no other `T`, and no branch on the two
  addresses. An Advanced `x = take x` on a local is a compile-fail test.
  An overlapping `*p = take *q` compiles and is not run. Discarded `take`
  results are destroyed at the full-expression boundary;
- function values (section 13.9): plain and `[virtual]` values in locals,
  parameters, results, fields, array elements, and globals; method values;
  a virtual method name in each place of HUC0 specification section 4.11.6;
  calls through a type that differs only in pointers, on each supported
  target; and the required errors;
- `init_at` from Basic, Advanced, explicit-copy, constructor, and function
  result initializers, with each operand evaluated once and no hidden copy;
- construct/extract/reconstruct/destruct cycles, final constructor addresses,
  manual reverse field cleanup, and reuse of the allocation afterward;
- unchanged root cleanup state when either intrinsic operates through an alias;

- Basic self-assignment and explicit library guards for equal slots;
- destroy-first constructor, factory, and copy order at `-O0` without
  inlining. Through nested factories and written copy methods, check value
  and cleanup for relocatable results and
  address identity for non-relocatable ones;
- `old` before an input and before a whole right side, and explicit
  temporary preparation for intentional self-copying;
- fieldwise copies: base and field order, direct field copies, a
  declaration beside a `drop`, the errors for `[nocopy]` and for a field
  or a base part that cannot be copied, and no copy of an Advanced
  structure that declares none; the cases of implementation
  [plan section 13.8](implementation-plan.md#138-fieldwise-inits-and-copies),
  including what HUC1 adds and prints;
- `[norelocate]`: rejection of every relocation source, propagation through
  fields and arrays but not pointers, and final addresses for
  constructors, factories, `copy`, array literals, by-value arguments, and
  conditional temporaries;
- `drop` on direct field paths, cleanup at the statement, conditional
  flags, reinitialization and Basic no-ops. Reject pointers to indirect
  storage as targets of `drop *p;`, fixed bindings and inactive Advanced
  operands.
- `[noinit]` and the active flag: the cases of implementation
  [plan section 13.9](implementation-plan.md#139-noinit-and-the-active-flag),
  including a local built on some paths only, a fixed local assigned once,
  `SetActive` in both directions with no code for a Basic root, and fields
  and globals with no store and no startup step;
- the result local: the cases of implementation
  [plan section 13.10](implementation-plan.md#1310-the-result-local),
  including stable addresses for non-relocatable results, separate-object
  checks for relocatable handovers, and
  independent versus result-derived access;
- `is_relocatable`, `is_copyable`, and `is_default_initializable` answers for
  scalars, pointers, arrays, methods and inits that are written or that
  HUC1 added, `[nocopy]`, and `[norelocate]`; `if1`-guarded members in
  generic types; and rejection of a query about a structure whose body is
  still being processed;
- destruction order;
- early-return cleanup;
- conditional relocation;
- `if1` branch removal;
- `for1` unrolling, initialization/condition/update order, loop-local `let1`,
  omitted clauses, zero-iteration body skipping, and rejection of
  runtime-dependent clauses;
- ordinary compiler-executed `for` loops using plain `let` header storage,
  including inside selected module/type bodies;
- forced `@` evaluation;
- ordinary `fn` calls from compiler code with structures, methods, pointers,
  raw storage, floats, nested calls, local mutation, bounded recursion and
  direct `@` entry. Compare results where both bodies specify the same
  answer. For arithmetic NaNs check the evaluator's canonical bits
  and the runtime result's NaN classification separately;
- target-width integer arithmetic, unsigned wrapping, strict IEEE floating
  point, and diagnostics for signed overflow, integer division by zero,
  invalid shifts, invalid floating-to-integer conversions and every
  compile-time memory error;
- rejection of reached foreign calls, runtime-storage access, pointer-to-integer
  conversion, ordering of unrelated pointers, and `let1 mut` names in
  non-generic functions, while `u8` and `c8` objects remain ordinary values;
- a function-local `let1 mut` assigned while its compiler call executes, alive
  until the call finishes;
- unsupported operations skipped by ordinary branches versus reached operations,
  while both branches still receive normal syntax/type checks;
- repeated compiler calls executing again, observing permitted compiler-state
  changes, with no automatic result or private-preparation reuse;
- `meta::error` in both kinds of body, computed messages in compiler
  helpers, correct call/request origins, and no error from untaken compiler
  branches;
- explicit errors in selected bodies not falling back to another specialization;
- Omit generic functions used only in compiler calls. Check that later
  program uses request their definitions and dependencies. Keep
  ordinary user definitions and omit unused library definitions.
- parsed generation at local, type-body, and forward module insertion points;
- Test local insertions in program and compiler bodies. Reject module
  actions reached in a compiler body. Run the compiler call first and
  verify that a later program request still publishes its declarations.
- once-per-owner program publication, distinct emissions/iterations preserved,
  identical generated declarations inserted once, and other duplicates
  diagnosed, including a second identical generated `let1`, whose
  initializer must not run;
- `meta::for_program()` for nested calls, saved fragments and type queries;
- Leave unused angle-header bodies opaque and check requested ones.
  Prepare uncalled non-generic user functions and check placement of
  their module output at the declared anchors.
- zero-binder helpers called with and without `<>`, deduced/defaulted calls, and
  explicit `<><T>` full specializations versus `<U: auto><U*>` partial ones;
- deferred helpers used by the program after a compiler call.
  Reject a compiler-only operation left in the program.
- a container built through `meta::allocate` across several compiler calls
  in a `let1 mut`, with leaks diagnosed at the end of a top-level evaluation
  and of the translation unit;
- direct compiler API calls, `let` working locals and `let1`
  storage. Ban special builder forms in fields, containers, pointer
  types and family arguments, including through aliases.
- `#counter_decl();` inserting returned code at the `#`, versus
  `let x: i32 = @answer();` keeping `answer`'s own inserted local private, and
  `@` inserting nothing in any position;
- rejection of standalone `@` statements whose type is neither `void` nor
  `never` (with a `#` hint for `meta::Code`), acceptance of
  `@meta::error(...)`, and rejection of `@` in a body reading its
  parameters or locals;
- fresh compiler bodies on every call, independent of
  ordinary argument values, with preparation effects executed each time;
- one program definition per specialization, despite repeated runtime
  references, and explicitly stored code values inserted at every `#` use;
- generic code builders selecting partial/full specializations, and `#` in a
  type body inserting members into that type rather than its requester;
- nested `main -> A -> B` requests preparing `A` and `B` at file end.
  A compiler call in a later function still cannot use module
  output from `A` until the queue reaches it.
- imports processed once in depth-first order, alias restoration, canonical
  namespace sections, and imported generics accepting caller-defined types;
- Make `meta` available in every HUC1 context. Check imports of `std`
  through aliases, re-exports and compiler-only access. Keep the library's
  C inputs private. Verify that HUC0 reserves neither module root.
- one leading import block per file, duplicate-import diagnostics across
  forms and aliases, `as _`, `pub import` chains, invisible loaded modules,
  private declarations, `main` without `pub`, and private types passed as
  angle arguments;
- Check canonical paths and cross-file `pub` rules. Preserve bound
  private declarations, C contexts and aliases in the caller's block.
- Distinguish target bits and live union members in specialization
  keys. Ignore padding. Reject stored data pointers even in members outside
  their lifetimes. Accept pointer types as type arguments.
- ordinary and flattened root files using the same `lower` rules; preprocessing
  confined to C blocks and their headers, even when a macro matches a HUC name;
- Test missing, repeated and skipped block substitutions. Check a fresh
  block at each reached use, including independent saved insertions.
  Reject bad attachments and block forwarding through any number of
  splices. Verify exits and cleanup in every copy.
- Compose incomplete fragments and empty substitutions. Preserve token
  boundaries, nested names, quoted bytes and embedded zeros.
- Render a long chain and a copy saved halfway through construction.
- immutable source locations, mixed-origin syntax nodes, explicit forward
  declarations, and rejection of retroactive semantic changes;
- Keep `fn` value calls separate from `fn1` capture. Test literals,
  globals, calls without program inputs, exact pointer permissions,
  ordinary local snapshots and unchanged forwarding. An explicit `@`
  in a capture runs during preparation. Never retry a failed call.
- Check the spelling, substitution and stable declaration of a
  captured operand. Capture must not run it or register cleanup.
  Reject hidden locals, premature inspection and invalid queries.
- Check `@std::check(false)` at preparation and `#std::check(false)`
  only when reached. Preserve the spelling and both source positions.
- Retain family bindings across namespaces. Unused fragments request no program
  body. Check the final declarations in HUC0 independently.
- Reject methods on a captured object in the builder. Allow them in
  generated code when the receiving object supports them.
- Keep fragments past their builder's return. Resolve generated names
  at insertion and preserve captures and substituted bindings.
- generated one-time bindings, repeated insertion with repeated side effects,
  and normal Advanced temporary ownership and destruction;
- HUC1 preparation of generated staging syntax and independent HUC0
  rejection if such syntax is supplied directly;
- acceptance of every successful flattened translation unit by the standalone
  HUC0 compiler;
- inheritance, starting with
  [the standalone example](huc0/examples/inheritance.huc0): virtual calls
  through base pointers over two and three levels, direct calls on exact
  places, `self.Base::method()` and `pointer->Base::method()`, the base
  entry, construction and destruction order with
  virtual calls from `init` and `drop`, slicing reads and assignments through
  a base pointer and through `as<mut Base*>(&object)`, `take` on a base
  part, `as<Base>(value)` for Basic and
  Advanced values, and `drop_at` with and without a virtual `drop`.

Tests verify relocated values through the live destination, not by reading
empty source fields or requiring their old bytes to remain intact.

### 17.4 ABI and cost assertions

Compare HUC's size, alignment, and field-offset calculations with independently
declared C records, and its scalar sizes and alignments with LLVM's data layout.
The initial backend addresses fields by byte offset (section 13.1). A later
LLVM aggregate representation must be checked against the same layout record.
Test the supported foreign ABI with independently compiled
C fixtures; those fixtures are tests, not a HUC backend. The validation plan in
C integration section 10 lists the cases and targets. Active-state flags must
not change a nominal value's layout.

For every supported target, test arguments and results in both directions (HUC
calling C and C calling HUC), including `bool`, signed/unsigned 8- and 16-bit
integers, pointers, and `f32`/`f64`. Use negative signed values and values with
their highest bit set to expose extension mistakes. Build caller and callee
separately and test unoptimized and optimized configurations so inlining cannot
hide a mismatched boundary. Cover the hosted entry-point adapter too.

Inspect optimized assembly for representative Basic copies, Advanced
transfers, observations, and cleanup paths. Assembly shape is a regression
aid rather than a language guarantee; a transfer may be optimized away.

Inheritance must cost nothing that the program did not ask for (section
13.8). Assert it on unoptimized IR:

- a plain hierarchy has the sizes and offsets of the same fields in nested
  structures, no table, and no indirect call;
- a virtual structure has one table pointer at offset 0, and its derived
  structures add none;
- a virtual call on a named object, a field, an array element, or a pointer
  to a leaf is a direct call;
- `drop_at` through a base pointer is a direct call, or no code for a
  Basic structure, unless the structure has a virtual `drop`.

### 17.5 Differential backend tests

Verify and run generated LLVM IR at unoptimized and optimized settings, on
each supported target. Compare results with HUC semantic tests and evaluator
results where compiler execution is defined. When another emitter exists,
run the same MIR through both as well. No backend or interpreter becomes an
oracle for undefined HUC behavior.

The evaluator and backend share semantic analysis and MIR, so agreement alone
does not prove correctness. Retain independently specified expected results,
observable cleanup counters, and the C ABI fixtures above. Include strict
floating-point cases that distinguish separate operations from fused or
reassociated ones, and valid boundary cases for flagged integer/pointer IR.

Build the C++20 compiler itself with ASan and UBSan to test its implementation.
Sanitizing generated HUC programs is separate: ASan needs the LLVM pass, IR
annotations, and target runtime; UBSan-style checks need HUC instrumentation
before optimization exploits undefined operations. Clang's
`-fsanitize=undefined` on already-generated IR does not supply its missing
source-level checks.
Record generated-program sanitizer support separately from compiler build flags.

### 17.6 Tests that check the compiler against itself

These tests need no hand-written expected output. Each one compares two
results that must agree. A difference is an internal error (section 4.3).

- **Scanner and lexer.** For any body that lexes without error, the
  deferred-body scanner finds the same closing brace as the lexer (section
  5.5).
- **Parser and grammar.** Sentences generated from the EBNF grammars parse
  without a syntax error. In the other direction, a recognizer built from the
  EBNF accepts every file that the parser accepts, for syntax alone.
- **Print and parse.** For every HUC0 test file, compare the two
  trees after accounting for redundant grouping. Check operator
  structure and scope effects. Printing again must give identical text.
- **Staged output.** With unchanged inputs and the same supported subset, the
  shared HUC0 frontend accepts every successful HUC1 output. In the comparison
  mode of section 6.6, the two checked forms also agree. Separate tests keep
  C code-generation and toolchain failures as ordinary diagnostics.
- **C facts.** For each test module with several C blocks, the recorded C
  facts as of block *k* agree with a probe compiled after blocks 1 to *k*
  (section 6.5). Include tentative arrays, later completions, typedefs,
  aliases used below a completion, and deferred uses. Test end-of-unit facts
  and imported facts separately, without changing historical entries.
- **Completeness contexts.** Forward HUC and foreign type arguments through
  nested generics. Check dependent members and type queries without adding
  free-function candidates from the caller. A reused body must still reject
  an incomplete foreign view when it requires completion; pointer-only use
  remains valid. Compare direct and forwarded requests and printed HUC0.
- **C settings.** Stage and lower with a header conditional on `__OPTIMIZE__`.
  Staging at level 2 and lowering at level 3 must give the same declarations.
  Staging at level 0 and lowering at level 2 must fail, and so must a
  conflicting explicit C setting. Neither may silently reparse with different
  declarations.
- **C positions.** A C block's `__LINE__` and `__FILE__` have the same values
  at staging and at lowering (section 6.5).
- **Source positions.** Staging a program twice, and in two different
  folders, gives identical output. Check that moving a body defined in the
  structure to an `impl` preserves the source pair and that `staged_line()`
  names the actual printed line. In the comparison mode of section 6.6, the
  staged pair counts as runtime code, not as a constant to compare (section
  6.2).
- **MIR.** The MIR checker runs after every stage of every function in the
  test suite (section 11.3).
- **Cleanup, in the interpreter.** A test runner executes `main` of a HUC0
  test program in the interpreter, which already tracks which objects are live
  (section 8.2). In this mode, a double drop, a read of a root tracked as
  `Inactive`, or a tracked local whose type requires drop and that is still
  active when its frame ends, is an internal error. The test programs call no C
  function, because the interpreter runs no foreign code, and they contain no
  unchecked lifetime violation. So any such report is a compiler bug. This
  tests drop placement before LLVM is involved. The same programs then run
  through LLVM, unoptimized and optimized, and the results must agree (section
  17.5).

## 18. Implementation dependencies

### HUC0 to LLVM

The working path is the [file walkthrough](#1-following-a-value-through-huc0).
The test suite exercises each boundary independently. Keep parsing,
checking, the C bridge, lifetime analysis and native compilation
usable without HUC1. See [the HUC0 workstream](implementation-plan.md#10-huc0-to-llvm-workstream)
for the acceptance cases.

### HUC1 to HUC0

HUC1 needs the frontend and final MIR for the functions it
runs in the compiler. It also builds MIR to check every body
it keeps in the program before printing (section 6.6).
Use the existing HUC0 compiler to test the printed output.
The dependencies suggest this order.

1. Index modules and file import blocks, including `import1` and
   `pub import`. Check visibility and `pub`. Keep deferred bodies opaque.
   Pass through unstaged code, add structure inits and `copy`, flatten
   namespaces and map source origins.
2. Implement the deterministic interpreter with resource and effect
   limits, isolated module states and ordered merging.
3. Parse selected bodies and support `if1` chains, bounded compile-time loops,
   three-part `for1` and insertion in modules, types, functions and blocks.
4. Select primary, partial and full specializations of `struct`, `fn`
   and `let`. Implement list expansion, angle patterns, deduction,
   recursion states, owning-file placement and the end-of-file
   clash check.
5. Add `@`, `fn1`, ordinary captures and the bundled library. Complete
   the string types for name and fragment operations. Implement token
   substitutions, caller blocks, both module actions and source origins.
   Include compiler calls, `meta::for_program()` and diagnostics.

Reserve `meta` and `std` during HUC1 indexing. Tools show the versioned
compiler interface and bundled library source. Resolve both without
searching user paths. Only `meta` is implicitly in scope. Keep host
pointers and implementation handles private.

The staging subset is complete when every accepted numbered/compiler-only
construct is removed and flattened output is deterministic, readable, and
checked with the shared HUC0 frontend. A first staging milestone may stop
there. End-to-end completion additionally requires that output to compile and
run through the public LLVM backend without a compatibility mode.

Reflection and structured generation may be designed before either compiler
is complete. They need explicit specifications and support entries; the first
release is not obliged to implement them. No fixed milestone number reserves
or excludes them.

## 19. Integration checks and the first HUC1 milestone

**Clang integration.** The C bridge is part of the compiler.
Exercise it through the [library tests](../tests/clang/Integration.cpp),
[import tests](../tests/clang/Imports.cpp) and [code generation tests](../tests/unit/CodeGen.cpp)
whenever the pinned toolchain changes. Preserve these cases.

1. one C unit parsed once, each C block as its own file in memory, with the
   record of section 6.5 taken from the consumer callbacks: a question about a
   structure's size answered differently before and after its definition;
   `int values[];` in one block and `int values[4];` in a later one accepted;
   a declaration split over two blocks rejected; the end-of-unit completion of
   a tentative array seen by an importer but absent from the block entries;
2. several module files that HUC built, loaded into one C unit, with a header
   that two of them include merged into one set of declarations (C integration
   sections 2.2 and 3.2);
3. a `static inline` function that only HUC code calls: requested from Clang
   after the parse has ended, emitted, and still called correctly after the C
   unit's module is joined with a HUC module by the four steps of section
   13.5;
4. a few signatures classified by Clang and applied by hand for the four kinds
   of section 13.3;
5. an importer that emits no external definition of the module it imports: a
   function, an initialized global, a tentative definition, and an externally
   defining inline function each stay defined once after the modules are
   joined (section 13.5); test `extern inline` and an inline body whose
   redeclaration requires external emission, including calls and function
   addresses at `-O0` and `-O2`;
6. an inline-assembly error that LLVM raises on the joined module, reported as
   an error at its C block and line (section 13.6);
7. a HUC function and a C helper with matching target settings, with the
   helper inlined into the HUC function (section 13.5).

**First HUC1 milestone.** Start with one scalar function invoked
once by `@` and once by the program. Include a branch, a hosted
entry point and a C call in the program. Keep a separately written
expected answer. Agreement between the two calls alone cannot
catch a bug in shared MIR.

Compare the printed program with a reviewed HUC0 example. Compile
it with `huc build` and run it at `-O0` and `-O2`. Then exercise
a pointer parameter, a constructor, a move and a `drop`. Verify
argument order and cleanup on each exit. The
[implementation plan](implementation-plan.md#12-first-huc1-milestone)
separates this milestone from the full language design.

## 20. Architectural invariants

The following should be enforced in code review and tests:

1. No HUC staging rule is delegated to LLVM or a foreign compiler.
2. No ownership decision is inferred from LLVM storage or pointer types.
3. HIR records Copy, Relocate, Observe, and LogicalCopy explicitly.
4. MIR given to the LLVM backend is final, has passed the MIR checker, and is
   fully concrete: it contains no compile-time construct and no compiler-only
   value (sections 11.2 to 11.4).
5. Compile-time evaluation has no ambient untracked host effects. Writes change
   only the current compiler state; a saved dependency state remains unchanged,
   and the types enforce that (section 8.6).
6. HUC1 produces written flattened HUC0; HUC0 never consumes a private HUC1
   AST or HIR.
7. Local insertion works in program and compiler bodies. Only preparation
   of the program may publish module items at the stated anchor. No
   publication changes earlier lookup.
8. Backend output preserves HUC left-to-right argument evaluation and
   by-value parameter initialization.
9. Source inactivity and cleanup state do not add fields to nominal value types.
10. No checked use of a root whose tracked state is `Inactive` or
    `MaybeActive` is accepted; this diagnostic is never optional. Lifetime
    changes through raw-pointer aliases remain outside that guarantee.
11. Diagnostics retain original/generated spans and origin chains across both
    compilers.
12. Alternative backends can consume MIR without recreating semantic analysis.
13. A partial implementation reports its subset and does not claim full
    specification conformance merely because its end-to-end pipeline works.
14. The parser and the checker are each written once and shared by both
    compilers. The checker reads forward and never looks ahead. It adds
    no function to a structure: only HUC1 preparation adds declarations,
    and the printer writes each one into the HUC0 text.
15. The type model owns every layout. Backend representations preserve it;
    byte-offset access is the initial strategy, not a permanent restriction
    on LLVM type construction.
16. A `c::` name is resolved once, at its use. Whether a C type is complete is
    asked by each operation in its applicable completeness context, never as
    of now. A supplied type's view survives generic forwarding and is checked
    even when a prepared body is reused.
17. A repeated shared HUC frontend failure on unchanged staged output is an
    internal error. C code-generation, unsupported-feature, and toolchain
    failures are not automatically compiler bugs.
18. HUC's LLVM module and every C unit's module share one target description,
    taken from Clang. An external C definition is emitted by one C unit only.
19. HUC1 folds every `source_file()` and `source_line()` call before it
    prints. It never folds or renames `staged_file()` and `staged_line()`.
20. Inheritance adds no cost by itself. A plain hierarchy lowers with no
    table, no table pointer, and no indirect call. A call on an exact place
    is direct, and `drop_at` goes through a table only for a structure
    with a virtual `drop`.
