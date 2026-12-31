# HUC Documentation

**HUC0** runs today on x86-64 Linux. It has a [standalone specification](huc0/huc0-specification.md) and a
compiler that lowers to LLVM. **HUC1** is the planned language for writing
generics, running compiler calls and building code. Its output will be HUC0.

| I want to… | Start here |
|---|---|
| Build and run a program | [Setup](building.md#build-from-source), [first example](../README.md#who-closes-the-file) and [driver options](building.md#compile-a-program) |
| Predict which values get destroyed | [Cleanup state and lifetime](huc0/value-semantics.md#cleanup-state-and-lifetime) and [direct and indirect moves](huc0/huc0-specification.md#64-bitwise-relocation-of-advanced-values) |
| Use a C header | [C integration](huc0/c-integration.md) and [a working example](huc0/examples/c-declaration-order.huc0) |
| Read a generic declaration | [Binders and angle arguments](huc1/huc1-specification.md#12-uniform-generic-families) and [list expansion](huc1/huc1-specification.md#forwarding-arguments) |
| Follow a compiler call or builder | [Source levels and preparation](huc1/huc1-specification.md#11-source-levels-and-preparation) and [worked examples](huc1/use-cases-and-examples.md#6-program-calls-and-compiler-calls) |
| Work on the compiler | [A value through MIR](compiler-architecture.md#1-following-a-value-through-huc0), [implementation plan](implementation-plan.md) and [tests](building.md#tests) |

See [compiler support](#compiler-support) for what works now.
The [HUC0](#huc0) and [HUC1](#huc1) reference lists below
cover the full design.

## Why HUC1 produces readable HUC0

A programmer should be able to read, debug, modify and test the
generated program without first understanding the generator. HUC1
resolves generic requests and runs compile-time code. The resulting
HUC0 shows the concrete types, calls and control flow that the
HUC0 compiler checks.

A method can be defined inside a structure. The printer puts fields
and declarations in structures and **all method bodies in `impl` blocks**.
Non-generic method bodies follow the structure and its dependencies. Generic
function and method bodies follow the [request queue](huc1/declarations-and-preparation.md#preparing-the-program)
at the end of the requesting file. Only a use needing the definition
starts preparing a generic structure. A pointer may need just a forward.

This gives tools a useful starting point. A static analyzer can
follow the concrete branches. A debugger can show the two
statements that came from one line. A programmer investigating
a compiler bug can reduce the generated file to a standalone example.

The [compiler design](compiler-architecture.md#3-compiler-overview)
keeps the generated source and records where it came from. The
[debugging goal](implementation-plan.md#121-debugging-both-source-languages)
is to move between a generated statement and its HUC1 origin without
losing the current execution point.

## What belongs in each language

A capability is covered when HUC1 and HUC0 provide it together.
HUC0 is independently usable. It need not express every C feature
on its own. Ask three questions before adding a feature to HUC0.

1. Can HUC1 compute the result and print it as HUC0, with
   the same behavior, layout and generated code?
2. If it can, would the feature let the HUC0 compiler check something
   important that it cannot check in the generated form?
3. Would the feature make generated code much clearer for few extra
   rules?

A runtime capability that cannot be expressed faithfully belongs
in HUC0. When HUC1 can already generate an equivalent program, keep
the feature in HUC1 unless the checking or readability benefit
justifies the extra runtime language rules.

### Keeping layout information visible

Keep all three
[layout queries](huc0/huc0-specification.md#674-target-layout-queries)
in ordinary expressions. A reader can see which declaration supplies
the answer, and the standalone compiler can check it. Consider these
two declarations in generated HUC0.

```huc
let length_offset: usize = offset_of<Packet>(.header.length);
let mut prefix: u8[8];
```

In the [`Packet` example](huc1/huc1-specification.md#field-offsets),
swapping two fields in `Header` changes the offset from 8 to 4.
`size_of<Packet>()` stays 12 and `align_of<Packet>()` stays 4.
A literal offset would silently keep the old value. With the path
visible, HUC0 recomputes the offset and can diagnose a missing field.

The prefix still has eight elements. HUC1 has already used the
offset to choose its type. It prints
[array counts](huc1/huc1-specification.md#52-inference-arrays-and-concrete-output)
and integer attribute arguments as literals. Regenerate the program
to change that count. HUC0 can check the field path without a
general expression evaluator for array types.

The HUC1 design lets a generator
[check layouts](huc1/use-cases-and-examples.md#421-checking-a-layout-and-reserving-storage)
and expand sparse tables into full literals.

### Other decisions at the language boundary

| What HUC0 keeps | Why it matters in generated code | HUC1 rules |
|---|---|---|
| [Block-scoped labels and `goto`](huc0/huc0-specification.md#732-labels-and-goto) | A generator can express a jump directly. The checker can see which bindings end on the way to the target. A state variable or duplicated block can change the [generated instructions](huc0/guidelines.md#82-prefer-one-entry-for-a-hot-loop). | [Labels after preparation](huc1/huc1-specification.md#582-labels-after-preparation) |
| [Labeled `break` and `continue`](huc0/huc0-specification.md#733-labeled-loop-exits) | The reader sees which loop is selected. The loop already supplies the cleanup boundary and the update or exit destination. | [Named exits after insertion](huc1/huc1-specification.md#582-labels-after-preparation) |
| [Closed enums](huc0/huc0-specification.md#411-closed-enums) and [`enum_as`](huc0/huc0-specification.md#55-casts) | Named values preserve type identity. The standalone checker can distinguish an intentional alias from an accidental duplicate. | [Identity and printing](huc1/huc1-specification.md#581-closed-enums-and-switches) |
| [Exhaustive `switch`](huc0/huc0-specification.md#731-switch-statements) | The selector runs once. HUC0 can report a missing or duplicate case even after generation. | [Selection and execution](huc1/huc1-specification.md#581-closed-enums-and-switches) |
| [`bit_as`](huc0/huc0-specification.md#551-reinterpreting-bits-with-bit_as) | Runtime operands need a bit-preserving operation. It also lets a generator print a floating-point pattern that a literal cannot express exactly. | [Target bits and exact printing](huc1/huc1-specification.md#583-bit-reinterpretation-and-field-offsets) |
| [Native unions](huc0/huc0-specification.md#412-native-unions) | Member types govern copying and can change how the ABI passes a value. The enclosing owner supplies the tag and cleanup. | [Members and lifetime checks](huc1/huc1-specification.md#584-native-unions) |
| [Constant initializers](huc0/huc0-specification.md#223-constant-initializers) | A generator can compute an offset. Storing a pointer into a global still needs a symbol and offset in the object file, including in libraries without `main`. | [Constants after substitution](huc1/huc1-specification.md#585-constant-initializers) |

### Shared semantics

A value should mean the same thing before and after printing.
[Numeric suffixes](huc0/huc0-specification.md#521-contextual-numeric-literals)
keep a generated literal's type and rounding when context alone
would change them. A
[base conversion](huc0/huc0-specification.md#4108-converting-a-value-up)
in an Advanced assignment runs after destination cleanup unless
the source requests early evaluation with `old`. The generated
statement shows that choice.

A call to [`panic`](huc0/huc0-specification.md#71-runtime-functions)
uses ordinary name lookup, so a tool can navigate to the program's
own declaration. A check that should stop translation can use
[`meta::error`](huc1/huc1-specification.md#36-explicit-compile-time-errors).

The rules for [result storage](huc0/abi.md#53-storage-for-an-indirect-result)
and [`noalias`](huc0/huc0-specification.md#497-function-and-parameter-attributes)
describe what callers and callees may access. The backend maps
those guarantees to the target calling convention and
[optimization policy](compiler-architecture.md#137-optimization-boundary).
A generator needs no target-specific calling sequence.

## Compiler support

The x86-64 Linux compiler supports the HUC0 features above. It checks
[constant initializers](huc0/huc0-specification.md#223-constant-initializers)
at every optimization level. During required constant evaluation, a
reached operation such as `1i32 / 0i32` is an error. Constant choices,
supported symbolic addresses and constant self-links can initialize
data without `main`. A self-link with a runtime index needs startup
when evaluated. See the
[regression cases](implementation-plan.md#constant-initializers).

A global that captures an
[imported C thread-local address](huc0/c-integration.md#42-foreign-places)
needs startup. The saved pointer continues to refer to the startup
thread's instance when another thread reads it.

The compiler checks [partial moves](huc0/huc0-specification.md#partial-moves)
and [lifetime evidence](huc0/huc0-specification.md#lifetime-evidence)
before optimization. A move from a direct field cancels that field's
cleanup. A move through a pointer or index leaves cleanup due.
[Staging](huc1/huc1-specification.md#58-runtime-checks-and-compiler-execution)
uses the same rules for each concrete type.

The HUC1 compiler, its evaluator and synchronized debugger views
are planned. See the [implementation status](../README.md#status).

## HUC0

Start with the [HUC0 README](huc0/README.md).

| Document | Scope |
|---|---|
| [Specification](huc0/huc0-specification.md) | Runtime language, including modules, incomplete types, forwards, `impl`, receivers, inheritance, and function types |
| [Value semantics](huc0/value-semantics.md) | Construction, copying, relocation, assignment, and cleanup |
| [HUC0 programming guidelines](huc0/guidelines.md) | Practices for avoiding subtle undefined behavior in assignment, calls, and cleanup, and advice for generated jumps and switches |
| [C integration](huc0/c-integration.md) | C blocks, foreign names, types, calls, C-ABI functions, and exports |
| [ABI reference](huc0/abi.md) | Data layout, HUC0 calling convention, result storage, cleanup and the C boundary |
| [The cost of ownership transfer](huc0/abi-comparison.md) | Comparative study of HUC0, C++ and Rust, with C controls, x86-64 measurements and three-target models |
| [Grammar](huc0/huc0.ebnf) | Standalone runtime syntax |

The [runtime diagnostic reference](huc0/diagnostics.md) gives the
messages and examples for the shared checks, including the
[five default warnings](huc0/diagnostics.md#default-warnings).

## HUC1

| Document | Scope |
|---|---|
| [Specification](huc1/huc1-specification.md) | Staging rules, sections 1–5 and Appendix A |
| [Declarations and preparation](huc1/declarations-and-preparation.md) | Deferred lookup, completion, generic `impl`, and generated declarations |
| [Compilation model](huc1/compilation-model.md) | Module state, specialization identity, output, and future packages |
| [C integration during staging](huc1/c-integration-staging.md) | Foreign specializations, constants, printing, and input validation |
| [Generic value semantics](huc1/value-semantics-staging.md) | Library examples using type queries and guarded operations |
| [Use cases](huc1/use-cases-and-examples.md) | Small and large worked examples |
| [Grammar](huc1/huc1.ebnf) | Staging syntax; imports shared lexical/runtime productions from HUC0 |

Start with [HUC1 diagnostics](huc1/diagnostics.md) for a staged program.
The reference includes shared warnings, staging errors, execution
errors, and notes about generated code.

Every HUC1 file and insertion can use the built-in
[`meta` namespace](huc1/huc1-specification.md#21-bootstrap-boundary).
The compiler also supplies `std`. Import it for access to its public
names. Use `import1` for compiler-only access to a module.

HUC1 has `auto` in the type of a `let`, the permission forms `mut?` and
`mut<...>`, `type_of`, the four property queries and compiler expressions
in layout positions.
Its printer resolves them to concrete HUC0 types and literals.
HUC1 also adds the usual inits and a fieldwise `copy` to a structure
and prints them as declarations. HUC0 itself adds none. HUC1 also
enforces stricter namespace ownership than the HUC0 root-file rule.

The [compiler interface](../lib/meta.huc1) and
[standard library](../lib/std.huc1) illustrate
[code builders](huc1/huc1-specification.md#32-code-values-and--insertion).
Declare a builder with `fn1` and call it with `#`. Construct a
fragment with `meta::local { … }`. Expression arguments are captured in full. A
`meta::Name` parameter supplies an identifier. Declare `meta::Block` first to
accept `: { … }` and insert the block with `$body`. See the [worked example](huc1/examples/code-builders.huc1)
and the [rules for compiler calls](huc1/huc1-specification.md#31-program-bodies-and-compiler-bodies).

[Variadic families](huc1/huc1-specification.md#variadic-families)
use a final `Types: meta::Args` binder. Supply the whole list or
[deduce it](huc1/huc1-specification.md#deducing-a-list). Expand
[forwarded lists](huc1/huc1-specification.md#forwarding-arguments)
before matching parameters and selecting [pointer permissions](huc1/huc1-specification.md#5136-the-name-as-a-function-value).
See the [factory examples](huc1/use-cases-and-examples.md#451-factory-functions)
and the [tuple and callback example](huc1/examples/variadics.huc1).

## Source examples

- The compiler suite builds and runs the [HUC0 examples](huc0/README.md#examples)
  at `-O0` and `-O2`. Start with the [file example](huc0/examples/receipt.huc0).
  Two examples use test fixtures for illustrative library APIs.
- The [HUC1 examples](huc1/examples/) illustrate the staging design.
  The standalone HUC0 compiler does not compile HUC1 source.

## Shared implementation documents

- [Building and using HUC0](building.md) covers setup, commands,
  compiler APIs and tests.
- [Implementation plan](implementation-plan.md): release scope and sequencing.
- [Compiler architecture](compiler-architecture.md): both compilers and their
  shared semantic machinery.
- [Formatting guide](formatting.md): source conventions, not extra grammar.

Each specification numbers its own sections. Cross-language references name
the specification explicitly. Other documents also have their own numbering;
an unqualified section reference means the current document. The runtime design
does not require a staging document to complete one of its rules.

## Documentation checks

From the repository root, run `python3 tools/check-design-docs.py`. It checks
links, anchors, explicit specification references, grammar references, and
the runtime/staging boundary. These are static checks, not compiler tests.

## Diagnostic messages

The two guides are the reader's reference. Edit the message itself
once in [Diagnostics.td](../include/huc/common/Diagnostics.td).
The [generator](../tools/diagnostics.py) reads LLVM TableGen records,
checks the reference, and can emit a C++20 header for the compiler.
Generating the header requires LLVM. The generated header itself uses
only the C++ standard library.

1. Pick a stable record name, for example `err_empty_slot`. The public
   heading is [err-empty-slot](huc0/diagnostics.md#err-empty-slot). Use
   the same name as the link text in other documents. Use named fields
   like `{place}` in the message. Keep the cause and the remedy distinct.
2. Put a `###` heading for the code in the appropriate reference.
   Write when it applies, a small example, and what to change. Add
   supporting notes for other relevant source locations. The runtime
   reference owns shared checks and build messages. The staging
   reference adds preparation, generation and execution failures.
3. Run `python3 tools/diagnostics.py --sync` to refresh the message quotes
   and note links. This leaves explanations and examples in Markdown.
   If a default changes, update the specification, staging index,
   and [diagnostic cases](implementation-plan.md#diagnostic-cases).
   Run the following checks from the repository root.

```sh
python3 tools/check-design-docs.py
python3 tools/diagnostics.py --check
mkdir -p build
python3 tools/diagnostics.py --emit-cpp > build/DiagnosticMessages.hpp
c++ -std=c++20 -Ibuild -fsyntax-only tests/unit/diagnostics.cpp
```

Set `LLVM_TBLGEN` to select the host `llvm-tblgen` executable. A build
that already runs TableGen can instead pass its JSON output on stdin.

```sh
llvm-tblgen --dump-json include/huc/common/Diagnostics.td |
    python3 tools/diagnostics.py --check --stdin
```

Section 4.3 of the [compiler architecture](compiler-architecture.md)
defines how codes, arguments, notes and source ranges form a report.
