# HUC Implementation Plan

This plan sets implementation scope and sequencing. The
[specifications](README.md) define language behavior. The
[architecture](compiler-architecture.md) describes the passes
and their interfaces.

| Work | Current position | Where to look |
|---|---|---|
| HUC0 | Experimental compiler for x86-64 Linux, including C integration, LLVM output and linking | [Support](README.md#compiler-support) and [acceptance cases](#10-huc0-to-llvm-workstream) |
| HUC1 | Language design and library examples. The compiler and evaluator are planned. | [First milestone](#12-first-huc1-milestone) and [workstream](#11-huc1-to-huc0-workstream) |
| Tooling | The HUC0 analysis library supports snapshots and source queries. A language server and synchronized debugger views are planned. | [Client tests](../tests/unit/Client.cpp) and [source maps](#12-source-maps-and-diagnostics) |

## 1. Outcome

Keep HUC0 independently usable. The HUC1 compiler will print a
HUC0 source file that the existing HUC0 compiler can check, lower
and build. Preserve the file and its source origins so a developer
can reproduce a problem without rerunning the generator.

```text
HUC1 source  ->  huc1_expand  ->  HUC0 source and origin map   (planned)
HUC0 source  ->  huc0_compile ->  LLVM IR, bitcode or object
Object files ->  driver       ->  native executable
```

### 1.1 Specification and release scope

Record support and tests for each feature and target separately.
Release 0.1 may implement a subset of the design. Unsupported
features need explicit errors. A supported feature must obey its
specification. Open proposals, including full reflection, need
separate design decisions.

### 1.2 First HUC1 milestone

Run a scalar function twice, once in the compiler and once in the
program. Use the same definition. Include a branch, an entry point
and a C call in the program. Compare each result with a separately
specified answer. The two executions can agree even when both
share a bug in the intermediate representation.

1. Index the root and imports, select declarations and prepare
   program bodies. Keep unrequested generic bodies deferred.
2. For `@`, prepare a compiler body and run it on the shared
   [final MIR](compiler-architecture.md#112-three-stages).
   Materialize its result in the program.
3. Compare the printed HUC0 with a reviewed source file. Check it
   with `huc check`, build it at `-O0` and `-O2` and run both.
   Keep independently compiled C fixtures for the ABI checks.
4. Verify that an error in the printed file can be traced to its
   HUC1 origin. Reduce one such failure to standalone HUC0.

The evaluator depends on the shared frontend and MIR. It can be
tested independently of LLVM emission. Maintain the existing
[Clang integration checks](compiler-architecture.md#19-integration-checks-and-the-first-huc1-milestone)
as the pinned toolchain changes.

## 2. Product position

HUC aims to offer ahead-of-time compilation, direct control over
layout and C interoperability with a small set of rules for values,
cleanup and generic programming. The [README](../README.md) gives
a short example.

HUC is unchecked. The compiler schedules deterministic cleanup
and rejects some provable lifetime violations. A successful build
cannot establish pointer validity, array bounds, race freedom or
the absence of signed overflow. The programmer must satisfy the
[preconditions](huc0/huc0-specification.md#8-lifetime-and-safety-model)
of the operations that run.

The following remain outside the adopted core design or need separate designs;
none is made a release requirement by the completeness goal:

- a borrow checker or lifetime annotations;
- multiple inheritance, interfaces, or run-time type information;
- exceptions or stack unwinding;
- coroutines;
- user-defined move constructors or assignment operators;
- arbitrary implicit conversions or operator overloading;
- a stable HUC binary ABI;
- direct arbitrary C++ header interoperation;
- the full compiler reflection and structured-generation library.

## 3. Naming

The project and language use the uppercase spelling **HUC** and the working
expansion **Hassan’s Update on C**. The natural pronunciation is “huck.”

An older project named [**HuC**](https://github.com/uli/huc) is a
C compiler/toolchain for the PC Engine.
That does not block the working language name, but package names, executable
names, searchability, and trademark concerns must be reviewed before a public
0.1 release. Until then:

- repository and language name: `HUC`;
- driver name: `huc`;
- staged source extension: `.huc1`;
- runtime source extension: `.huc0`.

## 4. The HUC0 and HUC1 language split

### 4.1 HUC0

HUC0 is the standalone runtime language. It may be written directly by a user
or generated from HUC1. The HUC0 compiler applies the same parser and
semantic checker in either case.

HUC0 contains:

- module namespaces and once-per-translation-unit runtime imports, with one
  import block per file, `pub import`, and `as _`;
- `pub` declarations; other top-level declarations are private to their file;
- runtime functions, structures, native unions and closed enums with
  explicit representations;
- type aliases;
- C blocks, and C names through `c::` ([C integration](huc0/c-integration.md));
- `let` declarations;
- `mut` permissions;
- raw pointers `T*`;
- unary `&` and `take`, `init_at`, `drop_at`, `volatile_load`,
  `volatile_store`, and the core type-operand intrinsics;
- fixed arrays `T[N]`, array literals, byte-array storage, `bit_as`
  and the target layout queries `size_of`, `align_of` and `offset_of`;
- the source-position intrinsics `source_file()`, `source_line()`,
  `staged_file()`, and `staged_line()`;
- constructors, methods, `copy` and `drop` methods, the `drop` statement,
  and the active flag of a local or direct field, set as `x.[active] = true;` or
  `x.[active] = false;`;
- `[noinit]` for a local, a field, or a global that is built later;
- `[result]` for a local handed over at return, or built in the caller's
  place when its type is non-relocatable;
- the `[nocopy]` and `[norelocate]` type attributes, and `[fieldwise]` on
  `init` and on `copy`;
- single inheritance: `[base]` and `[virtual]` structures, virtual methods, a
  virtual `drop`, and `as<Base>(value)`;
- runtime expressions and control flow, including restricted `goto`,
  block-scoped labels and exhaustive `switch` statements;
- explicit local types, with no `auto`;
- built-in attribute lists with literal integer arguments and option names, such as
  `struct [align(64)] Slot` and `if [unlikely] (err)`.

HUC0 excludes the following constructs.

- Numbered declarations and control flow
- `@`, braced builders and insertions
- Family binders and specialization requests
- Compiler-only values and handles
- C preprocessing of HUC tokens
- `auto`, the four `is_*` property queries and inferred function results
- Any undeclared `init` or `copy` (HUC0 specification section 4.6)

The only angle forms HUC0 accepts are the concrete type operands of
`as`, `ptr_as`, `enum_as`, `bit_as`, `size_of`, `align_of` and `offset_of`.
Array counts and integer attribute arguments are literals. Both languages
accept leading-zero octal integers and exclude `++` and `--`.
Use unqualified intrinsic names.

Libraries can supply containers, swapping and tagged values. Native
unions provide overlapping typed storage. An aligned `[noinit]` byte
array provides raw storage.

### 4.2 HUC1

HUC1 extends HUC0 with staging, local inference, property queries, and
compiler expressions in layout positions. A `.huc1` module may contain
unnumbered runtime code plus compile-time and compiler-only constructs.
HUC1 translation must produce one printable, flattened `.huc0` translation unit.

HUC1 includes generic families, compiler-only declarations, and compiler-stage
control flow. HUC0 contains only the concrete runtime result. The suffix `1`
does not count interpreter passes or declare a generic family.

HUC1 also adds the usual inits and a fieldwise `copy` to a structure of HUC1
source, when that structure completes. The printer writes them as
declarations, so HUC0 sees only what its text declares (section 6.12).

## 5. HUC0 runtime semantics

### 5.1 Declarations and mutability

Every local, field, and global variable begins with `let`. Function parameters
do not use `let`. Declarations use `name: Type`, with an optional `mut` before
the name for writable storage. A `mut` inside the type still grants pointee
mutation. For example, `let mut pointer: mut Widget*` has both a writable
pointer slot and a writable pointee. A writable method receiver is `&mut self`.

HUC0 locals, parameters, fields, and globals require explicit types. It accepts
neither `auto` nor omitted type annotations, type-first declarations, or
destructuring. HUC1 alone adds inference with
`let name: auto = expression;` for a local, a `let1` and a global, also for
a part of the type, and prints the full type into HUC0
(HUC1 specification section 5.2.1).

HUC has no `var` keyword and no `const` keyword. Values are fixed by default,
and `mut` grants mutation.

```huc
let answer: i32 = 42; // fixed scalar
let mut counter: i32; // writable scalar, initialized to zero
```

Each `mut` controls the layer where it appears:

```huc
let observer: T*; // fixed field holding a pointer
let observer: mut T*; // fixed field; mutable T; constructor obligation
let mut observer: T*; // reseatable pointer field; defaults to null
let mut observer: mut T*; // reseatable field; mutable T; defaults to null
```

These uninitialized spellings illustrate structure fields. A fixed local or
global requires an initializer; a fixed `[noinit]` local is the one
exception. In a structure, each fixed field without a
declaration initializer must be supplied by every constructor; mutable pointer
fields omitted by a constructor default to null.

A runtime global follows the type rules of a local. Initialize globals
in declaration order before `main` and destroy them in reverse order
after it returns.
[Constant initializers](huc0/huc0-specification.md#223-constant-initializers)
need no startup code. Reserve storage before resolving a self-link.
A self-link may use a runtime index without reading the global.
A build without `main` rejects globals needing startup or shutdown.

A fixed object prevents assignment to its fields and mutation of values
stored directly in those fields. A `mut T*` field still allows
mutation of the separate object it points to (the pointee). The field itself
cannot be replaced, and a field cannot be used to call a writable
method. This keeps each layer's permissions separate; it does not allow
mutation of fixed storage.

### 5.2 Raw pointers

`T*` is:

- nullable;
- non-owning;
- unchecked;
- pointer-sized;
- freely copyable;
- never automatically destroyed.

HUC performs no lifetime tracking between a raw pointer and its pointee.

### 5.3 Address-taking and storage

General aliasing-reference types do not exist. HUC0 has only the raw-pointer
type constructor `T*`; the constructor composes, so `T**` and longer pointer
chains are valid non-owning types.

The non-overloadable unary `&place` produces `T*` for a fixed
`T` place and `mut T*` for a writable `T` place. It evaluates
its addressable operand once without creating a temporary, transferring a
value, extending a lifetime, or changing cleanup state. It adds one pointer
level for pointer slots and rejects non-place results, literals, types, and
function symbols.
Binary `&` remains bitwise AND.

A function can receive a slot's typed address from `&place`,
including a pointer to a pointer slot. `ptr_as<usize>(pointer)` converts a raw
data pointer to an integer address, and `ptr_as<T*>(address)` reconstructs a
raw pointer, including a pointer-chain type. Require exactly one operand;
permit pointer-to-pointer, pointer-to-`usize`, and `usize`-to-pointer casts,
and reject other pairs. Preserve the unchanged-address round trip for the target.
Byte views use `u8*` or `c8*`; casts do not make incompatible typed access valid.

Taking `&` of an Inactive or MaybeActive named root remains an error,
including when nested in a cast. Manual-storage code retains a pointer before
transfer or uses byte-array backing storage. Casts do not preserve permission metadata or
update activation and cleanup state. The programmer must preserve storage
lifetime, alignment, actual permissions, valid representation, and cleanup
obligations. Writing actually fixed storage remains undefined behavior.

Copying a raw pointer, including a null pointer, leaves the source unchanged.
It never transfers, destroys, or extends the lifetime of its pointee.
Resource-managing structures use ordinary `drop` and Advanced relocation.
Allocation and deallocation are explicit library or external operations;
HUC0 has no built-in allocating constructor expression.

Relocating a named Advanced root requires `mut` on the name. Extraction through
`*pointer` requires pointee `mut` and programmer-managed source cleanup;
the pointer binding itself can be fixed. Fresh unnamed
function results, evaluated `copy` results, and other temporary Advanced
values can transfer without it. HUC0 specification section 6.2 distinguishes
direct construction in a local slot from handover at a call boundary.

### 5.4 Basic and Advanced classification

Basic values copy implicitly; Advanced values never do. These categories
are not keywords or declaration modifiers.

Basic types include:

- scalar arithmetic and boolean types, and closed enums;
- raw pointers;
- arrays of Basic elements;
- structures whose fields are all Basic, which declare neither a `copy` method
  nor `drop`, and which are marked neither `[nocopy]` nor `[norelocate]`.

Advanced types include:

- arrays whose element type is Advanced, with automatic reverse element cleanup;
- structures containing an Advanced field;
- structures declaring a `copy` method or `drop`;
- structures marked `[nocopy]` or `[norelocate]`.

Classification is recursive through fields and base parts. Having
`init()` alone does not make a structure Advanced. A raw `T*` remains Basic
even when its pointee is Advanced. Explicit `copy` uses the method that the
structure declares, with a body or as a fieldwise copy, when duplicating an
Advanced structure.

Binding an Advanced value never copies it implicitly. A
[relocation](huc0/huc0-specification.md#64-bitwise-relocation-of-advanced-values)
moves the representation and ends the lifetimes of the source
and its fields. The destination owns the value. No user code
or field cleanup runs on the source. Fixed fields move with
a writable enclosing object. A `[norelocate]` type requires
construction in place.

Check [cleanup state](huc0/huc0-specification.md#tracked-state)
and [lifetime evidence](huc0/huc0-specification.md#lifetime-evidence)
separately. The first governs direct uses and schedules cleanup.
The second can reject an operation on a provably empty slot.
An explicit flag write changes only cleanup state.

Reject a direct use of an `Inactive` or `MaybeActive` place.
Taking an address counts as a use, including inside `ptr_as`.
Whole assignment checks its operands, destroys the old value
where cleanup is due and builds the replacement. A tracked
`Inactive` destination skips the destruction. An indirect
assignment to an Advanced value always requires a live destination.

The checker follows operations inside conditions without predicting their
results: every runtime branch outcome counts as possible. It follows
left-to-right argument binding, rejecting `f(x, x.size())`. A field store is
checked when its destination is evaluated and again after the right side,
rejecting `x.count = consume_and_count(x)`.

Apply the same analysis to every written switch arm, including a
redundant `else`, before folding the selector. Join only paths reaching
the next statement. Carry surviving binding states along every legal
`goto` and iterate to convergence even for a cycle with several entries.

Two additional checks recognize direct receiver and pointer-argument forms.
A call is rejected if argument evaluation transfers the root of its receiver
(`x.absorb(x)`), or transfers a root while another argument of that call is
its address or the address of one of its fields (`f(&x, x)`,
`f(&x.payload, x)`, and `f(x, (old &x))`).
The recognized spellings are defined in HUC0 specification section 6.12;
this is not general alias tracking. Pointer extraction does not update the
tracked state of aliased locals, and raw-pointer lifetime checks remain the
programmer's responsibility.

`copy expression` explicitly requests logical duplication:

- a Basic type is copied;
- an Advanced structure must declare a read-only `fn copy(&self) -> T`, with
  a body or as a fieldwise copy;
- an Advanced array is copied elementwise when its element type supports `copy`;
- a raw pointer copy duplicates only the address.

Copying a null raw pointer remains valid; dereferencing a null pointer does not.

Declaring a `copy` method opts an otherwise Basic structure into Advanced.
This prevents an ordinary binding from bypassing custom logical-copy behavior.
A `copy` method must duplicate owned resources or create another valid
ownership share, so the original and its copy can be destroyed
independently. It need not copy every reachable object: non-owning raw
pointers and deliberately shared external state may remain shared.

Relocation cannot be overloaded. There is no HUC move constructor: one is not
needed to restore a destructible moved-from state because no source
object remains alive. Advanced assignment follows a destroy-first order:

1. Evaluate the `old` operands of the full expression, in source order.
2. Evaluate the destination, and drop the old value if it is active.
3. Initialize that slot from the right side. A constructor builds there.
   A factory or written copy method supplies its result under the call rules
   of HUC0 specification section 6.2. A conditional forwards the destination
   to its selected arm. An array literal finishes each element before the next.
4. Make the destination Active when the assignment ends.

A tracked destination is Inactive during the ordinary right side.
Reject `x = x`, `x = copy x` and `x = wrap(x)` for an Advanced `x`.
Reject proven reads after destruction even through pointers. Hidden
overlap remains undefined behavior. No runtime alias check is required.
Basic assignment remains unchanged, including self-assignment.
The right side and cleanup must not use resources
invalidated by destination destruction.

Relocation from a tracked root into an indirect destination makes that source
Inactive; possible self-aliasing adds no defined no-op path. Keep existing
within-call relocation and containing-root checks. They look through `old`.

A value that needs its address to stay unchanged cannot be safely
relocated bitwise. HUC0 does not repair self-pointers. Mark such a type
`[norelocate]`: it becomes Advanced, and every relocation of it is a required
error, while direct results still build in their final slot. The property
propagates through fields and arrays, not pointers. A fieldwise init
may have a parameter for such a field, because a call builds the argument in
the field, and a fieldwise copy copies such a field in place. `[norelocate]`
does not forbid a `copy` declaration.
Without the attribute, relocating a value whose correctness depends on its
address is undefined behavior.

Bitwise relocation is the language rule, not an optimization of separate
field transfers. It does not require a memory-copy instruction or give padding
bytes a defined meaning. The backend may copy memory, use loads and stores or
registers, or remove the transfer when the program still behaves the same.
Preserve the lifetime boundary and perform the required cleanup
exactly once.

**The source path determines cleanup.** Evaluate the source once.

- A move from a tracked Advanced local, by-value parameter,
  owned `self` or direct field makes that place `Inactive` and
  cancels its cleanup. Include inherited and nested fields of
  `self`. Moving a field leaves intact siblings usable.
- Stop tracking the path at a pointer, array index or union member.
  A move leaves an empty slot and any scheduled cleanup still due.
  Even `*(&local)` follows this rule. Inlining or recognizing an
  alias cannot change it. Restore a live value before cleanup or
  prevent cleanup.
- A fresh relocatable argument or result follows [handover](huc0/abi.md#4-ownership-and-lifetime-across-calls)
  at call entry or return. The source lifetime ends there.

For a mutable receiver, `self.buffer = grow(old self.buffer);`
moves the field and rebuilds it without a second destruction.
With a fixed binding `p: mut Box*`, `p->buffer = grow(old p->buffer);`
would destroy an empty slot ([err-empty-slot](huc0/diagnostics.md#err-empty-slot)).
Use `init_at(&p->buffer, grow(old p->buffer));`.

Implement unary `take` in both parsers. Basic `take` is an ordinary read:
the source stays unchanged, including fixed values and raw pointers, and no
default `init` is required. For Advanced `T`, require a writable place
and `T()`. Evaluate its address once, relocate the value straight into the
destination that the `take` is given, and then construct `T()` in the source
slot. No separate result exists in between. No source
`drop`, source clearing, or automatic cleanup-state change is added.
Preserve the final source-slot address seen by `init`. A discarded result has
normal full-expression cleanup.

In destroy-first assignment, destroy the assignment destination, evaluate the
source place of the `take`, relocate the source into the destination, and
then reconstruct the source. Add no alias branch and no fallback
temporary. For a local, an Advanced `x = take x` is a compile-time error,
because the source names the destination. An overlapping source and
destination through a pointer, as in `*p = take *q`, is undefined behavior
(HUC0 specification section 6.6.1).

Copying/cloning an indirectly reached value remains valid when it is live
and supports logical copying. Any eligible source may replace a valid
indirect destination, with distinct and non-overlapping storage as unchecked
preconditions. No implicit identity check is emitted. Basic pointee binding
still copies, leaving the source active.

Container implementations manage backing storage and initialized element
ranges. For example, a pop implementation extracts its last element through
a writable pointer and reduces the length, excluding that empty slot from
later cleanup. No replacement value, per-element flag, or extraction intrinsic
is required. `init_at(pointer, value)` initializes a slot without cleanup and
`drop_at(pointer)` destroys a live Advanced value without freeing storage.
Use `init_at` for an empty manual slot and `=` for an Inactive direct field.

Both are unqualified, non-overloadable runtime intrinsics using ordinary call
syntax. Infer the concrete `T` from a `mut T*` operand; do not add a type
argument, constructor-argument pack, or overload accepting an untyped address.
`init_at` takes exactly two operands and returns `void`;
`drop_at` takes one and returns `void`. The pointer binding may be fixed,
but the pointee type must be complete and writable. Pointer-chain pointee
types are allowed when the destination storage is valid and writable.

Evaluate the destination pointer once before the initializer. Check the
initializer as for a local of type `T`, without introducing a by-value `T`
parameter: Basic values copy, eligible Advanced sources transfer, and explicit
`copy` copies. A direct constructor initializes the supplied slot; a factory
hands its result over. Array literals and conditionals follow
each element or arm.
Only `old` operands precede pointer evaluation. Read a scalar or plain
Basic copy before ending the old lifetime. Other initializers build
in place after it ends. Neither form drops the old value.
Enclosing objects stay alive. `drop_at` evaluates its pointer once.
It destroys a live Advanced pointee and leaves a Basic value unchanged.

The caller supplies suitable storage for construction and Advanced
destruction. Reuse can leak resources. Reject a provably empty slot
where a live value is required. Other violations remain undefined.
Neither construction nor Advanced assignment has a self-relocation no-op.
Neither intrinsic deallocates destination storage, nulls the pointer, or
registers automatic cleanup. User constructors/destructors may manage their
own resources.

Do not update an aliased root's active flag, even for `&local`. A directly
named Advanced source transferred into `init_at` still becomes Inactive
normally. Destination cleanup remains manual. HIR must preserve this
distinction through inlining. See HUC0 specification section 6.7.

#### Arrays, byte storage, and layout queries

Intern `T[N]` by canonical element type and positive count. Suffixes wrap
left to right, so `f32[4][3]` has three rows of four. HUC0 accepts literal
counts; HUC1 resolves compile-time counts to literals.
Require complete runtime elements and representable target layout. Size is
`N * size_of<T>()`; alignment and Basic/Advanced category follow `T`.

Array literals initialize exactly `N` elements. Use an expected array type
when available, otherwise infer a default from the elements. There is no
pointer decay, `T[N]()` spelling, or repeat literal. An element requires
`0 <= i < N`. Direct `&a[i]` also accepts `i == N`, including a
computed index. Form the pointer with no element load or runtime test.
Default initialization and explicit
cloning proceed in increasing index order; destruction uses decreasing order.
Advanced literal assignment destroys the old elements, and then finishes each
new element in turn. Basic array assignment evaluates the whole value
before stores. Preserve normal extraction and `take` behavior on elements.

`[noinit]` is valid on a `let` with no initializer: a local, or a mutable
field or global, of any type. It suppresses the default stores and the
default `init` call. Reject it on a fixed field or global, beside a
declaration initializer, and on a parameter. Whole-aggregate representation
copies may carry unwritten scalar bytes without typed reads. A local
starts Inactive. An omitted field starts in the state of its object.
A global has no flag. See HUC0 specification section 4.9.8.

Aligned `u8[N]` and `c8[N]` arrays can hold payload objects of any type.
Use `ptr_as<mut T*>(&bytes[0])` and `init_at`; no storage-specific
type or address intrinsic is needed. Typed pointer arithmetic may traverse
the byte region and form one-past pointers even before payload construction.
Byte arrays are Basic and provide no payload cleanup. Relocating an enclosing
Advanced value transfers live payloads at the same offsets; ordinary byte
copies do not transfer their lifetimes. Library `drop` code manages live
ranges. Cached pointers into the old region are not repaired. Relocating an
enclosing object that carries a live `[norelocate]` payload is undefined
behavior.

Both languages support `size_of<T>()`, `align_of<T>()` and
`offset_of<T>(.field)`. These queries take no value operands and
yield target `usize` constants. Keep ordinary queries in printed
HUC0 with their concrete types and any field paths. Resolve
imported fields in the C context at their point of use.

HUC1 alone accepts `is_basic<T>()`, `is_relocatable<T>()`,
`is_copyable<T>()` and `is_default_initializable<T>()`. They take no
value operands and print as `bool` literals. A result needed during
preparation requires a complete type at that point.

[`bit_as<T>(value)`](huc0/huc0-specification.md#551-reinterpreting-bits-with-bit_as)
evaluates one independently typed operand. Reinterpret its bits at the
target width and byte order. Use the same representation for constant
globals, compiler execution and runtime lowering.

A copied Basic source can be reused by `init_at` without an intervening
`drop_at`; an extracted Advanced source must not be destroyed again.
One aligned region and a flag support an optional without a default payload.
A [native union](huc0/huc0-specification.md#412-native-unions)
gives its members one shared region. The enclosing owner manages
selection and cleanup. Copy a live Basic member, leave the copy of
an Advanced payload empty and transfer a live relocatable payload
with its Advanced owner. No runtime member tracking is needed.
Dynamic allocation remains a library operation with checked size arithmetic
and explicit alignment contracts. See HUC0 specification section 4.7, HUC0 specification section
6.7.

### 5.5 Construction and initialization

HUC0 uses constructors rather than aggregate brace initialization:

```huc
let value: Widget = Widget(7);
```

A constructor in a local or field sees that place. Arrays and conditional
arms forward the immediate destination, including the temporary of a
conditional outside a direct-result position. Advanced assignment supplies
the empty destination after cleanup. A Basic assignment evaluates its RHS
before storing.

Fresh relocatable by-value arguments and owned receivers are handed over
at call entry after all arguments bind; a fresh relocatable result is handed
over at each return. A written copy method is a call, a fieldwise copy is not.
Only non-relocatable values keep a final address across those boundaries.
A marked relocatable local ends at return; a marked non-relocatable local
is the caller's object (HUC0 specification sections 6.2 and 7.8).
Use the target's [native HUC0 calling convention](huc0/abi.md#3-huc0-calling-convention).
An all-address bootstrap is acceptable; the source semantics do not change.

A constructor is named `init`:

```huc
struct Widget {
    let id: i32;
    let mut visits: i32;

    fn init(&mut self, id: i32) : id = id {
        // visits defaults to zero
    }
}
```

An `init` declares `&mut self`; its body uses `self` and `&self`. All initializer entries
and defaults complete before the body begins. The body may assign mutable
fields but cannot assign a fixed field in place of its required initializer.

Rules:

- constructor initializer entries use `field = expression` and follow field
  declaration order, with the field slot as the expression's destination;
- entries evaluate and initialize left-to-right;
- every fixed field must have a declaration initializer or constructor entry;
- a declaration initializer, or field default, is an entry that several
  constructors can share. Check it like an entry once the structure is
  complete, with every member and `self` in view;
- omitted mutable scalar storage initializes to zero. A closed enum
  needs a named zero, also when defaulting a field, global or array;
- omitted mutable pointers initialize to null;
- omitted mutable structures use default construction; arrays
  default-initialize each element in increasing index order;
- a `[noinit]` field with no entry is left alone: no store and no `init`
  call;
- a structure has exactly the inits that it declares, and the compiler adds
  none; a structure with no `init` is a valid type that cannot be built, so
  a constructor call and every place that needs its default `init`
  are errors;
- a fieldwise init, `fn [fieldwise] init(&mut self, x: i32, name: Text);`,
  ends at its semicolon. Each parameter names a field that the structure
  declares itself, above the init, and the parameters stand in field order.
  Fields may be left out. Its long form says which field gets which value:
  one entry `field = parameter` for each parameter, no base entry, and an
  empty body;
- a fieldwise init is checked by its own rules. A parameter has no `mut`,
  it may have a non-relocatable type, and it must convert to the type of
  its field. A call builds each argument in its field, with no parameter
  place in between. An argument for an under-aligned field is built at an
  aligned address first (HUC0 specification section 4.6);
- a field with a parameter gets its entry, also beside a declaration
  initializer or `[noinit]`; a field without one gets its initializer or
  its default, and a `[noinit]` field is left alone; the base part is
  default-initialized; unnamed padding cannot be named; declaration
  initializers run in the normal field order;
- only a fieldwise init, in a Basic structure, is a constant step in the
  initializer of a global. The test reads the attribute and never a body,
  so the long form gives a runtime initializer
  (HUC0 specification section 2.2.2);
- fixed locals and globals require an initializer, except a fixed `[noinit]`
  local, which is assigned once (HUC0 specification section 7.2);
- every constructor must initialize any fixed field that has no declaration
  initializer;
- constructors cannot return recoverable errors; creation that can
  report an error will use named factory functions and library result types
  later.

### 5.6 Methods and destruction

Methods declare an explicit receiver; these examples borrow read-only and
writable storage respectively:

```huc
fn value(&self) -> i32 { ... }
fn increment(&mut self) -> void { ... }
```

An Advanced structure may define:

```huc
fn drop(&mut self) -> void {
    // release non-field resources
}
```

A user `drop` runs on a whole receiver before the remaining fields
are destroyed in reverse order. `drop x;` applies to mutable locals,
by-value parameters and direct fields. It destroys a whole Advanced
value and cancels its cleanup. A flag write sets the state of the
whole subtree without building or destroying anything. For Basic
values, only `[noinit]` locals respond to flag writes and `drop` has
no effect (HUC0 specification section 7.7).

Fixed Advanced arrays destroy their elements in decreasing index order.
Library vectors track their live prefix and clean it up explicitly in that
order. Byte-array backing fields provide no automatic payload cleanup.

An Advanced structure may customize explicit logical copying with exactly one
read-only method:

```huc
fn copy(&self) -> T {
    // return an independent T without modifying this
}
```

Only an evaluated `copy` expression selects the method; ordinary binding never
does, and source code cannot call it directly or take its address. Copy
assignment of an Advanced type is expressed as `destination = copy source`:
destroy the old destination, then evaluate the source place. A written
`copy` method returns its value under the same handover rules as any other
call. A fieldwise copy initializes the parts in order. The source and the
resources needed by the copy must survive the destruction.

The compiler adds no `copy` method. A structure whose copy only copies each
field declares a fieldwise copy in one line, with no body:
`fn [fieldwise] copy(&self) -> T;`. Check it when the structure completes:
every named field supports copying, the base part, if any, can be copied in
place, and the structure is not `[nocopy]`. Copy the base part first, then
the named fields directly into their destinations in declaration order,
with no `init` and no temporary. The declaration makes the structure
Advanced, like any `copy` declaration. It may stand beside a `drop` and in
an explicitly `[norelocate]` structure. There it is an unchecked promise
that the two objects are independent (HUC0 specification section 6.6). An
abstract structure may declare only this form, and there it only lets a
derived structure copy the part (HUC0 specification section 4.10.11). An
Advanced structure that declares no `copy` cannot be copied.
`[nocopy]` makes a type Advanced and forbids every `copy` declaration; it
does not grant permission to relocate.
Users cannot customize relocation initialization or relocation assignment.

The complete rules, diagnostics, and side-by-side C++20 examples are in
[Value Semantics and Special Operations](huc0/value-semantics.md).

A fatal runtime error requires a report and process termination.
HUC has no exception unwinding. Pending cleanup need not run
(HUC0 specification section 6.5). A function named `panic` follows
ordinary lookup and its declared result type (HUC0 specification section 7.1).

Unconsumed temporaries remain alive until their full expression finishes,
then are destroyed in reverse order of completed initialization. An ordinary
statement cleans them up at its end. A condition cleans them up after saving
its result and before entering the branch or loop body. Each `for` initializer,
individual update expression, and field initializer has its own boundary.
A `continue` keeps the selected loop's header binding. Clean up body
locals before updates. Every loop left, including each intervening
loop on a named exit, cleans up its active header value and skips
its updates. A false first condition still cleans up the header.
A return binds its result before temporary cleanup, then cleans up
remaining locals and parameters.

A switch selector is a full expression. Finish its cleanup after saving
the value and before entering the chosen arm. A `goto` ends precisely
the bindings absent at its target, including declarations crossed
backward. Apply the ordinary scope-exit cleanup to those bindings.

Arguments, nested calls, and short-circuit operands do not create earlier
boundaries for the caller's temporaries. A value consumed into a by-value
parameter instead follows the parameter lifetime and is cleaned up before
that call returns unless transferred onward. No observer extends a source
lifetime. HUC0 specification section 6.5.1 defines the complete rule.

### 5.7 Evaluation order

HUC evaluation is left-to-right for:

- operands;
- call arguments;
- constructor arguments;
- initializer expressions;
- array-literal elements, with the prepare/build passes of Advanced assignment.

For a call, each argument expression and its corresponding parameter
initialization complete before evaluation of the next argument begins. This
makes combinations such as `receive(copy value, value)` deterministic: cloning
for the first parameter finishes before transfer into the second.

Earlier side effects complete before later operands begin. `&&` and `||`
short-circuit, and only the selected arm of `?:` executes.
The conditional produces a value: selecting an Advanced local transfers it,
even when the result is only a method receiver. Its unconsumed result is
destroyed at the enclosing full-expression boundary. Selecting pointers with
`(condition ? &a : &b)->method()` observes without transfer when the method has
a borrowed receiver; an owned receiver instead performs pointer extraction.

The backend must initialize each typed by-value parameter before evaluating
the next argument. Keeping only a pointer to the source expression is not
enough; parameter binding must already be sequenced in MIR.
Generated typed storage or a call frame may pass these already-initialized
values to the LLVM call. Optimizers may still reorder pure computation when the
program behaves the same.

### 5.8 Runtime overloading

HUC1 non-generic `fn` overloads are selected by:

1. exact type match;
2. lossless built-in numeric promotion;
3. pointer conversions: fewer steps up to a base first, then keeping `mut`.

The selected overload is at least as good as each other one for every
argument, and better for at least one.
User-defined implicit conversions do not participate. Values and pointers do
not implicitly convert to each other; observing a value stored directly
requires `&`. A derived value never matches a parameter of a base type; the
caller writes `as<Base>(value)`.

In HUC0 only constructors can be overloaded. Print unique selected-target names;
constructor overloads remain, with candidate sets fixed by type completion.
Reject receiver-only overloads, and check receiver permissions after ordinary
parameter ranking without retrying another candidate. No ADL is performed.

### 5.9 Source syntax and formatting

The source syntax follows the same small rules at both source levels:

- Numeric literals allow optional `_` separators between digits, with no
  required grouping size. Prefixes, decimal points, exponent markers and
  signs, and type suffixes cannot touch a separator.
- A lowercase `f32` or `f64` suffix requires a complete floating literal.
  In particular, `0x1f32` is an integer and `0x1p0f32` is a float
  (HUC0 specification section 3.2).
- Comma-separated lists allow one optional final comma, including constructor
  initializers, enumerators and case values. Empty lists have no comma.
  Line breaks do not change whether a trailing comma is accepted.
- Conditions and loop headers retain parentheses. Control-flow bodies require
  braces, including single-statement bodies; `else if` chains are allowed.
- `for (initialization; condition; updates)` accepts one `let` binding or
  expression in its initializer, one condition expression, and an ordered
  comma-separated update list. All three clauses are optional; a missing
  condition means `true`. The binding is loop-local and the body is a nested
  scope. Updates run after body cleanup on completion or `continue`
  targeting this loop. An exit leaving the loop skips them. Each update is a
  separate full expression. This introduces neither a general comma
  operator nor a range-based loop.
- Semicolons, explicit `return`, and `//` comments remain. Interpolation,
  implicit returns, and additional declaration spellings are out of scope.
- The [formatting guide](formatting.md) defines the default style, not compiler
  acceptance. Operator spacing, indentation, and line width are not grammar.

A canonical formatter is future tooling, not a prerequisite for either
implementation route.

### 5.10 Inheritance and virtual methods

HUC0 specification section 4.10 gives the rules. In short:

- A structure has at most one base. The base is marked `[base]` or
  `[virtual]`, and it is laid out as a first field, at offset 0.
- A plain hierarchy has no table pointer, no table, and no dispatched call.
  A structure marked `[virtual]` holds one table pointer, which its derived
  structures share. The mark is written only on a structure with no base.
- `[virtual]`, `[abstract]`, and `[override]` mark virtual methods, in a
  virtual structure only. The structure body alone decides the table.
- A call on an exact place is direct. Only a call through a pointer to a
  `[base]` structure, or on a borrowed `self` of one, goes through the table.
- A pointer converts to a base pointer by itself, at the same address. A
  value needs `as<Base>(value)`. For an Advanced value the cast destroys the
  derived part first and then relocates the base part.
- Whole-value operations through a base pointer act on the base part. This
  slicing is allowed and unchecked. Building a value sets the table pointer
  of the structure being built. Assigning to a live base part keeps the
  table pointer of the object.
- `drop_at` through a base pointer is a direct call that cleans up the
  base part. It is dispatched only when the base marks its `drop` as
  `[virtual]`.
- Construction goes base first, and destruction goes derived first. While a
  structure's `init` or `drop` runs, virtual calls reach its own methods.

- No member names the base part. A call names the base by its structure, as
  in `self.Base::method()`, and binds to that structure's version with no
  dispatch. The first entry of an initializer list may be the base entry,
  an expression with no name. The base part of a named object is reached
  through `as<mut Base*>(&object)`, and the root checks look through that
  cast.

Nothing here needs run-time type information or a new linker
feature. Architecture section 13.8 describes the lowering.

### 5.11 Function values

HUC0 specification section 4.11 gives the rules. In short:

- `fn(A, B) -> R` is a plain function type. A value holds a code address,
  and it is Basic and nullable. A function's name is a value, with no `&`.
- `Type::method` is a function value whose first parameter is the receiver.
  A free function with the same parameter list has the same type.
- `fn [virtual] (mut S*, A) -> R` holds a virtual method's slot, in 32 bits.
  A call through it dispatches on the receiver that is supplied later. The
  type needs only the name of `S`. Every virtual call needs its definition.
- A virtual method name is contextual: a plain destination takes the named
  structure's implementation, and a `[virtual]` destination takes the slot.
  `as<F>(name)` gives the name its type where no destination does.
- Function types do not convert to each other. `ptr_as` converts between
  plain function types, and a call through the result is defined when the
  two types differ only in pointers.
- `fn [callconv(c)] (...) -> R` is the type of a C function pointer.
- A function value holds no object and captures nothing.

Architecture section 13.9 describes the lowering, and section 13.6 of this
plan lists the tests.

## 6. HUC1 staging rules

### 6.1 Number meaning

The numbered keywords are indivisible. Use `fn1` for builders,
`let1` for compiler storage, `import1` for compiler-only access and
`if1`, `for1` and `while1` for compile-time control flow. Angle lists declare
and select families. Use `@` to request compiler execution and `#`
to call a builder or insert code. Reject `struct1`, suffix-2 spellings
and parenthesized generic binders.

### 6.2 Generic families

Families put the name before the angle list. A builder with no
written angle header has an implicit empty one. Each binder uses
`name: Type` or `name: auto`. Reject `mut` on a binder name.

The primary forms are:

```huc
struct Stack<T: auto> {
    ...
}

fn convert<T: auto>(mut value: T) -> T {
    ...
}

let value<T: auto> {
    let value: T = T();
}
```

Partial specialization adds a second angle-bracket list for the pattern.
The body follows the completed header, with no declaration-level condition:

```huc
struct Stack<T: auto><T*> { ... }

fn convert<T: auto><T*>(value: T*) -> T* { ... }

let value<T: auto><T*> {
    let mut value: T* = null;
}
```

Full specialization uses an empty binder list followed by a concrete pattern:

```huc
struct Stack<><Widget> { ... }
fn convert<><Widget>(mut value: Widget) -> Widget { ... }
let value<><Widget> { let value: Widget = Widget(); }
```

Requests use angle brackets:

```huc
let stack: Stack<i32> = Stack<i32>();
let result: i32 = convert<i32>(input);
use(value<i32>);
```

`<` and `>` are separate tokens. When the parser cannot tell whether they
form a family request or a comparison, it keeps both possibilities until name
resolution can decide.

Declaration headers are simpler: after the name, `<` starts a deferred family.
The first angle list always declares binders; the second is an optional pattern.
`<>` alone is a zero-binder primary, `<><i32>` a full specialization, and
`<T: auto><T*>` a partial specialization. Parenthesize `<` and
`>` comparisons inside angle-list values or defaults. These declaration choices
do not need name lookup. Keep generic bodies deferred until needed.
Diagnose declaration `<T>` with a hint for `<T: auto>` or `<><T>`. Calls keep
one optional argument list: omit it when arguments are deduced/defaulted or
there are no binders. `f()` and `f<>()` must select the same zero-binder family.
Zero-binder type and variable requests remain `S<>` and `v<>`.

### 6.3 Binders and deduction

`T: auto` binds a compile-time entity whose kind is inferred from use. A binder
used in a type position must hold a type. Typed non-type parameters use normal
types:

```huc
struct Buffer<T: auto, N: usize> { ... }
```

A primary may give trailing defaults to its leading binders.
Specializations cannot introduce defaults. A final
[`Types: meta::Args`](huc1/huc1-specification.md#variadic-families)
binder takes zero or more types or eligible values. The list has
no default or storage. A final `args: Types` takes one parameter
per entry and requires types throughout. Add [pointer levels](huc1/huc1-specification.md#pointers-to-list-entries)
to each entry for `Types*` and its variants. Resolve each `mut?`
permission independently. Use values in `fn` and captures in `fn1`.

[Expand known lists](huc1/huc1-specification.md#forwarding-arguments)
before checking arity, deducing binders or ranking overloads. A
list can supply both leading and variadic arguments, including in
angle requests and C calls. Use the same expansion for function
types. Preserve each entry's binding and source position. An empty
list contributes nothing.

Bind the leading angle arguments from the left. Any remaining entries
supply the [entire list](huc1/huc1-specification.md#deducing-a-list).
Otherwise deduce it from the primary alone. For a capture, use its
represented type (section 6.8.1). Collect types before resolving
contextual operands. Independent deductions must agree in length
and type. Supply undetermined binders explicitly. Check the expanded
header for missing or extra operands.

Deduce a `let` with one unnamed binder per `auto` in its type.
Apply the same rules to a named binder and each entry of a
parameter list once its length is known.

Select a structure specialization before considering its inits. HUC1
has no deduction guides. A [generic factory](huc1/use-cases-and-examples.md#451-factory-functions)
uses its parameter types to deduce its result's arguments. A
builder can insert direct fieldwise construction when forwarding
a value through a parameter would require relocation.

Choose one permission per `mut?` position in the expanded header,
including a borrowed receiver. For a direct call use the corresponding
arguments. For a function value, require an expected type for permission
selection only when at least one choice remains. Otherwise its type
can supply a deduction to an enclosing call.

Resolve `mut<args[i]>` through the selected parameter, just as for
its expanded name. Evaluate the index once when reached. Resolve
a computed `mut<E>` when preparing the type that holds it. Resolve
`type_of(expression)` without evaluating the operand (HUC1
specification sections 5.2.1, 5.13 and 5.14).

### 6.4 Specialization selection

Allow one primary per family in its scope. A `fn` name
can have overloads or a generic family. Either can share its name
with one `fn1` family. Select the group by spelling, before deduction.
A builder specialization uses `fn1`. A function or builder
specialization preserves the expanded parameter forms and types,
including any caller block requirement.

Declare structure families and builders at module scope. Generic
functions can also be members. Variable families can also appear
inside functions and nested blocks. They cannot be fields.

The primary must precede its specializations. Every specialization
must be declared in the primary's namespace, in an owning file: the file that
declares the family, or a file that declares a type in the pattern when no
binder comes before that type in a left-to-right reading of the pattern,
including nested arguments. Another owning file uses specialize with the
canonical module name; the family must be `pub`. When a file finishes,
check its specializations against the same family's specializations in the
files it depends on: two that can match one request, with neither more
specific and no specialization for exactly their overlap, are an error in
that file. A specialization must also precede every request whose selection
it would change, by being chosen or by making the choice ambiguous; declaring
one afterwards is an error. The
[compilation model](huc1/compilation-model.md), section 9.5, explains these rules.

Any family may be requested from an importing source with a caller-defined
type; no reverse import is required. A concrete definition keeps its family's
namespace. Its
body is checked in the file that wrote the selected definition: the family's
file for the primary, or the owning file for a specialization, with that
file's imports, aliases, private declarations, and `#` ownership. Flattened
HUC0 uses canonical references and namespace sections. Module-level
generated output uses the anchor of its own declaration (section 6.11). A
caller's private type may be an angle argument, because the family never
names it.

Reject `meta::Args` and all three special builder forms as type
or value arguments. Include each list's length and ordered entries
in the key, plus the permissions chosen after expansion. Exclude the
types of operands before conversion.
A value must be Basic with no data pointer. Check each part recursively,
including a virtual structure's table pointer and every union
member. Apply the same rule to `auto` when it binds a value. Types and
families keep their own keys. Ordinary arguments remain independent
of this test. Follow [HUC1 specification section 1.11](huc1/huc1-specification.md#111-identity-recursion-and-determinism)
for conversion and comparison.

Select the declaration in three steps.

1. Match the expanded arguments against the fixed and variable
   parts of the structural angle pattern.
2. Bind pattern variables.
3. Choose the unique structurally most-specific matching candidate.

An exact/full pattern outranks a partial pattern. A more constrained structural
pattern outranks a pattern that accepts all of its matches. The primary is the
fallback. Declaration order never breaks a tie. Equally specific or
incomparable matching candidates are ambiguous. Selection executes no user
conditions. After selection, `if1` inside the body may choose an implementation
or report an invalid request with `meta::error`. It cannot ask selection
to try another candidate; an error in the chosen body remains an error.

Patterns support C++'s structural forms: concrete types and values, binders,
pointers whose `mut` must agree, family applications, array suffixes `T[N]`,
repeated binders that match only identical arguments, and family binders such
as `C<T>`. Ranking stays "matches a strict subset". Constraint-based and
substitution-failure forms are not supported.

A final list binder in a pattern matches the remaining entries.
Allow it in a nested type and at the end of a function parameter
pattern, including an empty remainder. Only a primary whose sole
binder is a list accepts `<><>`. Check overlaps before any request
is needed, under the same strict subset rule.

HUC intentionally applies partial specialization uniformly to structures,
functions, and variable families. This is inspired by C++ partial
specialization but does not copy C++ substitution failure or its restriction
against function-template partial specialization.

### 6.5 Deferred bodies

An unselected `if1` branch, zero-iteration compile-time loop body, or unchosen
family body is not lexed or parsed.

A dedicated delimiter scanner only locates the matching outer `}` while
recognizing:

- nested braces;
- quoted strings and character literals;
- line comments;
- block comments.

The compiler must not report token, name, or type errors inside a skipped
body. It may report only that it cannot find the body's closing delimiter.
If a body is selected, it is then lexed and parsed normally.

### 6.6 Generic variable families

A generic `let` always has a selection block, for primaries (including `<>`)
and partial/full specializations alike. The outer header has only the family
name and angle lists after `let`: no attributes, `mut` on the name, type, or
initializer. There is no direct-declaration or implicit-name shorthand.
Every selected path must leave:

- exactly one ordinary runtime `let`;
- with the same identifier as the family;
- with no other program declaration or statement.

A generic `let` selection body permits compiler setup and compile-time
control flow. Forbid code insertion there so exactly one variable remains.

Attributes belong only to that inner `let`. Evaluate and check them
when it is reached, with the family binders and earlier compiler locals in
scope. The ban on insertion also covers `#` in its attribute list.
There is no outer list to merge.

Different specializations may choose different:

- value types;
- values versus raw-pointer forms;
- pointee permissions;
- slot mutability;
- attributes;
- initializers.

Generic `let` is permitted at module and function/block scope but not as an instance
field. Every statically requested specialization is emitted at the family
declaration site. A function-local specialization therefore initializes on
each runtime execution that reaches that declaration; no lazy runtime flag is
introduced.

### 6.7 Compile-time control flow

`if1`, `for1`, and `while1` execute while HUC1 prepares code and are allowed at:

- module scope;
- structure/type-body scope;
- function scope;
- nested block scope.

At module or type-body scope, output must be declarations or members
valid at that insertion point. At function/block scope, program declarations
and statements are allowed.

A selected module/type body may also contain ordinary compiler-only
expressions and control statements, such as updating a `let1` loop index.
Their operands must be compiler-available and the statements erase. The
selected-body parser uses the inherited module, type, function, or block
context; skipped bodies remain opaque.

`for1` uses the same three-part header as `for`:
`for1 (initialization; condition; updates)`, with `let1` instead of `let` for
a header declaration. Its binding is initialized once and scoped to the loop;
it creates no runtime scope or storage. Clauses execute at compile time; an
omitted condition means `true`, and updates form the same ordered expression
list. A predeclared compiler variable remains valid too. `while1` reevaluates
a compiler boolean. Both compile-time loops are bounded by interpreter resource
limits, and a zero-iteration body remains opaque. Neither `for` nor `for1` has
a range-based form; `in` is not reserved.

During compiler execution a function can use `if`, `switch`,
`goto`, `for` and `while`. Ordinary `for` uses plain `let` for a header
binding, including in selected module and type bodies. HUC therefore
has no `if2`, `for2` or `while2`.

### 6.8 Unified declarations and compiler storage

An angle header on `fn` or `struct` defers the definition, even
for empty `<>`. Closed enums have no family header. Defer every
`fn1` body. Use `let` for fields and working locals. Use `let1`
for compiler storage, never for a parameter.

Reject `meta::Args`, `meta::Block`, `meta::Name` and `meta::Code` in fields,
containers, arrays, pointers and all specialization arguments. Apply
the restrictions after resolving aliases, defaults, patterns and
deduced types. The builder header can use the three special forms
under section 6.11. A `fn` cannot take or return them.

A `let1` is typed, scoped compiler storage. A module-level declaration has one
identity with values in each importing module's compiler state. A function-local
one has a lifetime per preparation or call. Compile-time code can assign a
`let1 mut`, including an imported one, subject to existing staging and mutation
rules. Ordinary evaluated functions retain HUC1 specification section 4.1's
restrictions on naming mutable compiler storage; they may modify objects
through received pointers.

Each module begins from its own ordered dependencies, not its importer's state.
Merge completed imported states by logical object identity, with the later
whole-object value winning even if unchanged. Pointers, structures, and
allocations follow the same rule. Writes affect only the current compiler
state, and compiler calls inherit that state. Completed dependencies remain
unchanged. No separate configuration syntax or type category is required.

Reads made during preparation are fixed into the prepared body; executing
compiler code reads current values. Program definitions and canonical types
are prepared using their defining module's state, not requester overrides.
Compiler calls use the caller's current compiler state. A change by an importer
does not regenerate a program body or change its name.

Each late program definition gets a fresh view of its defining module's
completed state, including when requested inside another preparation. Compiler
calls within a preparation share its view. A module-level object absent from
the current compiler state may be read from its declaring module's completed
state, read-only. Do not borrow from unfinished modules or bypass existing
lifetime records. Borrowed entries are not merged or cleaned up as locally
owned values.

A function-local `let1` lives through preparation of a program body
or through the entire compiler call. Save completed module
states through translation. After output, clean each in a private view, in
reverse module-processing order, with reverse initialization-order cleanup of
its remaining live values and leak checks. Cleanup cannot change other saved
states. State merging itself invokes no `copy` method or `drop`; actual HUC
assignment and destruction still do. Redeclaring a `let1` remains an error.

Register headers and select specializations without opening the
bodies. Queue generic functions and methods for the program until
the end of the requesting file. Each compiler call prepares a fresh
compiler body, repeating its insertions and other compile-time work.

Check non-generic user functions when encountered, even if uncalled. Check
non-generic methods defined in the structure after the closing brace of the
type. Resolve jumps within each prepared body. Every use needing a complete
type requires it then. Only the two early property answers are verified later
(HUC1 specification section 5.3).

Compiler code can call a `fn` directly (HUC1
specification section 4.1). Value operations must compute the same
answer as in the program or fail. Compiler state and
`meta::for_program()` can select different behavior. The compiler
does not prove the branches equivalent. Support every scalar type,
including `c8` and floats, Basic and Advanced
structures with constructors, methods, `copy`, relocation, and `drop`, pointers
to compile-time objects, raw storage with `init_at` and `drop_at`, and
compile-time allocation (HUC1 specification section 4.3).
Locals in the function retain their `let` spelling and use
evaluator-owned storage during the call.

Check executed operations transitively. Untaken ordinary branches remain
normally parsed and type-checked, but do not execute unsupported operations.
Reject runtime-storage access, naming `let1 mut` from a non-generic function,
foreign or native calls, untracked external effects, and observing numeric
addresses. Reject undefined operations, including null or dangling pointer
access, out-of-bounds access, a read of unwritten data and use of an
empty slot. Target arithmetic,
strict IEEE floating point, and evaluator limits determine results and
diagnostics; failed evaluation never falls back to runtime.

### 6.8.1 Values and captures

For `fn` compute argument values. For an expression parameter of
`fn1`, determine the operand's type without evaluating it. This
includes literals and calls with no program inputs. Process
arguments from left to right.
Preserve explicit `@` results and angle arguments. Keep unresolved
execution in the operand. Apply ordinary literal context and
require exact types and pointer permissions, including `mut?`
selection. Capturing an operand creates no object to move or
destroy. Reject `mut` on the capture's name.

Fix existing compiler values at capture, including locals of a
running builder. Reject a value without a HUC0 spelling of its
own type. References to the parameters and locals of a body
being prepared retain their declarations. Reject a hidden or
out-of-scope declaration at insertion. Store source origins and
C type facts. Look up plain generated names and caller block
names at the insertion.

Forward an incoming capture unchanged during execution.
`type_of(x)` reports the represented type. `meta::expr(x)` returns
a read-only view of the parenthesized spelling. Reject premature
inspection, storage, address-taking, ordinary value use and calls
on the represented object. `$x` supplies the parenthesized operand.
Only a use retained in the program requests a printed definition.
Each inserted use can repeat effects. Generate a local to evaluate
once and use ordinary cleanup for any owner.

See [HUC1 specification section 1.7.1](huc1/huc1-specification.md#171-values-and-captures).

### 6.9 The `@` operator

`@` evaluates an expression in the compiler even when the surrounding
code runs in the program. It never forms part of a type.

Inside `@`, compile-time control flow, `let1` initializers and compiler calls,
ordinary calls need no further `@`. A builder always needs `#`.
During preparation, `@` cannot read the body's ordinary parameters
or locals. An inner `@` in a capture forces just that part.

A standalone `@expression;` needs `void` or `never`. A compiler
call inserts nothing into its caller. Intrinsics such as
`meta::for_program()` use the current preparation. Module actions
are braced `#` items (section 6.11).

A call to a generic `fn` in the program requests a program body.
An `@family<arguments>(...)` call runs in the compiler. Only a
materializable result can enter HUC0.

Track the two uses separately. A later program call still needs
a printed definition even after a compiler call to the same
specialization. An unrequested family body stays deferred.
Print non-generic user functions even when uncalled. A later
optimization can remove unused functions.

Prepare a compiler body for each call, then bind and run it with
that call's arguments. Repeated calls run again. Program bodies
and compiler bodies both accept local insertions. Only preparation
of the program can publish module declarations. Completing a
compiler call leaves any future program request independent.

### 6.10 Imports

HUC1 has two import forms, and `pub import` also re-exports the module.

```huc
import app.data;
import1 app.schema;
pub import app.shapes;
```

Keep `module` and `import` syntax. Each source file is a module with its own
namespace, lookup environment, and private declarations; modules are not
separately compiled. `import` exposes a module's `pub` declarations of every
kind under their staging rules; process the imported source at its first import
in deterministic depth-first order, then resume the importer with its lexical
context restored. A source is processed once per translation unit; a later
import from another file merges its completed state without repeating
declarations or execution. `import1` gives compiler-only access to
the same public names. An ordinary `pub import` re-exports its module.

Bind the [compiler interface](huc1/huc1-specification.md#21-bootstrap-boundary)
as `meta` before imports, including for inserted code. This creates no
import edge or module state to merge. Reserve `meta` and `std` as
module roots and top-level names in HUC1. Provide `std` through `import`,
alias, re-export and `import1`. Neither supplied module uses project search
paths. Emit only the needed runtime dependencies of `std`, including functions.
Keep its C unit private and record its inputs for independent lowering.

Each file has one import block, directly after its first `module`
declaration. Importing one module twice in a file, by any form or alias, is an
error, and `as _` binds no alias. The visible source modules are the file's own
module, its direct imports and modules reached through `pub import` edges. Only
`pub` declarations of other files are visible. A later namespace section may
reopen only the file's own namespace. Foreign specializations use the
specialize prefix. A module saves its completed compiler state for importers to
merge without changing it (section 6.8). The [compilation model](huc1/compilation-model.md) explains these
rules with examples.

A root and its imports form one translation unit. Both import forms disappear
from flattened HUC0. Repeated `module name;` sections select or reopen naming
scopes, preserving generated placement across namespace boundaries; canonical
`a::b::name` references replace imported aliases. The first section names the
root. Original and imported sources retain their own buffers and locations.
The same namespace-section grammar is accepted by the standalone HUC0 parser;
no general `namespace` keyword or private bundle format is needed. `lower`
reads that root under HUC0 rules: root namespaces are unrestricted
and privacy is per file.

Import cycles are rejected with the complete cycle path.

### 6.11 Builders and insertion

Index `fn1` with a single identifier and no receiver or written
result. Require a `meta::Code` result on every returning path.
Reject fallthrough. Register a matching primary forward as for
any function family. Only a visible module or import alias can
qualify a call. A builder has no function value.

1. **Prepare.** Resolve every `$identifier` in selected braced
   code, including nested substitutions and branches skipped during execution.
   Keep unselected source compile-time bodies opaque.
2. **Construct.** `meta::local { … }` builds a fragment. Keep
   incomplete items with balanced braces. Snapshot names, quoted
   bytes and typed numbers. Keep token boundaries, resolved bindings,
   origins and the caller block requirement through copies, assignment
   and splicing. Join a name ending only within one fragment.
3. **Insert.** A standalone `#f();` inserts here. In an expression
   `#f()` produces a fragment. End the call at `)` so `render()` can
   inspect the result. Support saved fragments, parenthesized choices
   and `#meta::local { … }`. Reject discarded fragments.

A `meta::Name` argument is a name literal or an unchanged incoming
name. Its `str()` makes an owned string. In an executing builder
validate and copy one identifier from a `std::StringView` with
`let id: meta::Name = meta::Name(view);`. The fixed local permits
only substitution.

A header declaring `meta::Block` first requires `: { … }` at
insertion. Preserve the requirement even for empty fragments.
Check the header before invoking a builder directly. At each reached
placeholder, parse a fresh copy of the braced span with its imports
and positions. Zero uses keep the block opaque. Reject forwarding
through another call or a nested literal, even after repeated splices.
A `meta::Code` parameter accepts only a fragment needing no block.

Only preparation of the program may publish declarations through
`#meta::module { … }` or `#meta::module_before { … }`. Each ends
at its closing brace. Neither takes a caller block. A builder can
return a fragment containing actions. Construction publishes nothing.
Follow the [anchor rules](huc1/declarations-and-preparation.md#34-generated-code).

- A function, or a method's explicit or implicit `impl`, anchors its module
  output. A structure anchors the compile-time items in its body and in its
  generic `impl` blocks. Queued bodies use their positions at file end. A
  module-scope action anchors itself. Publish after-output when the anchor
  completes.
- Publish before-output as soon as the site runs. No module code can be
  generated while processing that output. A body queued there can
  generate module output later. Local generation remains allowed.
- Parse generated HUC1 in the receiving scope. Keep compile-time constructs,
  families, `specialize` and `impl`. Reject generated imports, C blocks
  and foreign module sections. Enforce resource limits.
- Preserve bound identities, canonical written paths, site ownership,
  ordinary privacy and the original aliases of a caller block. A
  foreign specialization cannot add ordinary declarations there.
- Reject module actions reached in a compiler body. Pending names
  cannot satisfy earlier references. Keep ordinary late names local to
  their preparation and check later specializations and `impl` blocks.
- Print resolved targets; never redo lookup after moving a definition.

Publish module declarations once per program definition in a translation
unit. Distinct insertions and compile-time loop iterations
within that preparation all remain. A generated module declaration
can be shared only for identical tokens and bindings in the same
namespace and lexical context. Preserve each origin, verify the C
requirements and compare any positions actually read. Never share
a generated `let1`. Retain spans and insertion, anchor, import and
call chains. A compiler call uses only declarations available at that
point. Its private work never satisfies a later program request.
Keep recursion tracking and program publication separate from call
results. Compiler state never enters name mangling.

`meta::error(message)` takes one compiler-known literal string or
`std::StringView` and returns `never`. Build a dynamic message with
`std::String.append` and `append_number`, then pass its view. At a
reached error report the message, operation location, request site and
compiler call chain, including specializations.
Unselected compile-time bodies and branches skipped during execution never
execute the call. Use `if1` with `@meta::error(...)` to validate a selected
body's angle arguments. An error ends the request.

Bootstrap HUC does not include:

- `gen`;
- `gen_global`;
- `quote`;
- `parse_huc`;
- structural syntax objects.

The only public operation on a fragment is `render()`. It returns
a fresh `std::String`. Render the placeholder spelling, never the
caller's statements. Text cannot become code.

### 6.12 Declarations that HUC1 adds to a structure

HUC0 adds no `init` and no `copy`. When a structure of HUC1 source
completes, HUC1 adds up to three declarations to it
(HUC1 specification section 5.15):

- a fieldwise init with one parameter for each named field that has no
  declaration initializer and no `[noinit]`, when the structure has no
  base. No parameter has `mut`, and a field of a non-relocatable type gets
  its parameter too;
- a fieldwise init with the receiver alone, when every named field has a
  declaration initializer, is marked `[noinit]`, or is mutable and can be
  default-initialized where it stands, and the base part, if any, can be
  default-initialized. A field that `pack` leaves under-aligned cannot be
  default-initialized when that would run an `init`
  (HUC0 specification section 4.9.5), so this needs the layout;
- a fieldwise copy, when the structure is Advanced on its own, declares
  neither `copy` nor `drop`, is neither `[nocopy]` nor explicitly
  `[norelocate]`, and every field and the base part can be copied.

A structure that declares any `init`, or an Advanced `[noinit]` field,
gets no init added. Exclude all three special builder forms from
implicit declarations. Decide each specialization independently. Treat the
added declarations as ordinary ones for init selection, evaluation,
type queries and constant initializers. Print them whole at the end
of the structure after one `// generated` line. HUC0 checks that text.

## 7. Future compiler library boundary

Register `meta` and the supplied library provider before user modules.
Keep the [bootstrap interface](huc1/huc1-specification.md#21-bootstrap-boundary)
and library sources available for navigation and validation.

Defer reflection until the compiler has working declaration indices.
Keep `@this` reserved and diagnose it during bootstrap. Choose the
first public queries from concrete uses. Record their dependencies
and preserve identities for the translation (HUC1 specification
section 2.2).

## 8. Compiler organization

HUC0 and the driver use C++20 and the pinned LLVM and Clang
libraries. HUC owns evaluation order, construction, relocation and
cleanup. LLVM optimizes the lowered IR and produces machine code.
[`huc_clang`](../src/clang/) reads C blocks and supplies target
declarations, layouts and calling conventions.

Keep the [library boundaries](compiler-architecture.md#4-compiler-libraries-and-dependencies)
and [client tests](../tests/unit/Client.cpp) in step with the
CMake targets. HUC1 will reuse the parser, checker, HIR, MIR and
C integration. Its interpreter will execute final MIR independently
of the LLVM backend. The HUC0 compiler must remain usable on the
written output alone.

## 9. Public compiler interfaces

The [public headers](../include/huc/) define the HUC0 API.
[Architecture section 4.2](compiler-architecture.md#42-public-compiler-interfaces)
maps the existing requests to their results and sketches the HUC1
interface. Keep inputs explicit, result ownership clear and
diagnostics structured.

Acceptance:

- Staging receives target settings, C settings, and compiler resource limits,
  and returns source plus origin/dependency sidecars.
- Lowering receives handwritten inputs or staged source with its dependency
  record, plus backend optimization and emission options.
- One optimization level serves C and HUC code. Staging records it with the
  complete C configuration. Lowering accepts another level only when C code
  sees no difference: levels 1 to 3 replace each other, and a change between
  level 0 and a higher level is an error.
- Conflicting explicit C settings, a changed C configuration, or changed
  dependencies are errors.
- Linking stays in the driver, with explicit libraries, extra objects, and
  target startup files; it is not part of `huc0_compile`.
- Ordinary source and toolchain failures are diagnostics. Compiler bugs use
  the separate internal-error path described in section 12.

The driver commands are:

```text
huc lower <root.huc0> --out-dir <llvm-dir>
huc stage <root.huc1> --out-dir <huc0-dir>
huc build <root.huc1> --out-dir <build-dir>
```

`stage` may be implemented before native lowering, or both commands may grow
together. `build` chains them through files, then emits and links object code;
it does not use an undocumented AST shortcut. A command not yet implemented
for the selected release subset reports that limitation explicitly.

## 10. HUC0-to-LLVM workstream

### 10.1 Exit result

The HUC0 compiler accepts a root with acyclic imports or one file
with module sections. For `module app.main;` and an output directory
of `build/llvm`, the [driver options](building.md#compile-a-program)
select the following artifacts.

| Path | When written |
|---|---|
| `build/llvm/app/main.ll` | Every successful lowering |
| `build/llvm/app/main.huc.map` | By default, omitted with `--no-source-map` |
| `build/llvm/app/main.bc` | With `--emit-bc` |
| `build/llvm/app/main.o` | With `--emit-obj` or for linking |

One HUC translation unit produces an LLVM module with deterministic symbols
for namespace-qualified concrete declarations; HUC1 overloads have distinct
names. Source imports do not create object-file boundaries. The target triple
and data layout are explicit.
Object emission uses LLVM; linking is a separate driver step. Neither generated
C headers nor an external C compiler is part of HUC lowering. The Clang library
embedded in the compiler compiles C blocks.

### 10.2 Increment A: project and source infrastructure

Implement:

- CMake C++20 targets for the compiler and driver;
- source buffers and stable source IDs;
- UTF-8 byte-position tracking with ASCII identifiers initially;
- line/column lookup;
- structured diagnostics with stable codes, named arguments, and primary
  and secondary spans. Generate the shared C++20 message table from
  [Diagnostics.td](../include/huc/common/Diagnostics.td) using the
  [documented commands](README.md#diagnostic-messages).
- strong typed IDs across pass boundaries;
- a separate internal-error reporter with pass/item/origin context;
- host nesting guards for recursive compiler operations;
- module-name to path resolution;
- import search paths;
- acyclic import graph validation;
- deterministic depth-first import traversal, processing each source once,
  through a module-loading table;
- namespace sections, alias binding, and restoration of importer context;
- one import block per file, duplicate-import diagnostics, `as _`, and
  re-export edges from `pub import`;
- one `lower` input model for handwritten and generated roots; imports are
  followed when present, and only the root may open foreign namespaces.

Acceptance:

- the driver loads the root and imports as one translation unit;
- missing modules, cycles, late imports, and duplicate imports have useful
  diagnostics;
- top-level `#include`, `#define`, and `#if` are rejected in HUC0, in the
  root and in imported modules; a directive cannot introduce or hide an import;
- repeated runs produce byte-identical dependency order.

### 10.3 Increment B: lexer and parser

Implement one hand-written lexer and recursive-descent/Pratt parser, shared
by both compilers. An explicit language switch admits staged syntax only
in HUC1 mode. Reuse literal/comment scanning in the deferred-body scanner.

Cover:

- module sections, one leading import block, `pub import`, and `as _`;
- `pub` before top-level declarations;
- name-first `let name: Type` declarations and `mut name: Type` parameters;
- type aliases;
- C blocks, scanned as C tokens to their closing brace and kept verbatim;
- keywords read as names after `::`, `.`, and `->`, and parenthesized pointer
  types such as `mut (mut c8*)*`;
- `struct`, with an optional base clause such as `struct Circle : Shape`;
- the reserved word `union`, an attribute-free forward declaration
  and a definition with one or more `let mut` members. Only `align`
  is valid on the definition. Members take no attributes;
- `enum` with a required representation and nonempty list, qualified
  aliases, checked offsets and the `enum_as` type-operand intrinsic;
- a single `label name:` prefix on an ordinary statement, `goto name;`
  and `switch (selector)` with braced `case` arms and an optional final
  `else`. Keep `default` an identifier. Allow one optional label name
  after `break` or `continue` in function bodies.
- `fn`;
- `init` and `drop`;
- `T*` and independent uses of `mut` on the name and in the pointer type,
- required braces for control-flow bodies, including `else if` chains;
- C-style `for` headers with a loop-local initializer binding and an ordered
  update list; reject declaration lists and a general comma operator;
- optional numeric digit separators and consistent optional trailing commas;
- expressions and precedence;
- constructor syntax;
- interleaved pointer and array suffixes, array literals with optional trailing
  commas, literal counts, and concrete type operands of casts/layout queries;
- `source_file()`, `source_line()`, `staged_file()`, and `staged_line()` as
  ordinary calls with no arguments;
- explicit local types; reject `auto`, `is_*`, `++`, and `--`;
- leading-zero octal, including rejection of invalid digits;
- attribute lists after `struct`, `union`, `fn`, `let`, `if`,
  `else`, `case`, `while` and `for`, and before parameters. HUC0
  accepts integer literals and option names. Reject layout
  expressions in HUC0 counts and `align` arguments;
- the stop at the first error (architecture section 4.3).

The lexer emits individual `<` and `>` tokens and indivisible numbered keyword
tokens, even though HUC0 rejects numbered forms.

Acceptance:

- every normative HUC0 example parses;
- AST dumps are deterministic;
- generic declarations use angle binders and partial/full patterns, with the
  body immediately after the header; declaration-level `if1` conditions are rejected;
- a zero-binder primary `fn f<>()` stays deferred; non-generic `fn f()` does not;
- accept `fn1` only as a module-level builder in HUC1. Reject `struct1`,
  parenthesized generic binders, suffix-2 words and missing first angle
  lists on full specializations.
- malformed inputs produce multiple useful diagnostics without crashing;
- HUC1-only syntax is explicitly rejected as unavailable in HUC0;
- old declaration spellings, malformed separators, empty comma items,
  and unbraced control-flow bodies receive syntax diagnostics;
- spacing and indentation choices do not change acceptance when tokens remain
  the same; a formatter is not needed to parse the examples.

### 10.4 Increment C: names and types

Implement the shared forward-reading checker of
[architecture section 6](compiler-architecture.md#6-semantic-analysis).
HUC0 feeds source items. HUC1 feeds selected or inserted items in their
source environments. Resolve ordinary names at the point of use.
Check each object use and each layout query where it appears. Resolve
the entire `offset_of` path at that point. Keep each C operation's
original C view.

In HUC0 register fields and headers first and compute the layout. Then
check field defaults in field order and method bodies in source order.
An initializer target in the structure must be an earlier field. Defaults,
entries and bodies see all members. A method or static function may have one
forward in the type or its `impl` blocks. Preserve the binding across
declarations and definitions for editor and debugger queries.

Implement:

- declaration identity, completion, overlapping layout and zero
  member offsets for native unions. Apply the enclosing packing
  constraints and reject a native union in C signatures;
- target-aware constant evaluation after typing. Preserve symbolic
  addresses, per-step bounds, permissions, alignment and storage
  duration. Reserve a global's identity for address-only self-links;
- module, type, function, field, parameter, and local scopes;
- one global declaration registry with a separate lookup environment per
  file: visible modules, `pub` checks, and namespace-section ownership;
- declaration-before-use for ordinary HUC and C names, with forward
  declarations; each C entity as C knows it at the point of use;
- labels in a separate namespace, resolved throughout their prepared
  blocks, with checks for scope, shadowing and skipped bindings;
- nominal enums with target-checked values, aliases and a record of
  each original name. Check switch coverage by distinct converted
  values and preserve the qualified names in the emitted program;
- canonical built-in, structure, and raw-pointer types;
- canonical array types keyed by element type and count, target layout
  validation, category inference, and automatic element cleanup;
- canonical type aliases and alias-cycle diagnostics;
- explicit local-type checking;
- constant `size_of<T>()`, `align_of<T>()` and `offset_of<T>(.field)`,
  checking types and dotted field paths without evaluating a value;
- `bit_as` eligibility and equal target sizes. Preserve constants
  when all source bits are available at translation;
- the four source-position intrinsics, folded at the name token of the call
  with the module-based file name (HUC0 specification section 3.5); reject
  arguments, address-taking, assignment, and use as a literal token or as a
  function value;
- method receiver permissions;
- constructor obligation checking, over the inits that the structure body
  declares and no others;
- fieldwise inits: match each parameter to a field that is declared above
  the init, in field order, check the init by its own rules, and bind the
  arguments of a call in the fields (HUC0 specification section 4.6);
- fieldwise copies: check the declaration when the structure completes, and
  build the copy from the base part and the fields
  (HUC0 specification section 6.6);
- `c::` names resolved through the embedded Clang, with C types, layouts, and
  link names taken from Clang (section 10.8);
- contextual numeric and array literals with default types, exact literal-only
  integer arithmetic, mixed-type widening, and value-correct signed/unsigned
  comparisons; check literal fits and candidate viability before ranking;
- `usize` and `isize` as aliases of the target's fixed-width types;
- constructor overload resolution using only specified built-in conversions;
- no user-defined implicit conversions;
- built-in attribute checks: unknown names, placement, conflicts, and
  argument ranges;
- hierarchies (HUC0 specification section 4.10): one base marked `[base]` or
  `[virtual]`; the plain or virtual kind of each structure; inherited member
  lookup with no hiding; calls that name their structure; virtual-method tables
  fixed by the structure body; abstract structures; exact and inexact places;
  conversion of a pointer to a base pointer; and `as<Base>(value)`;
- structure layout with `align` and `pack`, explicit alignment through
  fields, and under-aligned field rules; bit-field layout from
  Clang records that preserve natural versus explicit alignment, including
  nested layout descriptions, rather than aligned byte-array replacements.

Acceptance:

- type and name errors point to both use and candidate declaration;
- naming a loaded but invisible module, or another file's private
  declaration, is diagnosed; `main` needs no `pub`;
- `mut` cannot be gained implicitly;
- fixed storage cannot be assigned through ordinary typed operations;
- fixed Advanced values cannot be relocated;
- direct field moves update cleanup state. Indexed moves leave cleanup due,
- `take` requires a place; Advanced `take` also requires writable access and
  a default `init`, while Basic `take` needs neither;
- pointer extraction requires `mut T*` and accepts a fixed pointer binding;
- all constructor field obligations are checked.
- every foreign signature is lowered with Clang's description of the target's
  C ABI.
- both source-position pairs give the line of their own name token and the
  module-based file name, and the build folder does not change them.
- a virtual call on an exact place binds directly, and a derived value is
  rejected where a base value is required.

### 10.5 Increment D: typed HIR and sequenced MIR

HIR records:

- canonical type;
- resolved symbol;
- value use: read, observe, copy, relocate, or place;
- unary `&` of an eligible data place, including pointer slots;
- per-element array construction, array indexing, byte-region object storage,
  `[noinit]` declarations, and folded target layout and type queries;
- explicit raw-pointer/`usize` casts in both directions;
- the source and destination types of a `bit_as` and its single operand;
- source origin;
- explicit conversion selected by HUC.

MIR records:

- ordered temporaries;
- full-expression boundaries and the temporaries belonging to each boundary;
- places and assignments;
- calls and control-flow blocks;
- cleanup state for Advanced places;
- cleanup edges;
- the active flag at run time only where control flow requires it, and
  the statements that set it, which store to that flag and emit nothing
  else;
- whole-source deactivation without clearing source bytes;
- tracked-root versus programmer-managed indirect source cleanup.

Use the three MIR stages and two profiles defined in
[architecture section 11](compiler-architecture.md#11-concrete-hir-and-mir):

- Built MIR makes ordering and places explicit, with `DropIfActive` at every
  required cleanup point.
- Place-state analysis produces checked MIR and reports invalid tracked-root
  uses before runtime constant folding.
- Drop elaboration produces final MIR by removing, making unconditional, or
  guarding each cleanup. Only final MIR reaches the interpreter or backend.
- Runtime-profile MIR contains no compiler-only operations or values.
  Evaluation-profile MIR permits concrete compiler values and registered
  intrinsics, without adding a second lifetime model.

Run the [MIR checker](compiler-architecture.md#113-the-mir-checker)
after each stage in every build, including release builds.
Its final cleanup check independently reconstructs tracked-root states and
checks guards and normal exits, without reusing drop elaboration's answers.

No HUC semantic decision is deferred to LLVM. Foreign ABI lowering is an
explicit part of the backend, separate from HUC lifetime decisions.

Acceptance:

- HIR/MIR dumps expose every relocation and observation;
- argument and operand sequencing is explicit;
- stage and profile violations are detected as internal errors;
- malformed-MIR fixtures exercise the checker independently of the builder;
- tracked-root cleanup is exactly once on every normal exit when user code
  respects indirect extraction and other unchecked lifetime contracts.

### 10.6 Increment E: scalar LLVM backend

Emit:

- an LLVM module with deterministic symbols, target triple, and data layout;
- concrete scalar, pointer, aggregate, function, and control-flow IR;
- a platform entry-point adapter for the root module's HUC `fn main() -> i32`;
- target-correct declarations and direct calls for foreign functions, lowered
  with Clang's description of each signature;
- explicit instruction and parameter-binding order from MIR;
- strict floating-point lowering by default, without contraction or
  reassociation, using ordinary LLVM operations for the fixed default
  environment; relaxed flags require an explicit HUC mode;
- initialization, copy, and drop functions with explicit receivers and final
  destinations where needed;
- correct access to packed fields and bit-fields, required and forbidden
  inlining, branch and loop hints, the access restrictions of `[noalias]`
  parameters, and GPU kernel conventions with launch bounds;
- source-origin sidecars and LLVM debug information as support is added.

HUC permissions, ownership, and lifetime checks happen before LLVM emission.
The type model's layout record is authoritative. Start with aligned byte
storage and byte-offset access for aggregates, and route memory operations
through the alignment/volatile-aware helper of
[architecture section 13.1](compiler-architecture.md#131-runtime-representation).
Later LLVM aggregate representations must preserve and be checked against
the same sizes, alignments, offsets, and strides.

**Facts available to optimization.** The backend must convey the facts
established by HUC semantics, the target ABI and any independent proofs.
A fixed binding or ownership of a resource alone does not establish
exclusive access. Verification of the generated IR before and after
optimization must be accompanied by checks of the source semantics.

- Preserve signed overflow assumptions only for the corresponding
  operations at their HUC widths. Prove any stronger bounds separately.
- Keep unsigned wrapping unless a range proof excludes it.
- Use the same bounds guarantee for
  [indexing and pointer offsets](../tests/execute/index-bounds.huc0).
  Check negative steps, one-past addresses and subtraction of a narrow
  signed index. Prove each intermediate offset introduced by the
  compiler separately. A cast alone proves no bounds.
- Preserve compatible accesses and the `u8` and `c8` byte-access
  exceptions when reasoning about aliases.
- Convey exclusive access and the readable size of the
  [argument slot](huc0/abi.md#41-indirect-argument-storage) only
  for a native, relocatable by-value parameter. A separately
  allocated buffer reached through a field can still have aliases.
- For a native indirect result, enforce the
  [result storage rules](huc0/abi.md#53-storage-for-an-indirect-result)
  at definitions and calls, including forwarding through a function
  value or a virtual method. Section 10.7 covers the lifetime checks.

**Optimization levels.** Follow
[architecture section 13.7](compiler-architecture.md#137-optimization-boundary)
on x86-64 Linux. At `-O1` the [pipeline](../src/huc0/Target.cpp) disables
automatic loop and straight-line vectorization, unrolling and interleaving.
At `-O2` and `-O3` it enables argument promotion for eligible internal
calls and both forms of vectorization. Check the
generated operations and numerical results at all three levels on the
[variable-length loop](../tests/execute/vectorization.huc0) and
[R4](../tests/abi/costs/results.huc0).

Use ordinary `fadd`, `fmul`, and related operations without fast-math flags in
the default mode. Explicitly configure the backend against contraction and
reassociation rather than relying on tool defaults. Constrained intrinsics
are not required for this fixed environment; reconsider them only if dynamic
rounding or observable floating-point exceptions are added. Initially support
targets that can meet the contract. In particular, require SSE2 for an initial
32-bit x86 floating-point implementation, or diagnose that target as unsupported;
do not silently fall back to excess-precision x87 arithmetic or relaxed math.

Even scalar C calls must agree on the target's extension rules for
narrow integers and booleans. Clang classifies each signature through
its `CodeGenABITypes` interface. Apply the classification to calls,
incoming parameters and results
([architecture section 13.3](compiler-architecture.md#133-sequencing-and-calling-conventions)).
Implement ignore, direct, extend and indirect classifications first on
the validation targets. Diagnose other kinds. A direct call must work
without a C wrapper or inlining. A non-returning C call has no normal
successor. Reject `never` parameters. Test calls and returns in both
directions against independently compiled C fixtures.

Acceptance:

- scalar examples pass LLVM verification and compile to objects for the
  selected target;
- execute tests match expected output and side-effect order;
- C ABI tests cover booleans, narrow signed/unsigned integers, pointers, and
  floating-point arguments and results at unoptimized and optimized settings;
- non-returning C calls have no normal fallthrough or cleanup edge.
  An independently compiled C fixture terminates in a child process
  with the expected status.
- strict floating-point tests include a case that would change under fused
  multiply-add and a case that would change under reassociation;
- generated output is stable across repeated builds.

### 10.7 Increment F: relocation and cleanup

Run the automatic state check on built MIR. Resolve exits and
replacement into ordinary, skipped, guarded or partial cleanup. Require a
whole receiver before each user destructor and on borrowed return.
Verify the final instructions independently. Check lifetime evidence
on final MIR, before optimization, in both analysis and compilation.
Only automatic state controls generated cleanup.

Implement:

- structural Basic/Advanced classification, including a `copy` method,
  `[nocopy]`, or `[norelocate]` opting into Advanced;
- `copy` expressions with `copy` methods that have a body and with
  fieldwise copies, plus the internal copyability property that HUC1
  queries;
- `[norelocate]` relocation checks and property propagation;
- `drop` statements, including Basic operands and conditional use;
- `[noinit]` locals, fields, and globals, with the assign-once check for a
  fixed local, and the two statements that set the active flag;
- destroy-first Advanced assignment: the `old` operands, the cleanup, and
  then the initialization, with no other plan of the right side;
- the guard check before folding and the warning evidence described in
  [section 12.1.1](compiler-architecture.md#1211-evidence-for-default-warnings).
  Preserve resolved source paths, slot origins and target layout facts
  for these checks.
- direct construction within one function and
  relocatability-aware call handovers;
- for indirect native results on x86-64 Linux, pass the destination as
  the first ordinary argument, before any receiver. The callee writes
  there and need not return the address. Apply this rule with or without
  a `[result]` local. C calls retain the target C convention.
- fixed bitwise relocation of Advanced values with no user transfer hook;
- user `drop`;
- reverse field cleanup;
- raw-pointer copying without pointee cleanup;
- Basic `take` as a copy; Advanced `take` as relocation into the final result
  slot, then in-slot construction;
- calls through plain and `[virtual]` function values (architecture
  section 13.9);
- `init_at` and `drop_at` with manual destination lifetime and cleanup;
- base-first construction and derived-first destruction, with the table
  pointer stored by each `init` and each destruction step;
- whole-value operations on a base part: the table pointer of the result set
  on a read, and the table pointer of the object kept across assignment and
  Advanced `take`;
- `as<Base>(value)`: a Basic copy of the base part, or destruction of the
  derived parts followed by relocation of the base part;
- `drop_at` dispatched only for a structure with a virtual `drop`.

Acceptance:

- straight-line relocations require no hidden state;
- conditional relocations use flags only when necessary;
- unconsumed temporaries survive until their full-expression boundary,
  then clean up in reverse order, independently of backend storage placement;
- consumed temporaries and directly constructed destinations receive no
  duplicate cleanup at expression boundaries;
- every named use of an `Inactive` or `MaybeActive` root is rejected, including
  uses in later arguments of the same call and self-receiver or earlier-`&`
  relocations, while reinitialization of such a root is accepted;
- raw-handle `drop` types relocate without duplicate cleanup;
- Advanced aggregates lower to whole-value `Relocate` without recursive
  field transfers or source clearing;
- copying fixed or writable raw pointers leaves their addresses unchanged;
- raw-pointer binding copies the pointer, with no cleanup of its pointee;
- extraction through writable pointers is accepted without source clearing
  or alias-driven changes to automatic cleanup state;
- track direct moves, including inherited and nested fields, while
  rejecting extraction through read-only access. Keep indices, union
  members, globals and pointees outside automatic state,
- Advanced `take` moves its source straight into the destination and then
  reconstructs the source; in an assignment the old destination is destroyed
  first. Basic `take` leaves its source unchanged and needs no `T()`;
- manual construction has no old-value drop, intermediate value parameter,
  or automatic destination cleanup registration;
- `drop_at` evaluates its pointer once. Only Advanced values are destroyed,
- neither intrinsic updates automatic cleanup state through aliases;
- ordinary binding never invokes a `copy` method;
- only `old` operands run before destination cleanup; remaining constructor,
  factory and nested copy arguments run afterward; conditionals evaluate only
  their selected arm;
- `copy make_source()` keeps its separate source alive through the copy;
- `x = wrap(old x)` moves `x` out first and skips old-value destruction, and
  `x = wrap(x)` is a required error;
- `old`, and explicit replacement temporaries, support valid self-copying and
  factories that need the old destination. `old` is accepted only right
  after the opening parenthesis of a parenthesized expression or of an
  argument list, and it marks the whole expression in those parentheses;
- a marker inside the right operand of `&&` or `||` or either value arm of
  `?:` is a required error within that full expression, including under
  a constant guard. A conditional inside the marker still short-circuits.
- Basic self-assignment works without an identity branch;
- reject the tracked Advanced destination on its own ordinary right
  side. A separate check rejects proven empty reads and cleanups
  through a pointer. Never execute unresolved invalid cases,
- relocation into an indirect destination leaves its named source Inactive,
  not MaybeActive;
- ordinary lowering emits no implicit same-storage comparison or fallback;
- existing receiver and address-argument relocation checks remain required
  errors, and they look through `old`;
- cleanup counters and, where enabled, instrumented runtime tests find no
  backend double destruction;
- optimized operation counts match equivalent explicit C resource-management
  code;
- the [HUC0 ABI checks](#1310-the-result-local) cover result forwarding,
  cleanup and generated code with and without a marked result local.
- a plain hierarchy lowers with no table, no table pointer, and no indirect
  call; `drop_at` through a base pointer is a direct call unless the
  structure has a virtual `drop`;
- `as<Base>(value)` on an Advanced object runs the derived `drop` once, while
  the base fields are intact, and the base's `drop` once, when the result
  dies. In assignment, apply the ordinary destination cleanup rule before
  the conversion, including in a selected conditional arm. An explicit
  `old` operand still runs before destination selection.

### 10.8 Increment G: C integration

Implement the integration layer of [C integration](huc0/c-integration.md):

- the embedded Clang, pinned with LLVM, with implicit module loading turned
  off, configured through Clang's own driver logic, and shipped with its
  matching builtin headers;
- one C unit per module, starting from the C units it imports, parsed once as
  one ordinary translation unit with each C block as its own file; Clang's
  incremental mode is not used;
- a declaration or preprocessor conditional split over two C blocks rejected;
- `__FILE__` and `__LINE__` in C blocks as HUC source positions;
- `c::` lookup only in the module's C context, with an earlier or imported
  declaration required; each entity as C knows it at that position, so a
  structure is complete only when its definition is above;
- immutable fact history captured from Clang callbacks and filed by block,
  not just saved pointers to mutable Clang declarations; completeness asked
  by each operation for its own position;
- separate end-of-unit facts for importers, including tentative definitions,
  without changing earlier recorded facts;
- the one-meaning-per-name check at imports, and `static` ownership; a used
  `static` function with no definition in its unit rejected;
- foreign types, places, and bit-fields with Clang's layouts;
- direct calls, including variadic calls;
- `callconv(c)` functions lowered with the C ABI, used as callbacks, and
  exported by name with `export`;
- one intermediate LLVM module per C unit, linked into the final module,
  with a common target description, processor and instruction-set defaults
  supplied by Clang;
- external C definitions emitted only by the unit that wrote them, not again
  by importers, including externally defining inline functions; use Clang's
  semantic emission classification, not just the `inline` specifier;
- code generators kept open until all HUC references have requested their C
  symbols, including static helpers; then finish C emission and link modules;
- LLVM diagnostics handled as errors and traced to their C block and line;
- the dependency record, read by `lower` and checked against what Clang
  actually read: files, `#embed` files, file tests with their answers, and
  the complete C configuration with the optimization level.

Acceptance:

- the cases of the validation plan (C integration section 10) pass at `-O0`
  and `-O2` on each supported target;
- earlier prototypes and forward-declared C records work with later definitions;
  later-only names and names from unrelated modules fail;
- historical facts match a C probe compiled at the same boundary; a tentative
  array remains incomplete there but is complete for an importer after the
  end of the unit, when C requires it;
- `int values[];` in one block and `int values[4];` in a later one is
  accepted, as in one C file;
- `__OPTIMIZE__`-dependent declarations agree between staging and lowering:
  levels 1 to 3 replace each other, and a change between level 0 and a
  higher level is rejected;
- a function, an initialized global, and a tentative definition from an
  imported module are each defined once in the final module; include
  `extern inline` and an inline body with a redeclaration requiring external
  emission, and compare function addresses across owner and importer;
- optimization-only inline bodies add no external definition, while
  `static inline` functions retain their per-unit copies; test at `-O0` and
  `-O2` so correctness does not rely on inlining;
- Preserve declaration environments for deferred bodies. Resolve written
  C names in fragments at insertion. Keep the bindings and C views of
  substituted types and functions. Check block order in each C unit,
  including the library's private unit.
- a changed header, or one that now resolves to a different path, stops
  compilation at the HUC0 stage;
- a C code-generation error remains a C diagnostic, not a HUC internal error,
  even if the same block passed staging's syntax and semantic checks; it
  stops the build and names its C block and line.

### 10.9 HUC0 subset completion gate

The chosen HUC0 implementation subset is complete when:

- standalone `.huc0` programs in that subset compile and run through LLVM;
- each included value/lifecycle feature and left-to-right semantics have
  executable tests;
- the supported subset matches the specification, and unsupported features
  produce clear diagnostics;
- diagnostics and output are deterministic;
- no HUC1 facility is required by the HUC0 compiler.

## 11. HUC1-to-HUC0 workstream

### 11.1 Exit result

Given a `.huc1` root and its imports, the HUC1 compiler writes one flattened
`.huc0` file with namespace sections. Both import forms and every compiler-only
declaration disappear; imported aliases become canonical qualified references.

The generated HUC0 is checked using the shared HUC0 frontend for the supported
subset. Ordinary-function evaluation also requires that frontend's HIR and MIR;
section 11.3 depends on sections 10.2 through 10.5, not on LLVM emission. This
workstream can precede native code generation. Once the backend is available,
the same output goes through the public HUC0 compiler without a
private compatibility mode. Staging guarantees the shared HUC frontend checks,
not successful C code generation or linking; those later failures retain their
ordinary diagnostics (section 11.7).

### 11.2 Increment A: staged indexing and pass-through

Implement:

- `.huc1` module loading with file import blocks, `import1`, `pub import`,
  visible-module checks, and `pub` checks;
- Bind `meta` implicitly and reserve both `meta` and `std` module roots
  in every HUC1 file. Apply the
  [namespace and alias checks](huc1/huc1-specification.md#51-source-keywords-and-imports).
- indexed primary families and specialization headers;
- stable declaration/family IDs;
- module-state records separate from shared declaration identities;
- opaque body spans;
- pass-through of ordinary selected HUC0 syntax;
- the declarations HUC1 adds to a completed structure (section 6.12),
  at the end of the structure after one `// generated` line. Every method
  or static function body goes in an `impl`, including bodies defined in
  the structure and constructor entries;
- `source_file()` and `source_line()` folded to literals in every file of the
  HUC1 translation unit. Keep `staged_file()` and
  `staged_line()` typed as runtime-only and printed unchanged (HUC1
  specification section 5.10);
- each module's C unit parsed once, with C facts filed by block and retained
  during preparation;
- C blocks printed before concrete HUC0 declarations, each containing a
  `#line` directive followed by the original C text; the dependency record
  written beside the HUC0 file;
- flattened HUC0 output with namespace sections and origin maps.

Acceptance:

- an unstaged HUC1 program translates to semantically equivalent HUC0;
- compare the [printed grouping](huc1/huc1-specification.md#grouping-in-printed-huc0)
  with expected text. Remove redundant pairs in `f((x))` and
  `if ((ok)) { { work(); } }`. Keep `a - (b - c)`, `(old x).size()`,
  `mut (mut T*)*` and a block that ends a guard's lifetime before
  the next call. Recheck the printed program with HUC0.
- print `-(-x)` as `- -x`. Check a single `old` argument and two
  marked arguments. Keep the braces when the last block shadows a
  parameter or [two sibling blocks](huc1/huc1-specification.md#582-labels-after-preparation)
  reuse a label. Keep them around a single `if` in the `else` of a
  `switch`. Print a block with a local before an empty block twice
  and compare the texts.
- a structure with no written `init` prints its added inits, and the
  printed file builds it through them; an Advanced one with copyable fields
  and no `drop` prints its added `copy`;
- defer zero-binder families until requested. Keep builder forms
  out of program storage and function values.
- modules reached by `import` are processed once and their namespace identities
  preserved;
- a `source_*` call in an imported HUC1 module keeps its file and line.
  Check that `staged_line()` in a moved method gives its printed line;
- all import forms accept only HUC1 providers, including when a HUC0
  module of the same name appears first on the search path;
- HUC1 resolves `meta::` without an import. Both `meta` and `std` can
  name locals. Reject user modules rooted at either, ordinary top-level
  declarations with either name, imports of `meta` and conflicting
  aliases. Preserve standalone HUC0 lookup.
- Erase `import1` and the implicit binding. No project path replaces
  either supplied module.
- skipped bodies, including unrequested zero-binder bodies, are never sent to the lexer/parser;
- Prepare non-generic user functions and non-generic `impl` definitions where
  written, even if uncalled. When a non-generic structure becomes complete,
  prepare any non-generic methods defined inside it.

Before printing, run the shared HUC semantic and flow checks on every retained
body, using MIR even when that body is never interpreted. The standalone HUC0
frontend then independently checks the written result; no HIR is handed across
that boundary.

### 11.3 Increment B: compile-time interpreter

Interpret final MIR in process. Use the evaluation profile of section 10.5,
so evaluation order, relocation, and cleanup share the backend's semantics.
Preparation is a source-order rewrite: it executes compile-time work, checks and
retains ordinary code, and lowers the prepared body before execution. It does
not execute runtime expressions with unknown values.

Represent the following kinds of values.

- Booleans, integers, `c8`, closed enums and strictly rounded IEEE `f32`/`f64`
- Counted literal bytes including embedded zeros and non-UTF-8 bytes
- Indexed lists and tuples for compiler-only computations
- Compiler-only and runtime-capable structures
- Pointers represented by a block ID and a path to a slot or subobject
- Canonical type IDs and stable semantic IDs for internal use
- Records of unevaluated expressions

Keep host addresses private. An expression record permits neither
arithmetic nor method calls on the object it describes.

Runtime parameters in retained generic code are typed HIR names. They are
not interpreter values. During a compiler call, concrete ordinary arguments
become available only when its prepared body executes.

Every compile-time object lives in a block: a frame slot, a `let1` object, a
string literal, or an allocation. Each block records its type, which slots
and byte-region payloads hold live values, which bytes are written, and its
logical object identity. Use the two `init_at` orders of HUC0
specification section 6.7.1. The interpreter runs an assignment
as its `old` operands, a cleanup, and an initialization, and it marks each
part live when built. Model distinct objects for relocatable handovers; end the
source at call entry or return and reserve a relocatable non-scalar result's
destination through cleanup. Report independent accesses (including `init_at`)
and violations at the handover itself. A non-relocatable result is one object:
check it at return and after cleanup. The evaluator checks only the executed
path (HUC1 specification section 4.1). Representation transfer carries unwritten
bytes without treating them as scalar reads. Resolve pointers through the
active module's block map. Save completed states and merge them in source import
order, replacing conflicting whole-block entries with the later values,
including unchanged ones. Direct and aliased writes change only the active
version.

Enforce saved-state immutability through the implementation types. Saved maps
hold frozen block versions; the active view alone owns mutable working
versions and copies a frozen block on first write. Freezing or merging cannot
leave a mutable alias into a saved version. Keep the object-ID and cleanup
rules unchanged; see architecture section 8.6 for the representation.

Structures, pointers, and allocations use the same rules; no configuration
keyword or scalar-only subset is introduced. Sharing unchanged representations
is an implementation choice, not language-level cloning.

Each structure value also carries its dynamic type, including while `init`
and `drop` run, and virtual calls use it. Diagnose executed undefined
operations in a hierarchy (HUC1 specification section 5.11). When an
executed operation would cause a fatal runtime error, stop that evaluation
and report [err-eval-panic](huc1/diagnostics.md#err-eval-panic) with the
evaluation trace. The compiler process must remain alive. Evaluate a
call to a function named `panic` by following its resolved definition.

Enforce:

- instruction limit;
- fixed limit of 512 active HUC calls (including preparation and cleanup);
- allocation limit;
- generated-byte limit;
- specialization-depth limit;
- deterministic iteration and serialization;
- no implicit filesystem, process environment, network, clock, or random
  access.

Acceptance:

- explicit `let1` storage and compiler calls of deferred functions/types run deterministically;
- `let1 mut` assignments follow processing order within their module, and
  redeclaring a `let1` in the same scope is an error;
- assignment, pointer writes, methods, and compiler calls can change imported
  objects in the current compiler state, without altering dependencies or
  siblings;
- reversing the root's imports of two modules that only read a shared module
  leaves all compile-time values unchanged;
- diamond imports merge complete values, including unchanged inherited values,
  without rerunning initializers; independent increments of 3 both yield 4;
- aliases resolve to the same object version within a state; whole structures
  and allocation blocks are selected rather than fields combined;
- inactive/deallocated entries remain meaningful after merging, and invalid
  accesses or ownership operations still diagnose;
- program definitions and canonical types use their defining module's state;
  compiler calls use the caller's current compiler state. Mangling does not gain
  hidden state arguments;
- a specialization may read its completed defining module's missing object
  through read-only fallback; writes through any alias diagnose, and missing
  unfinished state or invalid active lifetime entries remain diagnostics;
- two late preparations that increment a saved counter each see the same
  starting value; they never inherit each other's changes;
- teardown cleans each state's remaining live values in a private view,
  including inherited values, without changing saved dependency results;
- ordinary `fn` calls from compiler execution use available checked HUC
  bodies, structures, methods, pointers, raw storage, floats, target-width
  arithmetic, local mutation, and shared call/instruction limits;
- unsupported signatures and reached operations fail; a branch skipped during
  execution is still checked as HUC but its unsupported operations are not
  executed;
- mutable globals, runtime memory, `let1 mut` names, and arbitrary foreign calls
  cannot be evaluated through a non-generic function, though it may change a
  `let1` object through a pointer it receives;
- for `&a[i]` evaluate both operands once. Allow `i == N` and diagnose
  an executed read or write through the end. Check actual byte offsets,
  target alignment, and lifetime even when static warnings are off.
- distinguish [err-empty-slot](huc0/diagnostics.md#err-empty-slot)
  on a prepared operation from
  [err-eval-empty-drop](huc1/diagnostics.md#err-eval-empty-drop) on
  an executed path. Reject any live Advanced value in deallocated
  storage, even in a union or byte buffer. Allow remaining Basic slots.
- Report the evaluation call stack on null, dangling or out-of-bounds
  access, reading unwritten data, use of an empty slot, conversion of
  a pointer to an integer or ordering of unrelated pointers.
- a function-local `let1` assigned by its executing body stays alive until the
  compiler call finishes, then is destroyed with `drop` running in the
  compiler; module-level ones are destroyed at the end of translation;
- local code is parsed into the compiler body before execution;
- repeated identical compiler calls prepare and execute again, preserving all
  permitted compiler-state effects; there is no caching analysis;
- failure includes the compiler call stack;
- no host pointer is observable or used as a persistent key.

### 11.4 Increment C: compile-time control flow

Implement `if1` chains with `else if1` and an optional final `else`.
Apply resource limits to three-part `for1` loops and to `while1`.
Handle insertion in modules, type bodies, functions and nested blocks,
including compiler-only statements in declaration staging blocks.
Parse each selected body on demand.

Acceptance:

- global and type-body selection emits declarations/members;
- local selection emits statements/declarations;
- a false branch or zero-iteration body may contain invalid HUC tokens without
  a diagnostic;
- an unmatched outer delimiter is still reported.

### 11.5 Increment D: family specialization

Implement:

- generic `struct`;
- generic `fn` and `fn1`, including implicit empty headers on builders;
- generic `let`;
- `auto` and typed binders, type and value deduction, and structural
  keys for eligible Basic values under the family rules and
  [architecture section 9.1](compiler-architecture.md#91-keys).
- Expand list entries in function types and signatures. Resolve
  `Types.size()` and the first index during preparation. Use a
  single declaration for `args[i]` and its expanded name. Keep
  per-entry permissions, lifetimes, operand locations and C views.
- lexical definition contexts for free calls, HUC facts at preparation
  and supplied completeness contexts for C types. Forward C views through
  nested requests and recheck requirements on every reuse;
- primary, partial, and full patterns;
- pattern forms: pointers with `mut`, family applications, array suffixes,
  repeated binders, and family binders;
- deferred `fn` and `struct` header attributes with the binders in scope.
  Resolve a function signature on first request. If its definition is
  already visible, prepare definition attributes then, otherwise with
  the queued body;
- deferred base clauses of generic structures, resolved when a specialization
  is prepared; each specialization decides for itself whether it is virtual
  (HUC1 specification section 5.11);
- block-only generic `let`, with attributes and `mut` on the name accepted only
  on its same-name inner declaration, never on the outer header;
- structural partial ordering;
- errors for a specialization declared after a request whose selection it
  would change;
- ambiguity diagnostics;
- owning-file placement with the left-to-right condition, and the end-of-file
  check of a file's specializations against those in its dependencies;
- recursion state: absent, in-progress, complete;
- deterministic generated names and lexical namespace preservation;
- the added inits and the added `copy`, decided for each specialization on
  its own and printed whole in the structure, with no part in its `impl`;
- cross-module qualification for requested concrete specializations;
- a deterministic queue per requesting file. Append nested requests in
  first-request order and drain it before final checks and saving state.

A request from an importer may supply its own type without a reverse import.
Substitution carries canonical identities; it does not change where body
names are looked up, which is the file that wrote the selected definition.
Queue each program body once at the first need in the program. Treat the
function or `impl` as its module output anchor. Use the defining
module's working state or a fresh private view for each late body.

Acceptance:

- Apply the same pattern rules to `fn`, `fn1`, `struct` and `let`.
- Test zero, one and eleven entries, leading defaults and complete
  deductions from a tuple and a callback. Compare `tag<7>` with the
  fully supplied [`tag` request](huc1/huc1-specification.md#deducing-a-list).
  Reject both shorter and longer supplied lists in `fn` and `fn1`.
  Resolve an overloaded name from a later operand. Compare `f<>(5)`
  with `f<>` as a function value.
- Check an empty forwarded angle list. With `args: Types`,
  `print_all<Types>(args, "\n")` has an extra operand for nonempty
  `Types`. Check `print_all<Types, c8*>(args, "\n")` at every length.
  Verify that widening an argument to a supplied type reuses the
  same specialization as passing that type directly.
- Give `pack` and `signal` the same callback. Check that the
  former wraps it as one entry and the latter deduces its parameter
  types. Reject `signal<i32>(on_event)` for a two-parameter callback.
  Reject a missing structure angle list even if one init would appear
  to fit.
- Test `<><>`, `<i32, Rest>`, repeated entries, nested function types
  and the exact overlap of two list patterns. Match the pointees for
  `read<i32, Rest>` and check that `rest: Rest*` keeps the pointer
  types of the primary.
- Compare `join(args)`, `join(args, ", ")`, `Row<Types>` and
  `c::printf(args)` with the calls and requests written out.
  Include empty lists before, between and after other arguments.
- Exercise `unpack` with writable outputs and `map` with zero
  and two operands in [the example](huc1/examples/variadics.huc1).
  Test nested pointers and mixed `mut?` permissions in `fn` and
  `fn1`. Compare keys and printed signatures with explicit arguments.
- Expand a structure list in an init, an ordinary method and a
  virtual method. Preserve overload ranking and check duplicate
  signatures even if no call uses them.
- library traits such as `is_same` and `is_pointer` work through repeated
  binders and `mut`-sensitive pointer patterns, ranked by strict subset;
- a later specialization that would change an earlier selection is rejected,
  while a later, less specific one is accepted;
- a specialization in a file that owns neither the family nor a qualifying
  pattern type, or with a binder before its file's own type, is rejected;
- two files' specializations that can match one request, with neither more
  specific, are diagnosed in the later file unless it also writes the
  overlap;
- only the selected body is parsed;
- recursive functions resolve through in-progress entries;
- track compiler calls and requests for program bodies separately;
- a specialization needed by the program brings in its dependencies,
  even if it was first evaluated at compile time;
- infinitely recursive type layout fails;
- generic `let` enforces exactly one correctly named program `let`;
- function-local generic `let` declarations materialize at the family site;
- generated HUC0 contains no unresolved family request;
- flattened output depends on all specializations needed by the program
  and source-ordered publication boundaries;
- imported generics accept caller-defined types, including private ones,
  without separate-module barriers.
- Use a counted `c8[N]` key with an embedded zero. In
  [`middle`](huc1/huc1-specification.md#values-in-angle-brackets),
  a tag and its matching literal share a specialization. Changing the
  last byte selects another. Reject a bare `Tag` in runtime code.
  Compare structures with different padding, native unions in different
  states, signed zero, NaN payloads, concrete functions and virtual slots.
  Check defaults, patterns and repeated binders under the same identity
  rules. Reject a missing stored value, a data pointer in a base or
  inactive union member, a virtual table pointer or a C union with
  no active-member key.
  Accept a callback taking a pointer and a pointer passed as a type.

### 11.6 Increment E: Compiler calls and builders

Register the intrinsic forms of `meta`. Complete `std::Slice<c8>`,
`std::StringView` and `std::String` in dependency order. Prepare
library bodies on demand. Check both supplied sources against the
compiler version and expose them for Go to Definition.

**Evaluation.** Support explicit `@` expressions, forced generic
calls, functions called by compiler code and materialization
of results. Erase compiler expression items at module, type, function and
block scope. Erase compiler assignments in module and type bodies such
as `defaults::checks = false;`. Reject runtime fields and variables as
targets and reject `pub` on assignments.

Implement the [bootstrap operations of `meta`](huc1/huc1-specification.md#21-bootstrap-boundary),
including the `Args` binder marker, `for_program`, `error`, `allocate`
and `deallocate`. Allocations can persist in `let1` storage. Check
for leaks after each top-level evaluation and at the end of the
unit. Reject retained runtime calls to compiler operations.

**Insertion.** Implement builder calls as expressions and insertions.
Use immutable fragments, validated identifiers, typed substitutions,
rendering, block parameters and both braced module actions. Check each
insertion before advancing. Merge generated attributes left to right
and omit empty lists from HUC0.

Read the caller's syntax before running a builder. Save a block after
`:` as an opaque span. Parse each reached `$body` before checking
names and loop exits. An ordinary block can carry a label. Compile-time
control flow needs its own braces. Put guard objects in generated blocks
so early exits run cleanup.

**Preparation.** Support local insertion in both kinds of body. Keep
each program definition with its ordered module output. Each compiler
call gets a fresh compiler body. It cannot consume publication state
or satisfy later program demand. A `let1` may keep a fragment and
insert it several times. Each insertion performs its own work.

**Acceptance for calls and bindings** (section 6.8.1)

- Reject `@` on a type. Require `void` or `never` for a standalone
  `@`. Suggest `#` for a discarded `meta::Code` result.
- Call functions in `@` and evaluate nested builders in
  compiler expressions. A compiler call can use the compiler APIs
  directly. An `@` during preparation
  cannot read the body's ordinary parameters or locals.
- Check a plain `fn` and a `fn1` sharing a name. Separate the groups
  before deduction. Neither a failed request nor the result type can
  switch groups. Verify expression calls, nested calls and the end of
  the call before `.render()`. Reject a discarded fragment, a missing
  prefix and a builder used as a callback.
- Capture literals, variables, compound operands, global references and
  calls with no program inputs. Leave side effects for inserted uses.
  Force only explicit `@` parts. Diagnose hidden or out-of-scope locals
  with [err-capture-scope](huc1/diagnostics.md#err-capture-scope).
- Snapshot compiler inputs in both kinds of body. Reject pointers into
  compiler objects and unprintable aggregates. Check a computed length
  from a running builder after its local has gone out of scope.
- Use deduction and partial and full specializations to select builders
  for different containers and pointer permissions.
- Forward unchanged, keep bound declarations and C facts, then insert
  twice. Check repeated effects and cleanup. Distinguish a plain generated
  name from a captured reference. Reject an unknown `$` binding.
- Test `meta::expr(args[i])`, `$args[i][j]`, `$table[i]` and whole
  `$args` and `$Types` substitutions, including `fn($Types) -> void`.
  Preserve the list through splices, rendering and insertion. An
  empty list between two arguments must leave both in place. Check
  both pointer permissions, a literal with explicit context and a
  capture forwarded through two builders.
- Inspect `meta::expr` only during execution and check its lifetime and
  parentheses. A capture of `x + y` gives the text `"(x + y)"` even
  when the printer writes `use(x + y)`. In a product it must keep
  `(x + y) * z`. Reject values, arbitrary expressions, early inspection
  and a call on the represented object in a builder.
- Test `#std::check(false);` in reached and skipped program paths and
  `@std::check(false);` in an `if` and a skipped `if1`.
  Reject a bare check in a program body. Verify the source position
  and spelling on failure.

**Acceptance for insertion and publication**

- Call `answer<>()` with an inserted local both as `@answer()` and as
  `answer()`. Neither call introduces a caller local. Each `#` inserts
  into its own body. Repeat identical compiler calls and check every
  explicit insertion.
- Omit generic functions used only in compiler calls. Request one at
  runtime later and verify its definition. Keep ordinary user definitions
  even when uncalled and omit unused library definitions.
- Require `: { … }` exactly when declared, even for empty output.
  Test repeated and skipped uses, two blocks on separate insertions of
  one fragment, labels, `break`, `continue`, early return and cleanup.
  Reject passing a block directly, through a fragment, or through
  multiple splices. Check nested code and generated insertions.
- Publish module output around its function, structure or `impl` anchor
  without retroactive visibility. For `main -> A -> B`, queue `A` from
  `main` and `B` from `A` at file end. Compiler calls in a later
  function cannot see output still pending from `A`.
- Reject module actions in a compiler body. Exercise both outcomes
  of `meta::for_program()`. Only earlier, visible declarations can
  supply helpers to compiler calls.
- Publish once per program definition. Preserve distinct emission sites
  and iterations. Share identical declarations and reject conflicting
  duplicates. A second identical module `let1` fails before a second
  initialization.
- Preserve mixed spans, including the original positions of captures
  and caller blocks and the insertion or action position through nested
  fragments. Keep the original input offsets.
- Report missing or cyclic compiler dependencies and retroactive changes.
  Check error text and call origins in both bodies. No error runs on an
  untaken branch. A selected body failure ends selection. Reject a wrong
  message count or type and a reached `std::print_line` in the evaluator.
- Prepare generated HUC1, then check the flattened result independently
  with the HUC0 frontend. Retained references must resolve there.
  Standalone HUC0 rejects staging syntax.

**Focused checks for builders.** Keep these cases with the
[worked examples](huc1/examples/code-builders.huc1).

- Put an unknown binding in a skipped `if1` and an untaken `if`. Diagnose only
  the ordinary arm. Check a negative identifier ending even in a skipped arm of
  a generated `if1`. Try a width of 32, 64 and an unsupported width in the
  `else if1` example.
- Exercise every [insertion form](huc1/huc1-specification.md#32-code-values-and--insertion).
  Check `#when(ok): {}` and an independent block after a semicolon.
  Reject missing colons, an extra semicolon after direct braces, a
  fragment needing a block in attributes or a module action, and an
  attachment on an expression call. Run `repeat` for 0, 1 and 4 rounds.
- Reject duplicate, misplaced or mutable block parameters and a changed
  requirement in a specialization. Check `#locked(mutex): { … }` around
  another insertion. Verify cleanup on early return. Check `count_calls`,
  `Packet` and `square` with both actions, with and without a forward.
- Test `$item$i`, `.$item` and `.old` on a C field. Reject names completed
  with code, a type, a captured expression or a negative integer.
  Reject `old` as a variable name and `.item` as a runtime value.
  Match `1 2`, `> >`, `>>`, `$body` and a quoted double space in
  rendering. With an empty fragment in `8/$part/2`, diagnose the second
  slash. Preserve the separate minuses in `a - - 1i32`.
- Check signed minima in initializers, cases and enums. Substitute
  `u8`, `c8` and enum values in `case` clauses. Substitute `8usize` in
  `u8[$n]` and `[align($n)]` at both pointer widths.
  Compare exact bits for subnormals, signed zeros, infinities
  and NaN payloads at both float widths.
- Quote a literal, a name's string, a file name and a counted view with
  embedded zeros, dollar signs, escapes and invalid UTF-8. Reject
  arbitrary pointers. Construct the name `hel` from a three-byte prefix.
  Reject embedded zeros, empty spellings, `_` and a leading dot.
- Copy a validated spelling before a temporary dies. Clear the owner.
  Reject `str()` on a constructed local, direct string construction,
  `auto` or `mut` on the local and forwarding it. Reject default
  initialization of a fragment and any special form as a container
  element or [angle argument](huc1/huc1-specification.md#values-in-angle-brackets).
- Check `trace` with a literal, an ordinary call and an explicit `@`.
  In `counters` use a vector of strings, evaluate the view once after
  filling it and validate each name as the loop runs. Reject early reads.
- Test direct import, alias, re-export, compiler-only access and omitted
  import of `std`. Check user C with `#ifdef EOF` before and after
  importing the library. Lower the printed output independently.
- Share declarations with equal bindings. Reject equal renderings with
  different private identities or a binding on only one side. Recheck
  supplied C views and resolved source positions at every origin.
- Compose 1,000 and 10,000 fragments and retain a copy halfway. Expect
  roughly tenfold growth in token visits and storage including references.
  Render both copies and verify that the shorter one is unchanged.

### 11.7 HUC1 subset and end-to-end completion gates

The chosen staging subset is complete when:

- every numbered construct is removed from generated HUC0;
- flattened generated source is deterministic and independently readable;
- the shared HUC0 frontend accepts all successful HUC1 output within the
  declared subset, with no private extensions;
- each included staging feature has golden and negative tests.

This gate guarantees shared frontend validity with unchanged inputs and the
same supported subset. It does not promise that every C body will pass machine
code generation or that linking and the target toolchain will succeed.

End-to-end completion additionally requires the full driver to compile and run
representative HUC1 programs through HUC0 and LLVM. A staging-first milestone
may finish before that integration gate; it must not claim native execution
coverage that has not yet been tested.

## 12. Source maps and diagnostics

Every node or emitted range carries an origin chain:

```text
LLVM instruction/debug location
  -> HUC0 range
  -> authored token, substituted binding, captured expression or caller block
  -> insertion or module action and compiler call site
  -> specialization request chain
```

Diagnostics should lead with the user-facing origin and show generated layers
as notes. Opaque skipped bodies have no diagnostic origin because their
contents are never parsed.

Use stable diagnostic codes and named arguments. Keep compiler bugs separate
from source and toolchain failures, following
[architecture section 4.3](compiler-architecture.md#43-errors-limits-and-diagnostic-codes).
A repeated shared HUC frontend failure on unchanged staged output is an
internal error. C code-generation, unsupported-feature, changed-input, and
toolchain failures retain their ordinary diagnostics; do not classify them
only by whether they occurred after staging.

Use the [runtime messages](huc0/diagnostics.md) and
[staging messages](huc1/diagnostics.md) for user reports. Expect a
warning at each checked occurrence, even when several map to the same
source line. Keep the origin notes and every executed evaluator failure.
Standalone lowering checks the text with its own settings.

Keep original buffers immutable. Fragments retain per-token spans
through composition. Insertion changes only logical order. A node can
have several spans, as in a generated loop header with an original
body. Retain imported buffers. Record import chains, namespaces and
module anchors separately from offsets. A compiler body has source
origins even though it has no printed HUC0 range.

Source maps must use stable file IDs based on normalized module paths and
deterministic generated-buffer identities, not process addresses.

### 12.1 Debugging both source languages

The long-term goal is to show the HUC1 source and the exact HUC0
used for the build at the same execution point. Switching views
should keep the selected stack frame and its variables. A programmer
should be able to follow a generated statement back to the insertion,
the generation call and the specialization that produced it.

Use this case to test the [text boundary](compiler-architecture.md#3-compiler-overview).

```huc
fn add_twice(x: i32) -> i32 {
    let mut total: i32 = 0;
    for1 (let1 mut i: usize = 0; i < 2; i += 1) {
        total += x;
    }
    return total;
}
```

1. Stage the function. Find two separate `total += x;` statements
   in HUC0. Map both to the same HUC1 statement and retain which
   iteration produced each one. The compiler-only `i` has no runtime
   storage.
2. Compile the printed source independently with `-O0 -g`. With
   `add_twice(21)`, stop before the second addition. Inspect
   `total == 21`, step over the addition and check `total == 42`.
   Switching to HUC1 and back must select the second occurrence.
3. Set a breakpoint on the HUC1 statement. Show both executable
   locations and allow selection of either one. Repeat with two
   specializations of one generic function and identify each by
   its concrete arguments.
4. At higher optimization levels, report any merged or missing
   locations accurately. A skipped `if1` arm has no runtime location.
   If the map is absent or belongs to different source text, retain
   the HUC0 view and leave the HUC1 location unavailable.

## 13. Testing

### 13.1 Unit tests

Cover:

- tokens and numeric/string literals;
- optional digit separators in every supported base and numeric component;
- the [floating token cases](huc0/huc0-specification.md#32-literals)
  and [rounding boundaries](huc0/huc0-specification.md#521-contextual-numeric-literals).
  Check the token kind, suffix, rounded bits and diagnostic location.
  Include `0x1p-1075f64` (zero), `0x1p-1074f64` (the least positive
  subnormal) and `1e400f64` (range error). Repeat with unsuffixed tokens
  in typed destinations.
- Check [numeric casts](huc0/huc0-specification.md#55-casts) in
  generated code and compiler execution. Include `as<u8>(257)`,
  `as<i8>(255u8)` and `as<u8>(-1)`. Check truncation toward zero
  with `-3.9` to `i32` and `-0.75` and `255.99` to `u8`. In compiler
  execution diagnose `256.0` to `u8` and nonfinite inputs on reached
  paths. Never execute invalid casts in a native test.
- name-first declarations, pointer types, list commas, and mandatory control-flow braces;
- `mut` and pointer declarators;
- the stop at the first error;
- canonical types;
- overload ranking;
- specialization pattern matching and ordering;
- interpreter arithmetic and control flow;
- source-map composition.

### 13.2 Golden tests

Check exact:

- AST, HIR, and MIR dumps;
- HUC1-to-HUC0 flattened translation units;
- HUC0-to-LLVM unoptimized textual IR and selected optimized IR;
- stable generated names.

Negative tests match diagnostic codes, named arguments, and source spans,
not complete messages. Keep a small, separate set of rendering goldens for
exact diagnostic text.

Include generic variables with attributes on the inner declaration, using
family binders and earlier compiler locals. Cover zero-binder primaries,
partial/full specializations, and `if1` selecting different complete
declarations. Check that only selected inner attributes are evaluated and that
ordinary variable initialization and storage identity remain unchanged.

Compare HUC layout descriptions against independent C records on each
supported target ABI. Include ordinary naturally aligned fields beside
bit-fields, explicit field/type alignment, nested records, and packing caps.
Keep a Windows x64 regression for `pack(1)` with an unsigned 3-bit field, an
ordinary `i32` field, and another unsigned 3-bit field: the equivalent C
record has size 12 and alignment 1. Replacing the integer with an explicitly
4-byte-aligned byte array wrongly raises its alignment to 4. Also compare the
offset and size when each record is nested after a one-byte field.

Golden tests must normalize platform-specific paths without hiding differences
in ordering that affect program behavior.

### 13.3 Negative tests

Include:

- import cycles;
- [err-guarded-old](huc0/diagnostics.md#err-guarded-old) on a marker
  anywhere inside a short-circuited right operand or either value arm,
  including `q && ((old f()) || r)`, a nested argument, a literal guard,
  and a marker introduced by a builder. Check both reported locations.
- an unknown, misplaced, conflicting, or out-of-range attribute, including
  one produced by a `#` entry; `&` on a bit-field or an under-aligned packed
  field; `pack` below an explicit alignment, directly or through a wrapper;
  an Advanced type or an `init` on an under-aligned field;
- an import after a declaration or a later `module` line, and a module
  imported twice in one file;
- naming a loaded but invisible module, another file's private declaration,
  or a module through an alias declared only in another file;
- Reject a generated path relying on an import alias or an unbound
  spelling naming a private helper in another file.
- a foreign namespace section that adds an ordinary declaration, or a
  section for a namespace with no visible module;
- a specialization outside an owning file, a binder before the file's own
  type, and an unresolved clash between two files' specializations;
- writes that violate `mut`, and stale, inactive, or deallocated accesses in
  the current compiler state, including after merging imports;
- another file, or a later evaluation, naming a declaration that a deferred
  body generated into its module after that module finished;
- invalid lifetime operations or leaks during a state's private teardown;
- a module action in a specialization written in another file's
  namespace;
- malformed selected code;
- malformed but skipped code;
- compiler-only values in program code;
- relocation from fixed storage;
- use of an Advanced local or parameter after an unconditional relocation;
- use after a relocation in one branch, in a short-circuit operand, in a `?:`
  arm, or in a loop body without reinitialization;
- `f(x, x.size())`, passing one local by value twice, `x.absorb(x)`,
  `x.absorb(wrap(x))`, `f(&x, x)`, and `x.count = consume_and_count(x)`,
  alongside accepted near-misses such as `f(x.size(), x)`,
  `f(length_of(&x), x)`, and `x = rebuild(old x)`;
- Advanced extraction through a read-only pointer;
- Advanced extraction from a fixed field, or `take` of a non-place;
- Advanced `take` from read-only storage or without a valid `T()`;
- unary `&` applied to a non-place result, literal, type, or function symbol;
- taking `&` of an Inactive or MaybeActive root, including inside a cast;
- wrong arity, non-pointer/read-only operands, or invalid pointee types for
  `init_at` and `drop_at`;
- invalid initializers and ineligible Advanced sources in `init_at`;
- overloads or first-class uses of either lifetime intrinsic;
- attempts to use former address-taking or `std::` intrinsic spellings;
- `ptr_as` with incorrect arity or a pair outside the raw-pointer, plain
  function and `usize` conversions of HUC0 specification section 5.5;
- zero or invalid array counts, layout overflow, recursive layout by value,
  literal count/type mismatches, and unsupported element copying;
- the errors of the result local (section 13.10);
- `[noinit]` on a fixed field or global, beside a declaration initializer,
  or on a parameter; using `init_at` as a value,
  numeric literal fit failures, and invalid literal-only arithmetic;
- incorrect query arity, ineligible types and incomplete operands, except
  for early copyability and relocatability answers on native types;
- mutation without `mut`;
- copying an Advanced type without a `copy` method, or a `[nocopy]` type;
- malformed or duplicate `copy` and `drop` methods, and a `copy`
  declaration on a `[nocopy]` type;
- relocating a `[norelocate]` type from any source;
- `drop` or `.[active]` on a fixed path, borrowed receiver itself,
  temporary, global, union member, element or pointee. Check that a
  direct Advanced `drop` requires a whole Active place (section 13.9).
- attempted custom move or relocation hooks;
- constructor obligation failures;
- Check ambiguous partial specializations, including an overlap
  between a repeated binder and a list pattern.
- Reject a second or misplaced list binder, a non-final list parameter,
  a value in a parameter type list, conflicting lengths or element
  types and a capture with a different pointer permission. Reject
  `<><>` with leading binders and `<Rest, T>` with a non-final list.
- [err-list-use](huc1/diagnostics.md#err-list-use) for `Types*[i]`,
  `mut<args>` and `return args;`, [err-list-index](huc1/diagnostics.md#err-list-index)
  for a negative or past-end index. Reject `<Rest*>` in a pattern,
  `read(null)` without a pointee type, a read-only destination in
  `unpack` and a forwarded list with too few entries for the target.
- Reject an index read from a program variable, `args_00` and a
  local or inserted declaration named `args_0`. Move an owner via
  `args[0]`, then try to move it via `args_0`. Verify the same cases
  are skipped in an unselected arm, a zero-iteration `for1` and
  an unrequested family body.
- declaration-level specialization conditions;
- a reached `meta::error`, including in a selected specialization with an
  otherwise valid primary fallback;
- zero or multiple program declarations from generic `let`, or an inner
  declaration with a missing or different name;
- generic `let` outer attributes or `mut` on the name, even on an unrequested
  family; reject these headers without evaluating their attribute expressions;
- direct-form generic variables without a selection block, or a selection
  block without an angle header;
- duplicate attributes on an inner `let`, including equal arguments, and
  `#` insertion in a generic variable's selection body or inner attribute list;
- Invalid compiler operations include null, dangling or out-of-bounds
  access, reading unwritten data and using or destroying an empty
  slot. Construction over a live value remains valid.
- compile-time pointer-to-integer conversion, ordering of unrelated pointers,
  and viewing an object of another type through `u8*` or `c8*`;
- a non-generic function naming `let1 mut` storage during evaluation;
- a reached foreign call or runtime-storage access during evaluation;
- source positions: an argument to one of the four intrinsics, its address,
  an assignment to it, its use as an array count or attribute argument in
  HUC0, and a function declared with one of the names; `staged_file()` or
  `staged_line()` reached in a `let1` initializer, an `if1` condition, an
  `@` operand, a binder default, an attribute argument, or an array count; a
  compiler call that reaches one, including `#builder(@where_staged());`
  where `where_staged` returns `staged_line()`. Reject an explicit
  `@staged_line()` in an argument. Reject sharing a helper that reads
  different `source_line()` values at two sites, directly or through
  nested insertion, in either order.
- `meta::deallocate` with the wrong pointer, type or count or a live Advanced value,
  allocations leaked at the end of a top-level evaluation, and a retained
  runtime call to either allocation operation;
- inheritance: a base that is not complete, or not marked `[base]` or
  `[virtual]`; two bases; `pack` on a structure that is a base or has one;
  `[virtual]` on a structure that has a base; `[base]` and `[virtual]` on one
  structure; `[virtual]`, `[abstract]`, or `[override]` on a method of a plain
  structure, including a virtual `drop`; a member with an inherited name;
  `[override]` with no match, or with a different receiver, parameter, or
  result type; overriding without `[override]`; `[virtual]` or `[abstract]` in
  a leaf; an owned receiver on a virtual method; a virtual method first
  declared in an `impl`; a leaf with an abstract method left; a value of an
  abstract structure, including one read through a pointer or from a `base`
  part; a derived value where a base value is required, in initialization,
  assignment, arguments, returns, `init_at`, an inherited owned receiver,
  and one arm of `?:`; `as<Base>(value)` to an abstract structure, of a
  `[norelocate]` structure, or from a fixed Advanced local; `[abstract]` or
  `[override]` on `drop`; `[virtual]` on a `drop` below one that is already
  virtual; `Savings**` to `Account**`; `object.base` in a structure that
  declares no member named `base`; a call on `self` to an abstract
  method from its own structure's `init`, `drop` or field default, in
  each spelling and through a checked cast, `self.Base::method()` when the
  method is abstract in the base,
  and in HUC1, a virtual method family
  and an overloaded virtual method name;
- calls to `panic()` and `panic("missing")` with no visible declaration
  give [err-unknown-name](huc0/diagnostics.md#err-unknown-name), as does
  using the undeclared name as a function value. Check declaration order,
  argument types and arity. A `never` function ending in a call to
  `fn panic() -> void` gets
  [err-fallthrough](huc0/diagnostics.md#err-fallthrough).
- resource-limit exhaustion;
- numbered syntax emitted into HUC0.
- invalid C-linkage structures, arrays, and compiler-only types,
  opaque handles, variadics, or `never` parameters.

#### Labels, switches and enums

Check the
[label and switch diagnostics](huc0/diagnostics.md#labels-jumps-and-switches)
and the [enum diagnostics](huc0/diagnostics.md#closed-enums) against the
catalog. The evaluator has a separate
[err-eval-enum](huc1/diagnostics.md#err-eval-enum) entry. Keep the
default warning set unchanged.

- Accept labels across line breaks and comments and reuse within
  sibling blocks. Reject two prefixes on one statement, a duplicate
  in a block or shadowing in either order, even with no jumps. Check
  [err-multiple-labels](huc0/diagnostics.md#err-multiple-labels),
  [err-label-shadow](huc0/diagnostics.md#err-label-shadow) and
  [err-unknown-label](huc0/diagnostics.md#err-unknown-label)
  with both authored and inserted code. A variable alone supplies no
  target. Check `label retry: client::open();`, a missing `label` or
  colon, `label done: {}`, a missing statement and `c::label()`.
- Allow a jump over an entire nested block containing locals. Reject
  entry into a nested or sibling scope, a jump between case bodies
  and a jump past a binding still in scope at the target, including
  fixed `[noinit]` and `[result]` locals. Check a moved owner on a
  back edge. Jump back across active, dropped, moved and uninitialized
  locals. Check which cleanups run on each path. A `[noinit]`
  declaration starts `Inactive` again.
- Check [labeled loop exits](huc0/huc0-specification.md#733-labeled-loop-exits).
  Accept both forms with and without a name, also from switch arms.
  Reject `break label rows;` and `continue label rows;`. Require
  [err-unknown-label](huc0/diagnostics.md#err-unknown-label)
  for a variable without a label. Require
  [err-loop-target](huc0/diagnostics.md#err-loop-target)
  and a declaration note for a block or a loop that does not enclose
  the exit. Require
  [err-loop-control](huc0/diagnostics.md#err-loop-control)
  for an unnamed exit outside a loop.
- Run the grid example on four rows of two cells. Put `skip_row` at
  `(0, 0)`, `target` at `(2, 0)` and ordinary values elsewhere.
  Visit exactly `(0, 0)`, `(1, 0)`, `(1, 1)` and `(2, 0)`. Each
  loop's update list runs twice. Repeat with an outer `while` and
  count condition evaluations. Check that a named exit bypasses
  intervening loop joins and cleanup skips moved header values.
- Check the
  [`scan` example](huc1/huc1-specification.md#582-labels-after-preparation)
  in compiler execution and reparsed HUC0. Require 0, 1 and 2 for
  arguments 1, 5 and 0. Check both printed exit names. Test a named
  `continue` and an update counter in authored and inserted code,
  including an authored exit in a generated loop. Keep the insertion
  origin on a failing exit. A discarded `if1` supplies no label.
  Reject a label on a compile-time loop. Compare cleanup order in both bodies.
- Reject missing cases, an empty case list, a global as a case value,
  a case of a different enum, duplicates after conversion, a C-style
  colon, a nonfinal `else` or a second `else`. Check duplicates within
  one list and across arms. Exercise full `u8` and `bool` coverage and
  an incomplete `u64` set without overflowing the cardinality. Accept
  `case 'a'` and a suffixed literal for a `u8` selector when the value
  fits. Check `-128` and `-128i8` with an `i8` selector. Reject `-129i8` and
  `256u8` even with a wider selector. Reject `-1` for `u8`. Require a duplicate
  diagnostic for `-1u8` and `255` with an `i32` selector, and for `-128i8` and
  `-128`.
- Compare equally hinted arms with one and three values. Check that
  their total weights agree, allowing for rounding, and the default
  weight comes first. Check an explicit `else` separately from the
  impossible default edge of an exhaustive switch without `else`.
- Check the [enum examples](huc0/huc0-specification.md#411-closed-enums)
  for qualification, earlier declarations, alias chains, exact offsets,
  overflow, collisions and named zero. Test both signedness choices for
  `c8`. Check all six comparison operators on two values of one enum.
  Reject implicit conversion, `as<E>(raw)`, `as<T>(e)` to a type other
  than the representation, a mismatched operand type, an unnamed
  literal and lifecycle methods. Reject a native enum in a C signature,
  including through aliases and pointers, and as a variadic argument.
- Check the printed and reparsed HUC0 for shared specialization
  identity between an enum value and its alias, preserved declarations
  and the original qualified name for a materialized value. A computed
  invalid conversion fails when required constant evaluation or
  compiler execution reaches it.
  Never run an invalid conversion in a native test.

#### Bit reinterpretation and field offsets

Verify the
[diagnostics](huc0/diagnostics.md#bit-reinterpretation-and-field-offsets)
and their source locations. Check both grammars and reparse the HUC0
text printed after
[staging](huc1/huc1-specification.md#583-bit-reinterpretation-and-field-offsets).

- **Syntax.** Accept `bit_as<u32>(old x,)`,
  `offset_of<Packet>(.header.length,)` and
  `offset_of<c::struct_Event>(.old)`. Reject missing or extra operands.
  For `offset_of<Packet>(header.length)` point to the missing dot.
  Reject an index, call, `->`, `.[active]` or `old` operand in a path.
  Keep a local named `header` in scope to test field lookup.
- **Bits.** Count one evaluation of an operand with effects. Check the
  normal early evaluation of `old`. Check nested `u8[2][2]` on little-
  and big-endian targets and `usize` and `isize` on 32- and 64-bit
  targets.
- **Preserving bits.** Round-trip `1.0f32`, both signs of zero and
  NaNs constructed with `bit_as`. Check the
  [sign examples](huc0/huc0-specification.md#551-reinterpreting-bits-with-bit_as)
  in the evaluator and the reparsed program. Repeat for `f64`.
  Include quiet and signaling NaNs. Copies, unary `+` and same-type
  floating casts preserve all bits. Unary `-` flips only the sign.
  Verify exact printing and distinct specialization keys for the two zeros
  and for different NaN payloads.
- **Arithmetic NaNs.** In compiler execution require
  `bit_as<u32>(0.0f32 / 0.0f32)` to give `0x7fc00000u32` and the
  `f64` equivalent to give `0x7ff8000000000000u64` on every host.
  Test binary arithmetic and both floating width conversions with
  a nonzero input payload. Check that negating the canonical result
  sets its sign bit. For native arithmetic and global initializers
  check only that the result is a NaN. Check the signs of infinities
  from division by positive and negative zero in both modes.
- **Invalid representations.** Reject `bit_as<u32>(1.0)`, a pointer,
  function address or slot, `bool`, closed enum, structure, union or
  array of an excluded element type. Test the source and destination
  independently. Reinterpret a partly written array in the evaluator
  and require [err-eval-unwritten](huc1/diagnostics.md#err-eval-unwritten)
  only on a reached path. Never execute that read in a native test.
- **Layout.** Compare nested, inherited, virtual, packed and imported
  field offsets against the target layout. Include a structure without
  an `init`, a C union member at zero and an under-aligned field whose
  address is forbidden. Reject bit-fields, methods, missing fields,
  pointer traversal and unresolved layouts.
- **Field offsets at the use.** Use the
  [`Frame` example](huc0/huc0-specification.md#674-target-layout-queries).
  Accept both the global below the definition and a method placed above
  the field. Accept `self.count` there too. Move the global above the
  definition. With a forward report an incomplete type, without one
  report an unknown name. Point to the first invalid path component
  when the type is complete.
- **Immediate offsets.** Reject a `let1` initializer or `if1` condition
  needing a still-incomplete HUC layout, even for the first field.
  Repeat after completion and require success. Check a C record
  before and after its definition, directly and through a generic.
  Only requests supplied with the complete C record may succeed.
- **Printed layout queries.** Stage the
  [`Packet` example](huc1/huc1-specification.md#field-offsets).
  Keep `offset_of<Packet>(.header.length)` in the ordinary initializer.
  Print the array bounds and alignment as literals. On the stated
  layout, check offset 8, size 12 and alignment 4. In a standalone
  copy of the output, swap the fields of `Header`. Check that the
  offset becomes 4 while size and alignment stay the same. Removing
  `length` must give a field diagnostic. Regenerate after the swap
  and check that the prefix count changes from 8 to 4.
- **Constants.** At `-O0` build globals initialized by both intrinsics
  without `main`. Check the data and absence of startup code. A fixed
  global read inside `bit_as` still requires runtime initialization.
  Reject both expressions in literal-only HUC0 positions. Check that
  HUC1 prints literal array counts and integer attributes there.

#### Diagnostic cases

Use compile-only fixtures for unchecked runtime violations. Check one
primary code, the arguments and the relevant notes. Run each positive
case with default settings and with the warning disabled. The required
errors and the meaning of each valid program must stay the same.

| Code | Trigger | Control |
|---|---|---|
| [warn-self-address](huc0/diagnostics.md#warn-self-address) | An init publishes a field address in a global | Declare the enclosing type `[norelocate]` |
| [warn-result-alias](huc0/diagnostics.md#warn-result-alias) | `table = rebuild(old &table);` | `table = rebuild(&(old table));` for a tracked local |
| [warn-global-order](huc0/diagnostics.md#warn-global-order) | Two direct calls reach a later global, including a recursive call graph | An earlier global or only an unresolved indirect call |
| [warn-byte-slot](huc0/diagnostics.md#warn-byte-slot) | On an aligned `u8[16]`, an eight-byte word requiring alignment eight at offsets 4, 12 and 16 | Offset 8 fits. Casting or forming the end alone uses no bytes |
| [warn-return-local-address](huc0/diagnostics.md#warn-return-local-address) | Return `&n` for a by-value parameter, a pointer to an owned receiver's field, or a local array address on one arm | Return a pointer parameter or the address of a borrowed receiver's field |
| [warn-discarded-value](huc0/diagnostics.md#warn-discarded-value) | `n == read();`, a bare function name or `i + 1` in a loop update | `n = read();`, `read();`, `ready && run();` or `i += 1` |

- [Direct field checks](../tests/negative/partial-moves.huc0) cover
  borrowed returns, overlapping arguments, explicit drops and custom
  destructors. Compare a missing whole child with a missing part of a
  surviving child. Keep disjoint siblings usable.
- [Lifetime evidence](../tests/negative/empty-slots.huc0) covers
  copies of pointers in fixed bindings, jumps, opaque repairs and guarded
  cleanup. A flag write cannot restore the lifetime. Test a dead repair behind
  `if (false)` and a cancelled cleanup behind `if (true)`.
- [Changed addresses](../tests/unit/Lifetimes.cpp) cover stores, calls
  and loops. A change can invalidate a match. A saved copy keeps the old
  value. Compare indexing, addition and subtraction of signed offsets.
- [Lifetime regressions](../tests/lifetimes/README.md) check use and
  cause locations, repairs and executable examples. Run the extended
  selections against independent models and larger functions.
- [Receiver cleanup](../tests/execute/partial-moves.huc0) checks both
  arms of a conditional move in a method and an initializer. A user
  destructor can publish an address for subsequent construction.
- Refill an array through a loop and a C structure through its fields.
  Copy both complete values. Read a known missing element or field
  separately and reject it. Require construction of each HUC record
  as a whole.
- [Replacement](../tests/negative/replacement.huc0) must accept
  `init_at(&n, n + 1);` and a plain Basic copy `init_at(&p, p);`.
  Reject `init_at(&p, Pair(p.b, p.a));`. Preserve the early lifetime
  boundary when an in-place initializer never returns.
- Check [overlapping union members](../tests/negative/union-overlap.huc0)
  and [Basic union copies](../tests/negative/union-copy.huc0).
  Uncertainty in the lifetime pass gives no message even with `-Wall`.
- Repeat the byte cases for `init_at`, Advanced `drop_at` and scalar loads and
  stores. Test pointer arithmetic before and after a cast, exact fit,
  and weak base alignment alone. In an aligned `u8[12]` at offset 8,
  specialize for `u32` and `u64`. Only the latter exceeds capacity.
  Run a dynamic case in the evaluator and check its stack.
- Prepare the `renew` example from HUC1 specification section 5.8
  for Basic, relocatable Advanced and non-relocatable types. Check
  discarded `if1` arms, separate generation sites, preservation
  of all markers and the same lifetime checks on printed text.
  Report an executed invalid cleanup even when static evidence was
  insufficient.
- For [warn-array-bounds](huc0/diagnostics.md#warn-array-bounds),
  compare `&a[N]` with `&a[-1]`, `&a[N + 1]`, a value read at `a[N]`
  and `&a[N].field`. Check inactive arrays and under-aligned fields
  still get the required address or state error.

### 13.4 Execute tests

Verify LLVM IR, compile to objects, link, and test the implemented subset:

- typed address-taking and explicit integer-address casts with side-effecting
  operands evaluated once;
- scalar computation;
- argument side-effect ordering;
- temporary receivers surviving an outer observing call and then dropping
  in reverse order of completed initialization;
- cleanup boundaries for discarded results, local and field initializers,
  conditions on both outcomes, and `for` initialization and each update expression;
- loop-local header bindings and left-to-right multiple updates. Log
  cleanup of inner body, inner header and outer body on a `continue`
  to the outer loop. Only the outer header survives. Check that
  `break` to the outer loop also ends its header, while `goto` to
  its label runs the initializer again;
- `break` and `return` skipping updates while cleaning up active header
  storage, and header cleanup when the first condition is false;
- evaluated-path-only cleanup for short-circuit operands and `?:` arms;
- return-result binding before temporary cleanup, followed by local and
  parameter cleanup, with no cleanup of the value transferred to the caller;
- Run [variadics.huc1](huc1/examples/variadics.huc1) through
  translation and the standalone HUC0 driver. Check zero-argument
  callbacks, ordinary fieldwise initialization and skipped captures.
  Check that `#collect(.p, Pin(42));` builds the self-pointer in
  place and reject `pack(Pin(42))` for `[norelocate]`.
  Repeat a list of values and a list of calls to count side effects.
  Check [string pieces](huc1/use-cases-and-examples.md#78-variadic-builders)
  with embedded zeros, a temporary owner and a later reallocation.
- constructors and field initialization order;
- raw-pointer observation and Advanced-value consumption;
- a byte array starting with no live elements, partial initialization,
  Advanced pop, Basic copying and live-slot reuse, clear, and container relocation;
- one-slot optional storage without any default construction of its payload;
- optional Basic source destruction and reuse without that extra operation;
- arrays of scalars, pointers and Advanced values; nested suffix order;
  contextual and inferred literals, whole-array copy, reverse cleanup, and take;
- fieldwise inits and their long forms, `field = expression`, and
  `[noinit]` buffers carried through whole-aggregate copies and relocations;
- exact literal-only arithmetic versus typed wrapping, lossless mixed operands,
  mixed-sign comparisons, overload fit filtering, and array deduction;
- both columns of the tables in
  [section 5.2.1](huc0/huc0-specification.md#521-contextual-numeric-literals).
  Repeat `usize`, `isize` and `c8` on the first target with 32-bit pointers
  or an unsigned C `char`;
- target query results matching LLVM data layout, including cross targets;
- addresses of value and pointer slots, including fixed bindings;
- slot-address round trips and byte access without extra ownership operations;
- conditional relocations;
- Basic-value binding and assignment;
- explicit copy and destroy-first assignment. After the `old` operands
  run, destroy the old value before evaluating the rest of the right side.
- the hidden local of `(old e)` ends with its full expression, including
  a `for` update. A by-value argument binds early and the parameter
  receives it at call entry. `&(old x)` lasts until the statement ends.
- the left operand of `&&`, a conditional's test and a whole guarded
  expression inside `old`. For `(old p != null && p->ready())` with
  null `p`, skip the call. A skipped `if` body moves no value.
  Test a saved size with a flag changed by the old destructor.
- for [array addresses](huc0/examples/arrays.huc0), compare `&a[i]`
  at a computed length with `&a[0] + N`. Count each operand once.
  Cover fixed and writable arrays, nested rows, and structure elements.
- test the later marked refill in architecture section 12.1.1. Count
  one destruction of the replacement before the outer call. Test
  `init_at` with a saved index and `old take` with its default cleanup.
  Inspect checking-build fills after transfer to separate storage,
  and verify that coalesced live storage receives no fill.
- cleanup order with `old`: in `(old Guard(make_text().view())).inspect();`
  the text is alive while `inspect` runs, and the guard is destroyed before
  the text, as in the same line with no `old`; in
  `f(a().read(), (old b().read()))`, with a `read` that borrows its
  receiver, the temporary of `b()` is built first and destroyed last,
  which is the reverse of the same line with no `old`;
- the type of an `old` operand: `x * (old 2)` types `2` as `x`, as
  `x * (2)` does;
- copying null raw pointers;
- bitwise relocation and whole-source deactivation;
- Basic self-assignment, `old` and explicit preparation for self-copying.
  Reject tracked self-assignment and the same operation through a
  fixed pointer binding to an Advanced value,
- relocation of nested Advanced aggregates with exactly-once destination
  cleanup and no inactive-source cleanup;
- extraction from manually managed slots with initialized-range bookkeeping,
  including a pop-style return without copying or a replacement value;
- single evaluation of pointer sources with unchanged pointer addresses and
  no source clearing or per-element flags;
- [Partial moves](../tests/execute/partial-moves.huc0) test nested
  branches, loops, inherited fields, replacement and reverse cleanup.
  Count the actual drops on each path. Repair indirect extractions
  with `init_at` or adjust the container's initialized range.
- Basic `take` from fixed values, raw pointers, structures without
  a default `init`, bit-fields and packed fields. The source stays
  unchanged.
- Advanced `take` default construction at the source address, single operand
  evaluation, unchanged source cleanup, and exactly-once result cleanup;
- `destination = take source` with separate slots, and discarded
  `take` results, tested at `-O0` and with optimization; an Advanced
  self-take assignment is an error for both a local and a fixed pointer binding,
- single evaluation and pointer-before-initializer ordering for `init_at`;
- both `init_at` orders, `old` operands first, no old cleanup, no
  result pointer, and no enclosing-lifetime end. A large Basic copy
  needs no second array on the stack.
- selected `?:` arms forwarding result slots, including nested conditionals,
  take arms, and factories; never execute self-copy through a selected arm;
- array-literal assignment's order: `old` operands first, then drop in
  reverse, then each element finished in turn;
- a fieldwise copy beside a `drop`, and through an abstract base that
  declares one beside a virtual `drop`; base first, then fields. Check the
  errors of a fieldwise copy with `[nocopy]`, or with a field or a base
  part that cannot be copied, and that an Advanced structure with no
  `copy` declaration is not copied (section 13.8);
- a wrapper with a copyable non-relocatable field: reject binding from an
  existing wrapper, but accept its fieldwise `copy`, which copies that
  field in place;
- `is_copyable` and `is_default_initializable` answers, and generic types
  whose `if1`-guarded `copy` and default-filling methods appear only for
  element types that support them;
- `[norelocate]` types built through constructors, factories, `copy`, array
  literals, by-value arguments, and conditional temporaries, with final
  `&self` addresses at `-O0` and optimized;
- `drop` on direct fields, locals and parameters, in branches and loops.
  Check exactly-once cleanup, reinitialization and Basic no-ops,
- manual construction from Basic, relocated Advanced, copied, constructor,
  and function-result initializers. Check `&self` against the supplied slot
  for a direct constructor and for a non-relocatable factory result;
- construct/extract/reconstruct/destruct cycles in manually managed slots;
- manual destruction of nested fields, unchanged pointer addresses, and
  continued use of the backing allocation after the value is destroyed;
- both alias cases: restoring a destroyed automatic local before its cleanup,
  and manually cleaning a value constructed in a root tracked as Inactive;
- user `drop` and reverse field cleanup;
- module imports;
- the same functions producing equal results through `@` and at run
  time, covering structures, methods, pointers, raw storage, and strict IEEE
  floating point;
- the [widening example](huc0/huc0-specification.md#521-contextual-numeric-literals)
  in the evaluator and in emitted HUC0 at `-O0` and `-O2`. Preserve 16777217
  for the unsuffixed `f64` initialization and 16777216 after `f32` rounding.
  Check subnormals and rounded zeros through printing and reparsing.
- a library container whose allocator selects compile-time allocation, built
  across several compiler calls in a `let1 mut` and destroyed at the end of
  translation;
- source positions printed by a running program: both pairs in hand-written
  HUC0, also with inlining and as initializers of fixed globals; the written
  and the staged position after staging, for ordinary code, two
  specializations of one generic, an imported HUC1 module, a wrapped block,
  a captured argument and a check builder that reports the line of its
  `#`, also through two levels of builders and a module action;
- Exercise both source queries in a `let1` initializer and an `if1`
  condition. Substitute a builder's line as a typed number. Capture,
  forward and insert `count + staged_line()` twice with distinct lines.
  Print a shared helper's nested `staged_line()` once.
- staged calls as arguments: `#builder(staged_line());`,
  `#builder(staged_file());`, and
  `#builder(false && (staged_line() != 0u32));` are captured and printed as
  written, like `count + staged_line()`. Keep `#builder(where_staged());`
  unevaluated. Reject an explicit `@where_staged()` if it reads the
  staged position, also inside a capture.
- source positions that are never read:
  `let1 quiet: bool = false && (staged_line() != 0u32);` gives `false` with
  no error, and a helper inserted from two lines is still shared when its
  `source_line()` call stands in an unselected `if1` branch;
- inheritance, with the standalone example
  `docs/huc0/examples/inheritance.huc0` as the first case: a virtual call
  through a base pointer reaching the override, over two and three levels;
  `self.Base::method()` reaching the base's version while
  `as<Base*>(&self)->method()` dispatches; construction base first, with a
  virtual call from the base's `init` reaching the base's method; destruction
  through a base pointer with and without a virtual `drop`; a pointer converted
  up keeping its address and null, and never gaining `mut`; sizes and offsets
  of plain and virtual hierarchies;
- slicing: a copy through a base pointer, and one from `base`, that is exactly
  the base, with the original unchanged; an assignment through a base pointer,
  including `*p = copy b` for an Advanced base, after which the override is
  still reached and the derived fields keep their values; `init_at(p,
  Base(...))` on fresh storage and over the base part of a virtual derived
  object in manual storage, after which a call through `p` reaches the base's
  version; Basic and Advanced `take *p`, with the override still reached
  afterward;
- value conversion: `as<Base>(value)` of a Basic object, leaving the source
  usable; of an Advanced object from a named object, a temporary, and a
  pointer, with the derived `drop` running once while the base fields are
  intact, and the base's `drop` once when the result dies;
  `as<Base>(d).consume()` for an inherited method with an owned receiver;
- a fieldwise init with the receiver alone and a fieldwise copy that include
  the base part, with an override reached through a base pointer to the
  copy;
- a container that relocates through pointers holding a leaf and a `[base]`
  structure by value;
- an abstract method, including one selected by `if1`, with no definition in
  an `impl`; reject a body on the abstract method, but accept an override in
  a derived structure. For abstract bases, their pointers, and the structures
  derived from them that are not abstract, check the four property queries
  and the resulting base-part operations
  ([example](huc1/examples/abstract-base-queries.huc1));
- `whole.[active] = false;` after rebuilding just a base in a virtual
  derived local, and in a local that holds such an object as a field: no
  derived cleanup runs. Check both runtime and compiler execution. After
  `drop_at(&whole)`, the statement is valid in both;
- full HUC1-to-program examples.

**Jumps and switches.** Compare the evaluator and emitted HUC0 at
`-O0` and `-O2` for the following defined programs.

- Start the [two-entry cycle](huc0/huc0-specification.md#732-labels-and-goto)
  on either side. Check outgoing jumps from nested scopes, a backward
  declaration crossing and a restart of a `for` initializer. Count
  destruction of delayed, moved and conditionally active owners. A
  jump out of a result local's scope must run any pending cleanup.
- Check a selector with side effects and an owning temporary. Record
  one evaluation and cleanup before the arm. Verify that `old` in
  an unselected arm does nothing. Build a fixed `[noinit, result]`
  local on each path and check the receiving address for a
  non-relocatable result. Test loop exits inside arms.
- Check sparse tags, both names of one value, offsets from an alias,
  native scalar transport and both conversion directions. A global
  enumerator initializer needs no startup code. Test omitted defaults
  for locals, fields, arrays and globals with and without a named zero.
- For [generated labels](huc1/huc1-specification.md#582-labels-after-preparation)
  run `twice`, then check both declaration conflicts and their origins.
  Test jumps over inserted bindings, labels discarded by `if1`,
  two prefixes produced by insertion and nested wrappers. A compile-time
  loop supplies no ordinary loop target.

**Base conversion during replacement.** Run the
[assignment example](huc0/value-semantics.md#8-destroy-first-assignment)
at `-O0` and `-O2` and with evaluator-local state during compiler execution.
Record 3 for selecting the destination, 1 for destroying the old parent,
2 for cleaning up the derived part and 5 for destroying the new parent.

| Assignment | Expected log |
|---|---|
| `*slot(&current) = as<Parent>(incoming);` | `3125` |
| `*slot(&current) = relay(as<Parent>(incoming));` with an identity function | `3125` |
| `*slot(&current) = (old as<Parent>(incoming));` | `2315` |
| `let dst: mut Parent* = slot(&current); *dst = (old as<Parent>(incoming));` | `3215` |

Cover a named destination, a first assignment to a `[noinit]` local,
an explicitly prepared value and both incoming states of a MaybeActive
root. Expect destination cleanup only for a live value. Exercise both
arms of a conditional and check that an unselected conversion leaves
its source active. Keep the error for `old` inside a guarded arm.

**Ordinary lookup and fatal runtime errors.** Test a forward declaration,
an imported function and a function value named `panic`. A returning
function must be able to return 7 to HUC or to a C caller. In a child
process, with the same declaration in scope, reach an abstract method
indirectly during `init` or `drop`. Check the diagnostic and termination
at both optimization levels. There is no required exit status.

During compiler execution, the returning function gives 7. A reached
abstract slot gives [err-eval-panic](huc1/diagnostics.md#err-eval-panic)
with the triggering expression and evaluation trace. An unselected
call gives no diagnostic. Exercise both branches of
[`checked_count`](huc1/huc1-specification.md#36-explicit-compile-time-errors).
Expect [err-user](huc1/diagnostics.md#err-user) for a negative argument
during compiler execution.

Build the C++20 compiler itself with ASan and UBSan in development and CI to
detect bugs in the compiler implementation, including its backend code.

Instrumenting generated HUC programs is separate work. ASan needs LLVM's
instrumentation pass, the appropriate IR annotations, and its target runtime.
UBSan-style checks need explicit HUC lowering before optimization can exploit
the unchecked operation: feeding HUC-generated IR to Clang with
`-fsanitize=undefined` does not recreate Clang's source-level checks. Track this
support separately rather than treating sanitizer flags as complete coverage.
Keep explicit cleanup counters and expected-result tests even when sanitizers
are enabled. Tests must not treat intentional HUC undefined behavior as a
required result.

### 13.5 Fuzz and determinism tests

Fuzz:

- lexer;
- HUC0 parser;
- HUC1 delimiter scanner;
- selected-body parser;
- interpreter inputs;
- specialization pattern matcher.

Compile the same input repeatedly with different allocator and hash seeds and
require byte-identical HUC0 and normalized LLVM IR artifacts for the same
target, options, and pinned LLVM version.

Stage `Vector<usize>` and `Vector<u64>` in both request orders. With 64-bit
pointers both runs print one structure with the same name, and for a generic
variable `value<T: auto>`, `value<usize>` and `value<u64>` are one variable.
With 32-bit pointers both runs print two structures, and each type keeps its
name.

Implement the independent consistency tests of
[architecture section 17.6](compiler-architecture.md#176-tests-that-check-the-compiler-against-itself):

- scanner/lexer delimiter agreement, and parser/grammar syntax agreement;
- parse/print/parse round trips;
- HUC1/HUC0 semantic agreement after the textual boundary;
- definition versus completeness contexts for HUC and foreign type arguments,
  including nested forwarding, early aliases, pointer-only use, and reuse of
  a body prepared with a more complete view; no caller-side free-function
  candidate may enter lookup;
- C fact history compared with C probes at each block boundary, plus separate
  end-of-unit and imported views;
- identical C preprocessing during staging and lowering, including
  `__LINE__`, `__FILE__`, and the accepted and rejected optimization levels;
- MIR verification after each stage;
- cleanup execution in the interpreter and through LLVM at multiple
  optimization levels, on defined programs with independent expected results.

Test diagnostic classification separately: invalid generated HUC syntax
indicates a compiler bug, while invalid C inline assembly discovered only
during code generation remains a user diagnostic. Run the compiler itself
under ASan and UBSan; generated-program sanitizer support is a separate feature.

### 13.6 Function values, base access, and direct-result `take`

These tests cover HUC0 specification sections 4.11, 4.10.5 to 4.10.9, and
6.6.1. Architecture section 13.9 describes the lowering. Compile and run
each positive case at unoptimized and optimized settings.

Compile and run each positive case at unoptimized and optimized settings.

- The order of `dst = take src`: record the `drop` of the old `dst` and the
  `init` of the new `src`. Use a `drop` that changes a separate source. The
  destination then receives the changed value. With the two statements of
  HUC0 specification section 6.6.1 it receives the original. Check the address
  that the default `init` sees, and that each place expression runs once.
- Unoptimized MIR for `*p = take *q` with separate slots has one relocation
  straight into `*p`, no other `T`, and no branch on the two addresses. Compile
  the cases with equal or overlapping slots, and do not run them.
- The owning list of HUC0 specification section 6.6.1. Reject the
  one-line form when a fixed pointer binding proves the read after destruction.
  The two-statement form frees exactly the first node.
- `return take *p`, a by-value argument, a selected arm of `?:`, an array
  element, and `init_at(pointer, take *p)` over live storage, which runs
  no old `drop`. A discarded result is destroyed once. A Basic `x = take x` is
  unchanged. Taking a `[norelocate]` value stays an error.
- A function value in a local, a parameter, a result, a field, an array
  element, and a global. Call it in each place.
- One address: two uses of one name compare equal, and two different functions
  compare unequal.
- A mutable function value starts as null, and a condition tests it.
- The function value is evaluated before the arguments.
- Through a function value, relocate an eligible existing Advanced argument.
  For a fresh non-relocatable argument or result assert its final address;
  for a relocatable one assert value and cleanup, not address equality.
- Method values for `&self`, `&mut self`, and an owned receiver. A free
  function with the same parameter list is stored in the same variable.
- `Type::method(object, arguments)` gives the same result as the method call.
- An inherited method named through the base and through a derived structure
  gives the same address for a method that is not virtual. `Base::method` cast
  to the type of `Derived::method` compares equal to `Derived::method`, and a
  call through it reaches the method.
- Name one virtual method through its base and through a leaf. The two slot
  types have different receivers; both calls on the same leaf object reach its
  override. `Base::method(pointer)` also dispatches.
- Put `Base::method` and a written dispatching wrapper in a plain callback
  table. On the same derived object the first calls the base body and the
  second reaches the override. Check unoptimized lowering of the first: the
  stored address names the body itself, with no forwarding function.
- A call through a type that differs only in pointers: a method cast to a type
  that takes `mut u8*`, called with the object's address; a function that takes
  a base pointer, called through a type with a derived pointer; a pointer
  result under another pointer type. Run these on each supported target.
- A call that names its structure: `pointer->Base::method()` on a derived
  object reaches `Base`'s version, through a pointer and on a value; a version
  from two levels up; a structure's own version through a pointer to that
  `[base]` structure; a method that is not virtual. Unoptimized IR has a direct
  call and no load from the table.
- The base entry: a constructor expression, a call result, and an existing
  value as the first entry; no base entry, with a base that has a default
  `init`; an abstract base. The constructor of the base sees the address of the
  object.
- The base part through `as<mut Base*>(&object)`, and through a saved pointer
  to the base: read, assign, `take`, `copy`, and `init_at`, in a plain and
  in a virtual hierarchy. Each acts on the base part only
  (HUC0 specification section 4.10.7). For `take` in an assignment, check the
  order of HUC0 specification section 6.6.1.
- `as<P>(pointer)` to the same pointer type, to that type with `mut` dropped,
  and to a pointer to a base. Each keeps the address, also for a null pointer.
  Required errors: a conversion down, a conversion to an unrelated structure,
  `Savings**` to `Account**`, and a conversion that adds `mut`.
- With an Advanced local `x`, `*as<mut Base*>(&x) = make_base(x)` and
  `f(as<Base*>(&x), x)` are required errors. The form with a saved pointer in
  HUC0 specification section 4.10.6 compiles, and it is not run.
- A field named `base` and a method named `base` in a structure that has a
  base. Both work as ordinary members.
- `fn [virtual]`: a value in a local, a parameter, a result, a field, an array
  element, and a global. A call dispatches over two and three levels, also for
  an abstract method. Two names of one method compare equal.
- Write the type above a virtual structure, above a derived one, inside the
  receiver itself, through an alias, and for a structure that is never
  defined. Let two virtual structures hold slots of each other.
- Test the first slot, a later slot, and null. Both methods compare unequal to
  null, pass `if (handler)`, and dispatch to the expected override. A
  default-initialized mutable callback and an explicitly null global compare
  equal to null and fail that condition; do not call them. In unoptimized IR,
  dispatch through a callback parameter uses two loads and one indirect call,
  with no null branch and no forwarding function.
- A named non-virtual call stays direct in unoptimized IR. Calling a plain
  callback parameter uses one indirect call.
- C: a `callconv(c)` value passed to C and returned from C; a C function name
  as a value; a C `typedef` name and the HUC spelling used as one type.
- `ptr_as` from a function value to `usize` and back.
- A global of a function type, initialized with a name, with `ptr_as` of a
  name, and with `null`.
- Required errors: `&function`; a call with wrong arguments; an assignment
  between function types that differ in `mut`, in a base pointer, or in the
  calling convention; `init`, `copy`, `drop`, an intrinsic, or a `gpu_kernel`
  function as a value; `object.method` or `object.Type::method` with no call;
  `mut fn(...)`; a parameter of type `void` or `never`;
  an attribute other than `callconv` and `virtual` in a function type; a
  variadic C function as a value; an inherited method with an owned receiver
  named through a derived structure; `<` between function values; a type alias
  that uses itself; `as<F>` of a function value whose type is not `F`; a call
  through a function value on a target with no indirect calls.
- Required errors for a call that names its structure: a structure that is not
  the object's structure or one of its bases; a method that is abstract in the
  named structure; `object.Type::field`; an owned receiver on a derived object.
- Required errors for the base entry: an entry with no name that is not first;
  a base entry in a structure with no base; an expression of another type; no
  base entry when the base has no default `init`; an expression that is
  not a constructor expression, for an abstract base.
- Required errors for the removed member, in a structure that declares no
  member named `base`: `object.base`, `pointer->base`, `self.base.method()`,
  and the entry `base = expression`.
- Required errors for `fn [virtual]`: a free function, a static function, a
  method that is not virtual, or a wrong receiver or signature as a value; a
  first parameter that is not a pointer to a HUC structure; a virtual call in
  any spelling above the definition of the structure; a call through the type
  on a plain structure, which still accepts `null` and comparisons;
  `callconv` together with `virtual`; a conversion to or from a plain
  function type; `ptr_as` of a slot value, or to a `[virtual]` type.
- Initialize, assign, pass, and return the same virtual method name with plain
  and virtual destinations. Cover an inherited body, a leaf override, and a
  borrowed writable receiver. Reject a plain callback for an abstract method, a
  signature mismatch, or assignment from an already-formed slot.
- A virtual method name in parentheses and in the arms of `?:`: two names with
  a plain destination, two names with a virtual destination, and one name
  beside a plain function. In `==`, compare the name with a plain value and
  with a slot. Each use gives what HUC0 specification section 4.11.6 says.
  Required error: a name beside a plain function in `?:`, with a virtual
  destination.
- A virtual method name in `ptr_as`: to `usize`, and through a leaf to a type
  that takes a base pointer. Each result equals the same name stored in a plain
  local and cast in the same way. A call through it reaches that body, with no
  load from the table in unoptimized IR. Such a cast also initializes a global.
  Required error: the name of a method that is abstract in the named structure.
- Two `init` overloads that differ only in the kind of one callback parameter.
  The bare name of a virtual method with an implementation is a required error.
  A typed local of either kind picks its overload, and so does `as<F>(name)`
  with either type. Beside it, the bare name of an abstract method picks the
  `[virtual]` overload with no cast.
- In the [callback test](../tests/execute/slots.huc0), add an unrelated
  integer overload on either side of a callback overload. Check that the
  plain callback still calls the named implementation and the virtual
  callback still dispatches to the override.
- `size_of` and `align_of` of a `[virtual]` function type equal those of `u32`
  on a 64-bit target. An array of slots has four-byte elements. In unoptimized
  IR the slot is an `i32`, and the call widens it once. Test the table limit
  in the layout calculator with synthetic offsets. For the range check
  itself, an encoded value of `2^31 - 1` is accepted and `2^31` is a
  required error. For a table of eight-byte entries, an entry at byte
  offset `2^31 - 8` is accepted, and the next one, at `2^31`, is a required
  error.
- `as<F>` with a plain and with a `[virtual]` function type: of a virtual
  method name, of an abstract method's name for the `[virtual]` type, of
  `null`, and of a local of type `F`. Each result equals the same operand
  stored in a typed local, and unoptimized IR holds no conversion. The form
  also initializes a global. Required errors: an abstract method's name with a
  plain `F`, a name whose type differs in the receiver structure, a plain local
  with a `[virtual]` `F`, and a slot local with a plain `F`.
- `as<P>(null)` for a raw pointer type `P` is a null of type `P`, and it picks
  between two `init` overloads that take different pointer types.

**Staging.** These tests cover HUC1 specification section 5.12 and the
base-naming rules of HUC1 specification section 5.11:

- Store a free function in a function value and call it in the
  compiler. A deferred helper used only this way needs no program body.
  Reject a builder as a function value or angle argument.
- A function value that enters the program requests its function: the printed
  HUC0 holds the definition, and it lowers.
- A compiler value made with `ptr_as` to another function type prints with the
  cast. The printed HUC0 lowers, and the call reaches the function.
- A C function as an angle argument of another module's family: accepted when
  that module declares the same function; an error when it declares none, or
  one with another link name; an error for a `static` function whose name
  would be printed in that module's section. A `static` function passed to
  another module's compile-time helper that only compares it with null and
  returns a `bool` is accepted, and no name is printed. A HUC wrapper is
  accepted in each case.
- A binder that holds a free function prints a direct call. A virtual
  binder holding a method named through a `[base]` structure prints a
  dispatched call, and the call reaches the override. Pass the same name to a
  plain binder: its call on the same receiver reaches the named structure's
  body in both compiler execution and printed HUC0. Also test storing and
  reprinting that address, including after a pointer-only cast.
- A binder that holds a cast value, such as `Window::handle` cast to take a
  `mut u8*`: the printed call names the method and converts the pointer
  argument. The printed HUC0 lowers, and the call reaches the method. The same
  with a pointer result. With an incompatible signature, check that the cast
  remains on the callee; do not execute the invalid call.
- The same cast binder with a virtual `Window::handle` and an object of a
  derived structure: the printed call names the structure after `->` and
  converts the receiver. It reaches `Window`'s own version in compiler
  execution and in the printed HUC0, not the override.
- An exact implementation that is printed outside a destination of its own
  plain type, such as an operand of `==`: it prints as `as<F>` of the method
  name, with no helper binding and no wrapper. The same form initializes a
  printed global.
- For plain and virtual binders, accept null as a value. Reject a substituted
  null callee, even under an `if`; accept the `if1` guard in
  HUC1 specification section 5.12.3 and print no call. A nullable runtime
  parameter remains callable without an inserted check.
- A call that names its structure, with a specialization and with a binder as
  the structure: it prints with the concrete name and reaches that version. It
  is an error for a specialization where the method is abstract, or where the
  structure is not a base of the object.
- The base entry with a generic base, such as `: Box<T>(value)`. It prints with
  the concrete name of the base, and the printed HUC0 lowers.
- The old spellings of the base member in a generic body: `object.base`,
  `self.base.method()`, and `base = expression` are errors when the body is
  prepared, unless the structure declares a member named `base`.
- A read, an assignment, and `take` through a pointer to the base in compiler
  execution give what HUC1 specification section 5.11 says.
- Compare a destructor that mutates the source during compiler execution and in
  the staged HUC0: both take the changed value. The explicit temporary takes
  the original. Diagnose an executed Advanced self-take through a pointer in
  the evaluator, not an untaken branch. Verify that printing the runtime
  assignment
  `*dst = take *src` introduces no alias check or intermediate result object.
- Check all four `show` requests in HUC1 specification section 5.11. A checked
  upcast printed with concrete types retains the same root checks in standalone
  HUC0. `as<Base*>(pointer)` with a binder `Base` is accepted in a
  specialization where `Base` is the pointer's own structure.
- Request `Binding<i32>` and `Window<i32>` of HUC1 specification section
  5.12.8 in both orders. Move the `impl` below `call` and expect
  [err-late-impl](huc1/diagnostics.md#err-late-impl). Compile the printed
  calls through a known virtual and a known plain callback to `read`. For a
  plain receiver, infer a global from a slot value and compile the printed
  type.
- `fn [virtual]`: deduction and a pattern; a value in compiler execution that
  dispatches on a compile-time object; a value that enters the program and
  prints as a name in a typed destination. Infer the slot type from a bare
  virtual name with no expected type. Accept a leaf override by name in a plain
  binder; reject an already-stored slot or an abstract method there. Test the
  ambiguous overload pair of HUC1 specification section 5.12.2 and disambiguate
  it with plain and slot locals respectively, and with `as<F>` of the name for
  each type.
- Printing a construction of a structure with several inits: a slot and an
  exact implementation as compiler values, between inits that differ only in
  the callback kind; a `u8` compiler value between inits for `u8` and `i32`; a
  null slot; a null data pointer between two pointer types; a source literal
  that the selected init typed. The printed HUC0 selects the same init in each
  case. A structure with one init prints the same values bare. Also print a
  `u8` compiler value inside an array literal argument, between inits for
  `u8[1]` and `i32[1]`: it keeps its suffix.
- An `f32` compiler value made from `0.1`, passed to the only init of a
  structure, which takes an `f64`: it prints with its `f32` suffix, and the
  printed HUC0 gives the same `f64` as compiler execution. An `f64` compiler
  value prints bare there.
- Printing numbers for the target, compiled as separate HUC0 files: the
  examples of HUC1 specification sections 5.9 and 5.12.6, `cell<3>`, a
  generated `case -128i8`, and all 256 values of a `c8` between inits for
  `c8` and `i32`.
- Deduction through a function type; a function-type pattern; an overloaded
  name with and without a typed destination.
- A `callconv(c)` function with a HUC body is called through a value in the
  compiler.
- Required errors: a family name alone as a value; `ptr_as<usize>` on a
  function value in the compiler; a call through a null function value in the
  compiler; a call in the compiler through a type that differs in more than
  pointers. Reject the special builder forms in function types.

### 13.7 Globals and type deduction

These tests cover HUC0 specification sections 2.2.2 and 2.2.3 and
HUC1 specification sections 5.2.1, 5.8.5, 5.13 and 5.14. Compile and run each
positive case at unoptimized and optimized settings.

#### Globals

**Accepted**

- A global array of a Basic structure, with an array literal of calls that
  select a fieldwise init: no startup code, at `-O0` and at `-O2`.
- A default-initialized global of a Basic structure whose `init` with no
  parameters is a fieldwise init: data, with no startup code. A field with
  a declaration initializer and no parameter gives its constant to the
  data, also for `false ? self.id : 42`. A default that uses `self` when it
  runs needs startup code.
- The same two globals with each `init` in its long form: each one has a
  runtime initializer. The program behaves the same, whether or not the
  optimizer turns the global into data.
- A global built through a fieldwise init in an Advanced structure: a
  runtime initializer.
- A field that calls a default `init` with a body makes the enclosing
  global's initializer a runtime initializer, even when that call is implicit.
- In a build with no `main`: a global of a Basic structure with a
  fieldwise init is accepted.
- A mutable global array of integers with no initializer gives zero
  storage and no code.
- A fixed global with a constant initializer is placed in read-only data.
- A Basic global with a call as its initializer: the call runs once,
  before `main`.
- Two globals with visible effects in their initializers, in one file and
  across the four-module example of
  HUC0 specification section 2.2.2: the order of effects.
- The same four modules as one flattened file give the same order.
- An Advanced global: its `init` runs before `main` and its `drop` after
  `main` returns, in reverse order with a second one.
- A global that names an earlier global's address in its initializer.
- A global of a type that cannot be relocated.
- A global initializer that makes an Advanced temporary with a visible
  `drop`: the temporary is destroyed before the next global's initializer
  runs.
- `let [noinit] mut counter: u32;` as a global: no startup code is emitted,
  and the global is accepted in a build with no `main`.
- Assigning to an Advanced global during the run destroys the old value
  then, and the new one at the end.
- `take` from an Advanced global leaves a live value; the end destroys it
  once.
- A local of `main` whose `drop` writes through a global logger: the
  local is destroyed first, and the logger after it.
- `let held: File = log_file;` from a `mut` global, followed by
  `init_at(&log_file, ...)`: one destruction of each value.
- A program that calls `c::exit` runs no global destruction.
- A program with only constant Basic globals has no startup or shutdown
  function.

**Rejected**

- A fixed global with no initializer.
- An initializer that names a later global.
- `drop` of a global, and an assignment to `.[active]` of a global.
- In a build with no `main`: a global with a runtime initializer, and an
  Advanced global.
- In a build with no `main`: `let value: Outer = Outer();` where a field
  of `Outer` has a type with a non-fieldwise `init`, and a global initialized
  with `*(&earlier)`.
- In a build with no `main`: a global of a Basic structure whose `init` is
  the long form of a fieldwise one, at every optimization level. The
  message names the global.
- Moving out of a fixed global, and out of a global whose type cannot be
  relocated.

**Not diagnosed**

- The early read through a function compiles. A test only checks that the
  compiler accepts it and adds no check.

#### Constant initializers

Test [the global rules](huc0/huc0-specification.md#223-constant-initializers)
at `-O0` and `-O2`. Keep objects observable through a separate
caller. Verify the object data and linked pointer values for valid
cases. Check the [diagnostics](huc0/diagnostics.md#constant-initializers)
for invalid operations without executing them.

- Build constant conversions, `address`, `next`, `before_end`,
  `table`, `sentinel` and `ring` without `main`. Check for no
  startup routine. Accept equivalent relocations. With the example
  layout verify byte offsets 24, 28 and 32, including an offset
  added to a pointer that already has one. Both links in a copied
  ring must still point into the original.
- Cover strings, multidimensional arrays, inherited and imported
  fields, C enumeration constants and nested aggregates. Reject an
  invalid intermediate index, taking an unaddressable field's
  address, added write permission, a self-read and an undeclared
  name. The final direct index alone may name the end.
- Test [runtime self-links](../tests/execute/runtime-self-links.huc0)
  with a choice inside the index and a choice between two addresses.
  Check evaluation order, one call per selected index and no call
  on a skipped path. A reached runtime index without `main` gets
  [err-global-startup](huc0/diagnostics.md#err-global-startup).
  A direct read in the index or through a stored pointer field gets
  [err-global-self-read](huc0/diagnostics.md#err-global-self-read),
  even in a skipped operand.
  [Test loads through the global's own address](../tests/unit/Constants.cpp)
  by rejecting `*&n`, `(&ring[1])->next` and `(&t[0])[1]` while allowing
  `&*&n` and `&(&t[0])[1]` to form addresses.
  Check calls from the index for early reads of later globals.
- Test `page`, `mixed`, `adjacent`, `&row->value` and a fixed
  global index separately. Each needs runtime initialization.
  Reject each without `main`. With `main` compare `adjacent`
  against the equality computed at runtime.
- Compare `&"abc"[1]` and `&"bc"[0]` at startup and again in a
  function. Link the same object with suffix merging enabled and
  disabled. Require agreement within each executable. Check that
  [a literal whose address escapes](../tests/unit/CodeGen.cpp) has
  one address across static data and runtime uses.
- Reject ordering and subtraction of those unrelated pointers during
  required constant evaluation. In the
  [integer cases](../tests/unit/Constants.cpp)
  convert both to `usize` first. Check unsigned ordering and wrapping
  subtraction against the addresses observed at runtime.
- With and without `main`, reject `1i32 / 0i32`, `1i32 % 0i32`,
  `2147483647i32 + 1i32`, `1u32 << 32u32` and `&x < &y` at the
  operator. Keep the literal errors for `1 / 0` and `1u32 << 32`. Reject
  `-128i8 % -1i8` when it is reached, and accept `-128i8 % -1i16` as zero.
  Accept `255u8 + 1u8` as zero and `1.0 / -0.0` as negative infinity.
- Reject `pick` at its cast before choosing an arm. Repeat with the
  same condition left of `&&` and `||` and a runtime call on the
  right. Repeat inside an array with a runtime call in another
  element, in both orders. A runtime condition alone requires startup.
  As a local declaration, `pick` requires no constant evaluation
  and gets
  [warn-undefined-operation](huc0/diagnostics.md#warn-undefined-operation)
  at its cast.
- Check both paths of all three operators. A skipped call needs no
  startup. Give no error or warning for skipped typed overflow,
  a skipped computed cast as in `skip`, or a skipped invalid index.
  Still reject an unknown name or a literal-only zero divisor there.
- Reject `small` and `enum_as<Kind>(1u8 + 2u8)` in constant globals
  even with `main`. Give only the specific error.
- In [staged output](huc1/huc1-specification.md#585-constant-initializers),
  check the selected symbol and field path for `cell<3>`. Diagnose
  `cell<4>` at the index with the request site. Reparse self-links
  and check one concrete symbol per specialization. Repeat the
  typed overflow, `pick` and `pair` cases after substitution. Check
  the request site and one warning per site in a combined build.
  Test an untaken ordinary path and a discarded `if1` arm separately.

**Undefined operations.** Use `x` and `y` from
HUC0 specification section 2.2.3 and
[`Kind`](huc0/huc0-specification.md#411-closed-enums). Let functions `next_byte`, `next_kind` and `next_ptr` return `u8`,
`Kind` and `mut i32*` respectively. Compile each case separately.

```huc
let mut a: i32[3];
let overflow: i32[2] = [2147483647i32 + 1i32, next_byte()];
let division: i32[2] = [1i32 / 0i32, next_byte()];
let shift: u32[2] = [1u32 << 32u32, next_byte()];
let order: bool[2] = [&x < &y, next_byte() == 0];
let kinds: Kind[2] = [enum_as<Kind>(1u8 + 2u8), next_kind()];
let pointers: mut i32*[2] = [&a[0] + 4, next_ptr()];
let both: i32[3] = [2147483647i32 + 1i32, next_byte(), 1i32 / 0i32];
```

- With `main`, enable
  [warn-undefined-operation](huc0/diagnostics.md#warn-undefined-operation)
  and [warn-array-bounds](huc0/diagnostics.md#warn-array-bounds).
  Accept `pair` and each two-element array above. Expect one
  `warn-undefined-operation` at the invalid operation in either element
  order. Without `main`, require
  [err-global-startup](huc0/diagnostics.md#err-global-startup).
- For `both`, expect exactly two warnings, one at `+` and one at `/`.
  Move the call to the first and last positions and repeat.
- In `pointers`, replace `&a[0] + 4` with `&a[0] + 3` for a valid
  end pointer and no warning. Using `&a[4]` gives only
  `warn-array-bounds`. As a constant initializer on its own,
  `&a[0] + 4` is an error at `+`.
- Repeat each operation in a function and behind a runtime condition.
  For an unknown left operand warn at `n / 0i32`, `n << 32u32` and
  `byte %= 255u8 + 1`, and accept `byte <<= 7u32`.
- Check silence for an unknown input, code that cannot run, an address
  as the divisor and a valid narrowing conversion. Disabling the
  warning leaves classification and errors unchanged.

**Imported C thread storage.** Given `_Thread_local int count;`
in a C block and `let p: mut i32* = &c::count;`, reject the ordinary
global without `main`. With `main`, capture the address once at
startup. Check that `p == &c::count` on the startup thread. On a
worker, `p` must still equal the startup address and differ from
the worker's `&c::count`. Keep both threads alive and compare
addresses without dereferencing a foreign thread's slot.

Repeat with a C field, an array element and a HUC function returning
the address. Check direct and inlined calls at both optimization
levels. Verify the stored pointer survives optimization. This test
uses an existing C declaration and needs no native thread attribute.

#### Type deduction

**`auto` in the type of a `let`**

- `auto*` from a writable and from a read-only pointer; both give a
  read-only pointer.
- `mut auto*` from a read-only pointer is rejected.
- `u8[auto]` and `auto[3]` from a literal; a wrong count is rejected.
- `auto[3]` from `[1u8, 2, 3]` gives `u8[3]`.
- `fn(i32) -> auto` from an overloaded name is rejected; from a name with
  one function it is accepted.
- A module-level `let1` with `auto` inside its type.
- `Vector<auto>` accepts a `Vector<i32>` and rejects an `i32`.
- `auto*` from a pointer to a derived structure keeps the derived type.
- `auto` in a parameter or a result is rejected.
- `pub let max_commands: auto = 64usize;` has the type that `usize` names,
  also when used from another module. For a 64-bit target it prints as
  `pub let max_commands: u64 = 64usize;`.
- A global table with `[auto]` is accepted, and the printed global has
  the full array type.
- `auto` in the type of a field is rejected, also with a default, as an
  array count and as a type argument.
- `let id: i32 = next_id();` as a field: `next_id` does not run during
  compilation; it runs once for each construction that uses the default,
  and not for a constructor that supplies the field.
- A local and a global with `auto` and no initializer are rejected.
- The printed HUC0 holds the full type and no `auto`.

**The permission forms**

- One `mut?` parameter: a writable and a read-only argument give two
  printed functions with plain types; a function requested once prints
  one.
- `mut?` in a function with no angle list is rejected, with the hint
  to add `<>`. With `<>`, a function that is never called prints nothing
  and reports no error from its body.
- For the `pick` method in HUC1 specification section 5.13.4,
  accept a fixed receiver with a writable argument. Reject a
  writable receiver with a read-only argument.
- `mut<self>` and `mut<meta::is_writable(self)>` in the same place
  accept and reject the same calls.
- Compare `mut<args[i]>` with `mut<meta::is_writable(args[i])>`.
  Check both permissions, a skipped index, an out-of-range index
  and a capture whose side effect must never run for this query.
  Keep `mut<flags[i]>` working for a compiler array of booleans.
- Match `mut<args_0>` in a forward to `mut<items[0]>` in its
  definition. Reject a different index. Check a dependent index
  before any concrete list exists without evaluating it.
- The `store` call of HUC1 specification section 5.13.4 is rejected; the
  same call with a
  writable `p` is accepted.
- The `either` function of HUC1 specification section 5.13.4 with all
  four pairs of arguments.
- An untyped `null` at the `mut?` position picks the read-only
  version; with no other source for the pointee type it is rejected.
- Reject a builder capture whose permission differs from the selected
  permission. Check `meta::is_writable` on a captured pointer.
- Storing the result of a writable call in a read-only pointer still runs
  the writable version; `as<Robot*>(...)` on the input runs the read-only
  one. A body with `if1 (meta::is_writable(...))` shows the difference.
- A `&mut? self` method called on a fixed and on a writable object.
- A write through a `mut<name>` pointer fails only in the read-only
  version; the same write under `if1 (meta::is_writable(name))` is
  accepted.
- `meta::is_writable` of a parameter with a fixed permission, of a
  parameter that is not a pointer (rejected), and of a local (rejected).
- `mut<name>` that names a parameter with a computed permission is
  rejected.
- A forward declaration and a definition with other parameter names
  agree; a definition that moves `mut?` to another parameter is
  rejected.
- For a function value with a remaining `mut?` parameter or receiver,
  select both versions by type. Reject `auto` and a type that fits
  neither. In [the list examples](huc1/huc1-specification.md#5136-the-name-as-a-function-value),
  accept `let f: auto = scan<>;`. Compare its key with `scan<>()`.
  Reject `scan_after<>` without context and reject a destination
  trying to supply an entry for `scan<>`.
- Deduce `Signal<u32>` in `signal(on_tick<>)`. Also check `scan<>`
  as an `auto` angle argument and through a family binder. No body
  is needed to determine the function type.
- A message about a failed call names the function without any extra
  argument.
- `mut?` on a virtual method is rejected. `export` on such a
  function is rejected.
- A `callconv(c)` function with `<>` and a `mut?` parameter is passed
  as a C callback: the expected C function type selects one version, and
  only that version is printed.
- `fn view<>(p: mut<true> i32*) -> mut<p> i32*` is accepted, and its
  result is `mut i32*`.
- `Buffer<i32>::data` with no angle list, as a value, is rejected.
- A second overload that differs only in that permission is rejected.
- `-> mut? T*` is rejected, and the message says to name an input.
- With a C `bool` named `mut`, `c::mut?1:0` is still the conditional
  `c::mut ? 1 : 0`.
- `p: mut ? T*` and `&mut ? self`, with a space, are rejected, and the
  message says to write `mut?`.
- The `SmallVector` structure of HUC1 specification section 5.13.5 with
  its two calls; an
  ordinary `data` beside `data<>` is rejected.
- `mut<>` and `mut<auto>` are rejected.
- `mut?` on an owned receiver, in a field, in a local,
  and inside another type is rejected.
- `mut<name>` with an unknown name, and outside its function, is rejected.
- `Slice<i32, true>` and `Slice<i32, false>`: the field types, and `W`
  deduced by a function that takes a `Slice<T, W>`.
- `fn f<W: bool>(p: mut<W> i32*)` called with no explicit `W` is rejected.
- `mut<...>` in a specialization pattern is rejected.
- `Wrapper<mut<self> T*>` as a request in a body is accepted.
- `mut<true> T*` and `mut T*` are the same type.
- A local of type `mut<wide> i32*`, where `wide` is a `let1` declared on
  the line above: accepted. The same local above the `let1` is rejected,
  because the name is not declared yet.

**`type_of`**

- A local, a dereference, a call, and a literal as operands.
- An operand with a call prints no call.
- `type_of(*p)` with a read-only pointer to a structure that cannot be
  copied gives the structure.
- `type_of(make<T>())` where `make<T>` is used nowhere else: no body is
  prepared and no function is printed.
- `type_of(make<@next_count()>())`, where `next_count` adds one to a
  `let1` counter: the counter rises by exactly one, the type uses the
  returned count, and `make` neither runs nor is printed.
- With a program local `x`, `@report(size_of<type_of(x)>())` passes
  a `usize` value to `report`.
- `type_of` in a parameter type, a result type, a field, or a
  specialization pattern is rejected.
- `null` and an overloaded name are rejected.
- A capture gives the type of its operand. A name or block has no such type.
- Use as an angle argument and as an array element type.

### 13.8 Fieldwise inits and copies

These cover HUC0 specification section 4.6, HUC0 specification section 6.6,
and HUC1 specification section 5.15. The tests for globals that are built
through a fieldwise init are in section 13.7.

#### The fieldwise init

**Accepted**

- `fn [fieldwise] init(&mut self, tag: i32, payload: HeapText);` and its
  long form, with one entry for each parameter and an empty body, give
  each field the same value. With the fieldwise init, the `init` of the
  argument in `Packet(7, HeapText("x"))` sees the address of the field,
  and no parameter intervenes. With the long form, the fresh argument is
  handed over to a parameter, then relocated from there into the field.
- The argument is built in its field wherever the call builds in place: a
  local, a global with a runtime initializer, a field entry, a by-value
  argument, a returned result, the right side of an assignment, the value
  of `init_at`, an array element, and a selected arm of a `?:`. The test
  uses a non-relocatable field type for any address assertion across a call;
  repeat without inlining and at every optimization level.
- Two levels: in `Envelope(Packet(7, HeapText("x")), 1)` the innermost
  `init` sees the address of the innermost field.
- Use a `copy`, a `take`, a call, and an array literal to initialize a
  field. A call or written copy method returning a relocatable type hands
  its result over. An existing Advanced local needs `mut`, is relocated
  once, and is Inactive afterward. A scalar is converted to the type of
  the parameter, and then to the type of the field.
- The order of a call: the arguments left to right, then the `init` of
  the base, then the initializers and the defaults of the other fields. A
  field with a parameter holds its value while a later argument runs.
- A parameter of a non-relocatable type: a direct result as the argument
  is built in the field, also in an assignment and in `init_at`.
- A packed structure, on a target where the field is under-aligned: the
  argument is built at an aligned address, and it is copied in.
- An argument marked `old` is built in its hidden local in every case,
  also for a new object and in an arm of a `?:`. When the call binds it,
  an Advanced value is relocated into the field, and a Basic one is copied
  or converted. With a non-relocatable type it is an error.
- `old` does not change a type: with a `u8` parameter and a `u32` field,
  `Counter(old 200)` types `200` as `u8` and stores a `u32`, and
  `Counter(old 300)` is rejected, as `Counter(300)` is.
- A structure with two declared inits builds in place, also in a field
  entry, a parameter, a result, and an array literal. A call selects by
  the number of its arguments.
- A field that is left out between two matched fields gets its declaration
  initializer. A mutable field that is declared below the init gets its
  default.
- A `[noinit]` field with a parameter is built. One without a parameter is
  left alone, with no store.
- [Check the calls](../tests/unit/CodeGen.cpp) before optimization.
  Keep every fieldwise init call in MIR. Omit the machine call when
  only a return remains. Cover a fully supplied overload and one with
  a `[noinit]` field. Keep calls for a default value, a zeroed field,
  a base part, a method table and an ordinary empty constructor.
  Verify [argument order and cleanup](../tests/execute/fieldwise-init.huc0)
  at `-O0` and `-O2`.
- A fieldwise init with the receiver alone default-initializes every
  field. In a derived structure, a fieldwise init default-initializes the
  base part.
- `fn [fieldwise, inline] init(&mut self, x: i32);`: another function
  attribute stands beside the mark.

**Rejected**

- By matching: a last parameter that matches no field; two parameters in
  the reverse order of their fields; a parameter with the name of a field
  of the base; a name that is used twice; a parameter that names a field
  declared below the init, and the long form at that place.
- By obligation: a fixed field with no initializer that gets no parameter,
  also one that is declared below the init; a base with no `init` without
  arguments.
- By its own rules: a parameter that does not convert to the type of its
  field; `mut` before a parameter, for a Basic type and for an Advanced
  one. For a parameter of a non-relocatable type: an existing value as the
  argument, and a `take`.
- By place: `[fieldwise]` on a method that is neither `init` nor `copy`,
  and on `drop`; `[fieldwise]` with an argument; a fieldwise init with
  entries, with a body, or with a definition in an `impl`.
- A structure with no `init`: a constructor call, a default
  initialization, and `take` of an Advanced one.

#### The fieldwise copy

**Accepted**

- The base part is copied first, and then the fields in order. An Advanced
  field is copied by its own `copy`, directly into the destination field.
  No `init` runs, and no declaration initializer runs again.
- A field of a `[norelocate]` type is copied in place. A `[noinit]` byte
  array that was written only in part is copied.
- Each level of a virtual hierarchy sets its table pointer, and a virtual
  call on the copy reaches the right method.
- A fieldwise copy that stands above the fields copies every one of them.
- Beside a `drop`: each of the two objects is destroyed once.
- In an explicitly `[norelocate]` structure: `let b: S = copy a;` builds
  `b` in place.
- In a structure whose fields are all Basic: an ordinary binding relocates
  the value, a use of the source after it is an error, and `copy` copies
  it.
- An abstract base that declares a fieldwise copy, and a derived structure
  that declares one too: the base part is copied in place.
- A `File` with a `drop`, and a `copy` with a body that duplicates the
  descriptor: `copy` calls that method.
- A derived structure whose base part cannot be copied, with a `copy` with
  a body that builds a new base part through `init`: it is copied by that
  method.

**Rejected**

- `copy` of an Advanced structure that declares no `copy`, also when every
  one of its fields can be copied.
- A fieldwise copy with a field of a `[nocopy]` type, with a field whose
  type has a `drop` and no `copy`, and with an abstract Advanced base that
  does not declare one. The message names the field or the base part.
- A fieldwise copy in a structure marked `[nocopy]`, and a `copy` with a
  body there.
- A fieldwise copy with a body, in the structure or in an `impl`.
- A `copy` expression on an abstract type, also when that type declares a
  fieldwise copy.

#### What HUC1 adds and prints

**Accepted**

- Printing the inits: the `Options` of HUC1 specification section 5.15.6
  prints both inits at the end of its body, after one `// generated` line,
  and both are fieldwise inits. A structure whose fields all have
  initializers prints one init. A derived structure prints only the
  default init. An abstract structure prints its inits, and they are
  usable only in a base entry.
- A Basic `[noinit]` field gets no parameter.
- A structure with a field of a non-relocatable type prints the init with
  parameters, with no `mut`. It prints the default init too when that
  field can be default-initialized. `Owner(1, SelfLinked(8))` builds the
  link in its field, and an existing value as the argument is an error at
  the call.
- A packed structure, on a target where `align_of<Inner>()` is larger
  than 1: the `Record` of HUC1 specification section 5.15.1 prints the
  init with one parameter and no default init. `Record(Inner(7))` builds
  it, and `is_default_initializable<Record>()` is `false`. The printed
  file compiles as HUC0, also when the program never builds a `Record`.
  The same structure with an array field `Inner[2]` prints no default
  init either. A packed generic structure with a mutable field of type
  `T` prints the default init for `u32`, and none for `Inner`.
- Being packed does not stop an init: the `Header` of that section,
  whose field has a structure type with an alignment of 1, prints both
  inits. `Header()` builds it, and the query is `true`. A packed
  structure whose under-aligned mutable fields are all scalars and
  pointers prints its default init too.
- The same `Record` on a target where `align_of<Inner>()` is 1, if one
  is supported: it prints both inits, and `Record()` builds it.
- Printing the copy: one test for each of the five conditions, with no
  declaration printed. A Basic structure is still copied, and a declared
  `copy` is still called.
- A structure with a `drop` and a written fieldwise copy is copied field
  by field, and `drop` runs once for each object.
- Generic structures: `Logged<i32>` of HUC1 specification section 5.15.3
  prints the declaration, and `Logged<File>` prints none. `is_copyable`
  answers `true` and `false`. A `[fieldwise]` mark that a `#` entry
  generates gives the same answers, and running the `copy` in a compiler
  call does not change them.
- An abstract base that declares the copy beside a virtual `drop`: a
  derived structure with no `drop` gets its declaration added, and its
  `copy` copies the base part in place.
- A written fieldwise copy in a structure whose fields are all Basic, and
  in an explicitly `[norelocate]` structure: it is accepted and printed as
  written, and nothing is added.
- Round trip: the printed file compiles as HUC0 and runs as the HUC1
  program does. The two added inits differ in their number of arguments,
  so each call selects by that number, in HUC1 and in the printed file.
- Selection for a literal argument: a structure with two written inits of
  one parameter each, of different types. HUC0 selects the init that HUC1
  selected, because the printer keeps the type of the argument.
- A global of a Basic structure with added inits is data in the printed
  program, with no code at startup. It is still data when the
  `// generated` comment is removed from the file.
- Specializations: the three of HUC1 specification section 5.15.6 print
  their added declarations whole in the structure, before the declaration
  that asked for them. Code there builds and copies them. No `impl` holds
  a part of an added declaration, and a written method of the same
  structure still gets its body in the `impl`.
- A written fieldwise init stops both added inits: the `Options` of
  HUC1 specification section 5.15.1 prints one init.
- A generic structure with a written fieldwise init: the parameters are
  matched, and their transfers are checked, for each specialization. The
  init prints whole in the structure, with no part in an `impl`. A global
  of a Basic specialization is data.
- The same init written in its long form stays an `init` with a body in the
  printed file, a specialization splits it, and the global has a runtime
  initializer.
- Layout: an init that fits on one line prints on one line. An init with
  seven parameters prints one parameter on each line, and it parses to the
  same declaration as the layout on one line.
- A function that calls `init_at(p, value)` and `drop_at(p)` runs in the
  evaluator and prints under the same names. The printed file compiles as
  HUC0, with the same cleanup order and the same guaranteed address relations.
- Compile-time execution: an added init and an added `copy` run in the
  evaluator like written ones.

**Rejected**

- A structure with an Advanced `[noinit]` field, and one that declares any
  `init`: no init is added, so a call of a missing one is an error.
- `Options()` for the `Options` of HUC1 specification section 5.15.1.
- For the packed `Record` of that section, on a target where
  `align_of<Inner>()` is larger than 1: `Record()`, and a local
  `let mut b: Record;`. A written `fn [fieldwise] init(&mut self);` in
  it, in HUC1 as in HUC0. A field `let mut inner: Inner = Inner(7);` in
  it: the message names the field, and not an added init.
- `copy` of a structure with a `drop` and no `copy` declaration, and of a
  structure that fails condition 3 or condition 5. The message says which
  condition failed.
- `copy` of a derived structure with its own `drop` and no `copy`
  declaration, also when its base declares a fieldwise copy.
- `Logged<File>` without the `if1`: a written fieldwise copy for a
  specialization whose field cannot be copied.
- A written fieldwise init that stands above a field that it names, in
  HUC1 as in the printed file.
- In a build with no `main`: a global that is built through the long form
  of a fieldwise init.
- An import of a module available only as `.huc0` fails with
  [err-huc0-import](huc1/diagnostics.md#err-huc0-import).

### 13.9 `[noinit]` and the active flag

These cover HUC0 specification section 4.9.8, HUC0 specification section 7.2,
and HUC0 specification section 7.7.

**Accepted**

- A `[noinit]` Advanced local that is assigned in each arm of an `if`: one
  construction, and no destruction before it. The same for a type with no
  default `init`, and for a `[norelocate]` type.
- A `[noinit]` local that only some paths build: it is cleaned up exactly
  when it was built. A `return` before the first assignment runs no cleanup
  for it.
- A `[noinit]` Basic local: no extra code, and no flag at run time.
- A local byte array that sets its flag and is filled through its address:
  no store at the declaration, and no flag at run time. A scalar local that
  is assigned later needs no flag statement.
- A fixed `[noinit]` local: assigned in each arm of an `if` and used after
  it; a `return` before the assignment, with no cleanup on that path; a
  Basic one, with no extra code; an Advanced one that only one path builds,
  which is cleaned up exactly when it was built; an assignment in a loop
  that is left right after it.
- `x.[active] = false;`: on an Advanced local, with no cleanup at the end of
  the scope; on one branch only, with the active flag kept at run time at
  the join. An ordinary Basic local stays usable. A mutable Basic
  `[noinit]` local becomes Inactive. Test owned `mut self`, a direct
  field, and the state after `drop_at(&x)` with a pointer
  saved before, which still reads the live object; followed by
  `x.[active] = true;` with no build in between, where the same object is
  cleaned up once.
- `x.[active] = true;`: before a function builds the value through `&x`,
  with one cleanup at the end of the scope; set back to false on the failing
  path, with no cleanup there; an array built element by element; a C
  structure; a local that was moved away, built again through `&x`, and
  then used by name.
- A `[noinit]` field: a scalar array and an array of Basic structures, with
  no store in the enclosing `init`; two Advanced fields built in the body of
  `init` with `init_at`, each destroyed once with the enclosing value;
  one `init` that builds the field with an initializer entry while another
  omits it; a fieldwise init with no parameter for a Basic field, which
  leaves the field alone, and one with a parameter for it, which builds
  it; a virtual Basic structure built with `init_at`; a derived
  structure with a Basic `[noinit]` field of a type that has no
  default `init`, whose fieldwise init with the receiver alone is
  still valid.
- An enclosing structure follows the ordinary rules: with
  `let link: Link = Link("pipe");` its fieldwise init with the receiver
  alone is valid.
- A partly filled container that keeps its elements, of a relocatable
  type, in an aligned `[noinit]` byte array: a relocation carries its live
  elements, and its written `copy` builds them in new storage.
- Copying the enclosing value: a structure with a partly written `u8` array
  is copied, and `init_at(&slot, copy source)` builds from a live
  source.
- A Basic virtual local that starts `[noinit]`, is assigned on one branch,
  and is assigned again after the join: a virtual call then reaches the
  right method on both paths, and no flag is kept at run time.
- A `[noinit]` global: a Basic structure whose `init` has a body, with no
  startup code, also in a build with no `main`; an Advanced global built in
  `main` with `init_at` and destroyed once, in its turn, after `main` returns;
  a later global's initializer that builds it.
- A local that is declared before another one and built after it is still
  destroyed in the turn of its declaration.
- In a checking mode, after `x.[active] = false;` on a live object, a read
  through a saved pointer is not reported. After `drop x;` or
  `drop_at(&x)`, `x.[active] = true;` does not bring the object back,
  and a read through the saved pointer is reported.
- In HUC1, `[noinit]` and both flag statements print to HUC0 unchanged, and
  the evaluator runs them with the same results.

**Compiles and is not run**

- `x.[active] = true;` for a HUC structure with no build after it, or with
  its fields only stored one by one.
- An assignment of an Advanced value while the flag is ahead of the build.
- An assignment to an Advanced `[noinit]` field or global that was not
  built.
- A virtual Basic structure whose fields were only stored.
- An earlier global's initializer that builds a later `[noinit]` global.
- A value with an array of Basic structures, of which only a part was
  built, in each whole-value operation: the ordinary copy
  `let other: Frame = frame;` of a Basic `Frame`, also as an argument and
  as a returned value; `copy frame` when the structure writes its own
  `copy`, which reads only the elements that were built; and a relocation
  of that Advanced structure.

The HUC1 evaluator reports each of these when it executes one.

**Rejected**

- A use of a `[noinit]` local on a path that did not build it, also with
  `&`.
- `[noinit]` on a fixed field or global, beside a declaration initializer,
  or on a parameter.
- A `[noinit]` global whose type needs cleanup, in a build with no `main`.
- `&` on a `[noinit]` bit-field or under-aligned field.
- A structure that declares no `init` has no init at all: a constructor
  call, a local with no initializer, and `take` are errors. In a structure
  with `let mut link: Link;`, a fieldwise init with the receiver alone is
  an error, because `Link` has no default `init`.
- In HUC1, a structure with an Advanced `[noinit]` field and no written
  `init` gets no init added, so the same three uses are errors. The same
  for a field of the nested array type `File[2][3]`. A structure with
  `let mut link: Link;` gets no default init added. A derived structure
  with an Advanced `[noinit]` field gets none either, also when its base
  and the field's type can both be default-initialized.
- For a fixed `[noinit]` local: a second assignment; an assignment that a
  loop can reach twice; an assignment or a use after a join where only one
  path built it; `drop x;`; a move out of it; and
  `init_at(&x, value)`, before the assignment and after it.
- `.[active]` on a fixed place, global, element, union member or pointee,
  reading `.[active]`, taking its address, or giving it a value that is not
  a literal; a compound operator; and `x.[other]`.
- The retired forms: `forget x;`, and `[nozero]` on any declaration.
  Also `[fieldcopy]` in any place, and the names `construct_at` and
  `destruct_at`.

### 13.10 The result local

These cover HUC0 specification sections 6.2 and 7.8 and HUC1 specification
sections 4.1 and 5.8. Run defined runtime examples without inlining, both
unoptimized and optimized. Invalid paths belong in the evaluator or an
optional checking build, not in native tests expecting a particular UB result.

**Accepted**

- For a non-relocatable result, verify the constructor address in a local,
  field, global, array element, parameter, owned receiver, return chain,
  assignment, `init_at`, and conditional temporary. Repeat for direct,
  indirect and virtual calls. For relocatable results verify the value and
  accept either placement when an address is merely compared.
- Return a marked owner and let the caller drop it. Check that exactly
  one destructor runs for that value, in the caller.
- A function that builds a `[norelocate]` local in steps and returns it.
  The pointer that its `init` stored, and a pointer that the function
  handed out, reach the caller's object after the return.
- Run a relocatable marked local in separate and shared storage; specified
  observations agree. Its handover runs no user code and cancels local cleanup.
  For a non-relocatable result, a later destructor may change its value.
  For an unmarked Basic local, a later write does not change the returned copy.
- Return an unmarked relocatable Advanced record with an integer field
  holding 1. During cleanup, store 2 through a pointer saved from that
  field. The caller receives 1.
- Compare construction in place with a factory feeding `init_at`. For the
  direct constructor the addresses compare equal; for a relocatable factory
  result accept either answer. A non-relocatable factory result compares equal.
- For `table = rebuild(old &table);` merely passing the pointer is valid.
  Access through it during the call is UB for a relocatable table. Test the
  valid alternatives: `&(old table)` and `(old rebuild(&table))`. Ordinary
  Basic assignment may read or change its live LHS while computing its RHS.
- Check target signatures for relocatable owners of 4, 8 and 16 naturally
  aligned bytes on the three modeled targets; a small non-relocatable owner
  travels by address. Test large aggregates, an AArch64 homogeneous floating
  aggregate and a C record. Never assert a portable size cutoff.
- For native indirect results, check the
  [storage guarantees](huc0/abi.md#53-storage-for-an-indirect-result)
  at definitions and direct, indirect and virtual calls. Check alignment
  for every destination. For nonempty relocatable results check size,
  validity, safe read and write-back at entry, exclusive access and
  the absence of an observable unwind path. Allow a helper to reload
  a result-derived pointer and update the object before handover.
  A separate allocation reached through a field keeps its own lifetime.
  Verify that the compiler allows independent access to a live
  non-relocatable result.
- The scope. A `return` before the declaration, and one after the block
  of the result local, return any value. A result local in each branch of
  an `if` is valid. For a result local in a loop body, a value that is
  not returned is destroyed once in each round. A result local in the
  header of a `for` loop lives across a `continue` to that loop. It
  is built once, returned in a later round and never destroyed by
  the function. An exit to an enclosing loop instead cleans up that
  header local if active.
- An early exit. The result local is assigned another value and then
  returned: the path logs one cleanup and one `init`, and the caller
  receives the second value.
- Both branches build a `[noinit, result]` local; a fixed one is initialized
  just once. A moved-out or dropped mutable local may be rebuilt and returned.
- The flag and the object. After `name.[active] = false;` on a live object
  and then `name.[active] = true;`, `return name;` is valid, and the
  caller receives the object that was there all the time.
- A non-relocatable result replaced legally by a guard in cleanup: the
  caller receives the new live object.
- An array of an Advanced element type as the result; a `for` header
  binding with the mark; and a local named `result`, with the mark and
  without it.
- The same function called directly, through a function value, and as a
  virtual method. A `callconv(c)` function keeps the C ABI
  regardless of the mark.
- A call whose result fills an under-aligned field of a packed structure.
  Such a field has a Basic type, so the value is copied in, with the mark
  and without it (HUC0 specification section 4.9.5).

**HUC0 ABI checks on x86-64 Linux.** Inspect
[definitions and calls](../tests/unit/CodeGen.cpp) for the destination
in the first argument position, before any receiver. Check the same
three-word record on both sides of the [C boundary](../tests/abi/boundary.huc0).
Keep the platform's stack copy and address return on the C call.

Run the [33 static instruction counts](../tests/abi/README.md) at `-O2`
with the recorded toolchain. Check both T6 wrappers and both versions of
each [result-placement probe](huc0/abi-comparison.md#71-x86-64-linux-compiler-results).
For T6 with `[result]`, both helpers must receive the same destination.
Count only the loop body in R3. Keep the measurements specific to their
toolchain and target.

Check the [private calls](huc0/abi-comparison.md#63-private-calls-and-inlining)
against the same source with the callee addresses exposed. Verify
[argument cleanup and aliasing](../tests/abi/arguments.huc0) and
[empty structures](../tests/execute/empty-abi.huc0) separately.
Check that the loop with a conditional field read
([A3](huc0/abi-comparison.md#64-reading-an-argument-in-a-loop))
vectorizes at `-O2` and `-O3`. Include a run where the field is
unwritten and no element takes the branch.

Independently check [the resulting values and effects](../tests/abi/results.huc0)
at `-O0` and `-O2`. Cover both cleanup orders in R2, the sequence of calls
and all three fields in R3, all 16 floating results in R4, and every
byte of the 4096-byte result in R5. A guard writing the vacated local
after return binding must leave the caller's block unchanged.

**Rejected**

- `[result]` on a field, on a global, and on a parameter; in a function
  whose result type is `void` or `never`, including an `init` and a
  `drop`; on a local whose type is not the result type; and beside
  `[align(N)]`.
- A result local in the scope of another one.
- In the scope of a result local, a `return` with another operand: a
  constructor call, another local, an inner local that hides the name,
  and `(old name)`. The message says what to write: assign the value to
  the result local, and return the local.
- Each error above for a Basic type and for an Advanced one.
- Reject `return name;` for an Advanced local after a move, `drop` or
  `name.[active] = false;`. An ordinary Basic local stays usable in
  all three cases. A `[noinit]` local of either category must be Active
  on every incoming path.

**Unchecked boundaries and diagnostics**

- For relocatable marked locals (Basic and Advanced), report a later
  destructor accessing the handed-over local. Report a return with no live
  value for every marked type. For a non-relocatable result also report
  cleanup leaving the final slot empty.
- Repeat the unmarked record test with `*slot += 1;` in the destructor.
  The evaluator must diagnose the read of the ended scalar.
- A fresh argument's constructor saves a field pointer in a caller-provided
  local slot. A later argument uses it successfully; access inside the callee
  is reported. With an intervening factory return, the later argument already
  uses a stale pointer.
- Test independent reads, writes, `drop_at` and `init_at` on a reserved
  destination, including a C union and a pointer obtained via an enclosing
  object. Test the same helpers through result-derived pointers before
  return: they are valid. A scalar result does not reserve storage.
- A register-eligible value with unwritten scalar data survives handover;
  reading its written part works. Report handing over an unbuilt HUC field,
  an extracted field not rebuilt, or an Advanced owner with a live
  non-relocatable payload in a byte array. Test arguments and marked returns,
  even when no byte would physically move. Rebuilding the field first works.
- A comparison with an outside address may skip a bad access. The evaluator
  chooses separate objects, does not report the skipped access, and reports
  its unconditional counterpart. Use local pointer slots, not runtime globals,
  in compiler-executed tests.

**Generic code, the evaluator, and the printer**

- Specialize a generic body that builds a mutable result local and returns
  it by name for a Basic, a relocatable Advanced, and a non-relocatable
  type. Each prints one function with the mark. Removing the mark makes
  the third specialization invalid.
- `let [result] mut value: auto = ...;` prints the deduced type. A deduced
  type that is not the result type is an error.
- A result local that an `if1` selects has the scope of the block around
  the `if1`. A `return` of a different value after the `if1` is an error
  for the specializations that select the local. A `for1` whose
  rounds each declare a result local: an error where two rounds put their
  locals into one runtime block, and valid where each round writes a
  block of its own around its statements.
- A generated mark: a `#` entry that gives `result`, and one that gives
  nothing, both print valid HUC0. A `let1` with an attribute list is an
  error, as before.
- No inferred mark. A later cleanup may access an unmarked Basic local
  after the return copies it. The printer must not turn that valid access
  into UB by adding a mark. An explicitly marked local stays marked.
- The evaluator uses the same separate-object choice on every host and
  target for a relocatable handover; a comparison may differ at runtime.
  For non-relocatable results it preserves one logical identity. Verify
  both paths and the diagnostics above.
- The printer writes the mark, the local, and each `return` as they
  stand, in their block. An assignment to a result local with an `old`
  operand is printed with the `old` in its place. The printed file
  compiles as HUC0, and a check that HUC1 passed does not fail there.

### 13.11 Native unions

Check [native storage](huc0/huc0-specification.md#412-native-unions)
and [staging](huc1/huc1-specification.md#584-native-unions).
Keep native misuse cases compile-only. Exercise invalid operations
in the evaluator separately with warnings disabled.

- Check matching forwards, pointer use before completion, maximum
  size rounded to alignment, layout overflow and zero offsets.
  Reject kind mismatch, recursion by value, an empty body, duplicate
  names, member initializers or attributes, and a union in a
  `callconv(c)` signature even through a typed pointer or alias.
- Reverse member order with an integer, a closed enum without zero,
  a structure and an owner first. Locals, omitted mutable fields,
  array elements and globals start empty with no member writes or
  cleanup. Repeat all four type queries. Changing a binding flag
  must leave the member selection unchanged. Reject access through
  an Inactive local and a flag assignment on a union member.
- In a packed record with a one-byte prefix, check the under-aligned
  member offset as an ordinary query and a literal bound. Permit
  scalar access by name. Reject member addresses and a packing cap
  below explicit alignment, including through arrays.
- Copy a live integer, replace the source and read the original
  integer from the copy. Repeat inside arrays, structures and
  unions. Switching members ends the whole prior lifetime.
  Distinguish a read of a member outside its lifetime from an unwritten
  element after restarting an array. Reject an executed store
  through an unbuilt structure in the evaluator.
- Return the owning `Value` and observe one destruction. Pass an
  existing `Payload` and release its text once in the caller.
  Returning a bare union with a live owner, with or without
  `[result]`, leaves the result empty. Test the leak separately
  and never read the empty result. Check a non-relocatable payload
  even when no bytes move.
- Apply [lifetime evidence](huc0/huc0-specification.md#lifetime-evidence)
  to written and inserted union operations. Check saved pointers and
  reads beyond the replacement's size. Distinguish a scalar read before
  replacement from a late read by a constructor. Unaffected siblings
  and address formation alone give no error. Point from a failed
  payload cleanup to the union copy.
- Compare argument and result classification against the equivalent
  imported unions. Include a pair of floating members and a mixed
  integer and floating union in otherwise identical wrappers.
  Size and alignment alone do not determine the register class.

## 14. Documentation work

Before a compiler feature is considered complete:

- rewrite the specification, `docs/huc0/huc0-specification.md` and
  `docs/huc1/huc1-specification.md`, to use `let`, `mut`, constructors,
  HUC0/HUC1, and the finalized numbered semantics;
- keep the grammars, `docs/huc0/huc0.ebnf` and `docs/huc1/huc1.ebnf`, with
  shared productions and separate HUC0/HUC1 start symbols;
- rewrite `docs/compiler-architecture.md` around the two public libraries and
  LLVM backend and the selected implementation route;
- update README examples;
- maintain `docs/huc1/use-cases-and-examples.md` as executable examples become
  supported;
- keep every example paired with its expected result or generated output.

Disagreements between documentation and implementation must be resolved as
compiler bugs or specification issues. The backend language must never decide
HUC behavior by accident.

## 15. Commit strategy

The design commits record:

- the current design drafts;
- this controlling plan;
- the detailed use-case guide;
- the MIT license;
- project ignore rules.

Implementation commits should be small and feature-oriented. Start with common
C++20 source, diagnostic, and frontend infrastructure, then preferably the thin
end-to-end slice from section 1.2. Staging first remains an alternative, but
ordinary-function evaluation still depends on shared semantic analysis and
HIR/MIR. Grow those layers for the chosen features alongside staging; LLVM
emission can follow later on that route. The order of these sections is not a
release schedule.

Each completed feature should update the implementation-support list with its
tests and supported targets. Do not label the whole specification implemented
because one pipeline example works.

Each commit must leave existing tests passing. Generated artifacts and IDE
state are not committed.

## Declaration and preparation implementation checklist

Implement the normative [declaration/preparation rules](huc1/declarations-and-preparation.md)
in the shared frontend, staged parser, evaluator, and HUC0 printer:

1. Declaration-before-use lookup and lexical environments for deferred bodies;
   structure/function/family forwards and completion dependencies.
2. Same-file impl registration, lifecycle declarations, sequential processing,
   explicit receivers, static calls, and block-let1 capture restrictions.
3. Single-declaration specialize, owning-file checks, pointer deduction with
   exact captured-expression matching, and no ADL.
4. Resolved-target printing, split forward/body placement, namespace sections,
   and one-line source-header comments. Reparse every positive HUC0 artifact.
5. Program-only module actions and generated HUC1, including late output.
6. A semantic depth counter: first call is 1; reject entry to 513. Count all
   HUC lifecycle calls, not intrinsic/automatic field-cleanup frames. Arguments
   precede callee entry; preparation and cleanup remain within its frame.
   Report five inner/five outer frames, skipped count, and initiating site.

### Declaration and preparation acceptance cases

These are compiler acceptance requirements, not claims of tests run by the
documentation checker. Positive smoke sources live in
[declarations-and-impl.huc1](huc1/examples/declarations-and-impl.huc1) and its
[standalone HUC0 form](huc0/examples/declarations-and-impl.huc0).

**HUC0 completion.** Exercise the shared checker and
[inline method program](../tests/execute/inline-methods.huc0).

- Accept self pointers, aliases, mutual pointer references and an opaque
  record used through a pointer. Accept a by-value signature before
  completion. Reject a by-value field (including `[noinit]`), array,
  union member, variable, call or function body before completion.
  Check `*p`, `p->x`, `p[i]`, pointer arithmetic, copy, relocation,
  assignment, construction, `init_at`, `drop_at` and all three layout
  queries. Expect [err-incomplete-type](huc0/diagnostics.md#err-incomplete-type)
  even if a definition follows. Keep the recursive layout diagnostic
  for fields of the enclosing type and arrays.
- Accept `fn(A) -> void` before and after an abstract `A`. Reject a call
  through it and a definition taking `A` by value. Allow a fieldwise copy
  declaration for the abstract base.
- Check `Box(1).shifted(3).bits == 8` with a global `k`. Cover a constructor,
  copy, drop and virtual method using later members. Reject a later field
  as an initializer target in the structure or fieldwise parameter, including
  after staging. Allow an early forward with its body in `impl`.
- Write each expression as a field default and as an entry, and expect the
  same result. Cover the size of the enclosing type, a later member, a
  field of the base part, `&self`, a virtual call, a conversion to a base
  pointer, and a name declared below the structure.
- In a fieldwise init, let a default read a field with a parameter that is
  declared below it. Run the defaults of an `init` with a body, in the
  structure and in an `impl`, in field order with its entries.
- Take three levels of structures. Test each pair of pointer parameters of
  an init, with and without `mut`, alone and beside an `i32` or `i64`
  parameter. Strict C++ gives the expected results. A bare `null` is
  ambiguous between pointer types, and a typed null is not.
- Give one field an unknown type, `void`, its own structure, an unfinished
  or abstract type, an invalid bit-field width or an oversized array. Give
  a structure a missing or invalid base. Expect the error at that place,
  and no layout for the structure. An enum with an invalid value gets no
  layout either. An error in a field default or a method body leaves the
  layout available.
- Reject `struct A : A::Missing {}` at `Missing`, also through an alias.
- In each standalone [test program](../tests/support/Programs.cpp),
  misspell every name use, built-in type, attribute and calling convention
  one at a time. Expect a single error at the edit.
- Put several mistakes in one program. Expect only the first error and no
  generated code. The test runner checks each marked line of a negative
  program without the others.
- Check `Parity` with one and two `impl` blocks. Reject second forwards
  across any combination of type and blocks, a missing definition, and
  mismatched receiver, parameters or result. Check editor lookup and
  navigation between the use, forward and definition.

**HUC1 selection and completion.**

- For each import form, try no provider, HUC0 alone, HUC1 alone, both
  versions together, HUC1 in a later root and two distinct HUC1 providers.
  Check both paths for the HUC0-only error.
- Test `Node`, `Window`, two structures holding vectors of each other
  and `union U { let mut children: Vector<U>; }`. Check `[nocopy]` and
  `[norelocate]` on repeated forwards, in either order. Reject adding or
  dropping either attribute even without a query. Omit both from printed
  forwards. A queried type must complete. An early-answer error must not
  suggest `[nocopy]` on an abstract base with a fieldwise copy.
- Copy `Json` and call its `first_key`. With a noncopyable field
  expect `Entry.value → Json.file → File`. Test the repair with `[nocopy]`
  and the independent case `Vector<Entry<File, Json>>` without it.
- In [`Tree<T>`](huc1/declarations-and-preparation.md#53-requests-during-preparation)
  store `value: T` and `children: Vector<Tree<T>>`. Accept `i32` in both
  request orders. For `File` accept both with generated `[nocopy]`.
  Without it, reject tree-first preparation with
  [err-early-answer](huc1/diagnostics.md#err-early-answer).
  Vector-first preparation accepts both as noncopyable.
- Give `Link<N>` a `Ptr<Link<N + 1>>` holding only a pointer. Use
  `Link<0>` by value. Print only a forward for `Link<1>`. A later
  `size_of<Link<1>>()` needs that definition but only a forward for
  `Link<2>`. Without the query, a late full specialization for `Link<1>`
  must still fail because the type argument selected the primary.
- In the [`Arena` example](huc1/declarations-and-preparation.md#42-generic-structures),
  accept a pointer and its size before the `impl`. Check that `count`
  finds `size`. Repeat with an explicitly declared `drop`. Measuring the
  arena itself or asking its copyability there makes the `impl` late.
  Point to the query. Reject an `impl` generated during preparation or
  registered after a local `Arena<i32>` from the same primary. Allow one
  for a partial specialization whose preparation has not started.

**Field defaults in HUC1.** Try each of these in both request orders and
also under `@`. Expect
[err-incomplete-type](huc0/diagnostics.md#err-incomplete-type) with a
note for each step. The same expression is valid as an `init` entry.

- `Window<T>::read` as the default of `handler` in `Binding<T>`, where
  `Window<T>` holds the binding by value.
- The size of a structure that holds this one or derives from it, and two
  structures whose defaults need each other's size.
- The address of a generic global of this type.

In `Button`, reject a default that runs `@Button(1)`. Reject a default that
names a `let1` of its structure.

**HUC1 program bodies.**

- Request `bytes<Item>()` above `Item`'s definition, also with a full
  specialization. Reject `@bytes<Item>()` at that point. Test a field
  default using the queued helper. Reject a compile-time item executing
  a method defined in its own structure. Check mutually recursive functions
  and a shared specialization requested from two files.
- Select a specialization without emitting it through `type_of(f<1>())`,
  `@f<2>()` or a function value kept in the compiler. Test a compiler-only
  generic structure and an unused `push` for a noncopyable node. In
  `Arena<Node>` with `drop`, ask copyability in a `let1` after the `impl`
  and before `count`. Expect false, one type preparation, no queued body
  until the program needs it, then one `drop` and one `size` body.
- Call `self.children.push(Node(1, Vector<Node>()))` in a method defined in the
  structure. Check that `reserve` sees `is_basic<Node>()` as false. Put a
  `make<>` defined in the structure at file end. Use `meta::module_before` to
  place a `Pair` holding two nodes between `Node` and its `impl`.
- Use a builder for `noinline`. Request the same generic twice above its
  definition through a forward and once below. The builder runs once
  with the body. With all requests below, it runs at the first request.
- Change a `let1 mut` below a request from the program. The body sees the last
  source value. Two queued bodies incrementing a counter from zero get
  1 and 2 locally or 1 each for late requests from another file.
  Define two virtual methods in reverse order and check `@next_id()`
  follows declaration order. A later `let1` runs before a queued body.
- Keep `Opaque` undefined. A `Handle<Opaque>` drop may pass its pointer to
  a release function. With `size_of<T>()` in the drop accept a pointer
  alone and name the first use in the program needing the definition on failure.
  For an error in `grow` reached through `add` show the calls from the
  inside out. Adding a direct request for `grow` below `add` in the
  caller queues it first. Check the second of two `@` invocations can
  fail with its own evaluation trace. Bound `f<N>` requesting `f<N + 1>`
  by the specialization chain.

**Placement of generic globals.**

- A global calls a function that reads `scale<10>` and the next one names
  it directly. Print the variable before both. Place `seed` between
  `pick<T>` and a full specialization `pick<i32>` reading it. Reach the
  latter only through a queued body used by `pick<i64>`. Print `seed`,
  `pick<i32>`, `pick<i64>` in order, also from an importing file.
- With families `c`, `a`, `b` and a later full specialization `c<i32>`
  named by `a<i32>`, print `b<i32>`, `c<i32>`, `a<i32>`. Check a variable
  needing a type declared further down. For independent `tick<2>` then
  `tick<1>` from one declaration expect 21, then 12 with requests reversed.
- Reverse independent imports and check depth-first initialization order.
  If `a` imports `b` and its variable reaches one of `b`'s variables
  through a queued body, print the latter first. A `value<2>` reaching
  `value<1>` of the same primary only through `make<2>` keeps request
  order and gives [warn-global-order](huc0/diagnostics.md#warn-global-order).
- Accept a self-link. Reject two specializations naming each other's
  addresses with [err-variable-cycle](huc1/diagnostics.md#err-variable-cycle)
  and the chain `ring<0> → ring<1> → ring<0>`.

**Lookup, generation and calls.**

- declaration order:
  - a call to a later function, rejected and then fixed by a forward
    declaration;
  - mutual recursion through a forward declaration;
  - an overload declared after a call, ignored by both HUC1 and printed
    HUC0;
  - a method defined in the structure reading a later field and the
    [offset query](#bit-reinterpretation-and-field-offsets)
    at the same position, both accepted.
  - a generic body calling a function declared below it but above its request
    site, rejected, with a note on the later declaration;
  - a better overload declared below a generic, ignored, also when
    `#meta::local` inserts the call;
  - a local inserted by `#meta::local` in a generic body, used later in
    that body;
  - a method of a type argument and a specialization, each declared below a
    generic but above its request site, found;
  - a local generic variable naming a local declared after its family,
    rejected, and one reading an earlier `let1 mut` at its request site;
  - a compile-time call to a forward-declared function before its
    definition;
- Accept repeated matching module-level function forwards. Repeat
  `callconv` and, for eligible functions, `export`. Reject
  mismatched signatures, disallowed attributes, missing definitions
  and direct calls to a `gpu_kernel`.
- Accept forward declarations of generic functions and structures,
  including a primary with a specialization between its forward and
  definition. Accept runtime calls there and reject compiler execution.
  Reject mismatched headers, missing definitions, binder defaults after
  the first declaration and `export` on a generic family.
- Publish from `#meta::module` and `#meta::module_before` at their
  insertion sites. Check `meta::for_program()` there and in the builder.
  Guard program-only work in a function used for compiler calls too.
  Reject publication in a compiler body. Constructing or rendering a
  fragment containing an action must publish nothing.
- module code from the compile-time items of a generic structure and of its
  generic `impl`, first needed inside a function. Expect `module_before`
  output above the printed structure and `module` output below it, both above
  that function, and once for two requests. Repeat with a compiler query as
  the first request;
- Process generated families, `if1`, `let1` and nested module actions
  when published. Check local compile-time control flow and nested `#`. Open a
  generated family body only on request. Stop a fragment that generates
  itself repeatedly at the resource limit.
- `meta::module_before`: a helper placed above a function and called
  by it, also from a generic body; a forward declaration placed above with
  its definition after; a structure definition with methods placed above;
  an `impl` placing a module-level `let1` that its deferred method names;
  a helper whose body reads a field of the current structure; code in the
  item above the generating code, which cannot name what it placed; and,
  rejected, placed code that generates module code during its processing.
  Accept a call that queues a body generating module code at file end.
  Reject an imported generic `impl` that places a
  `let1` in a late private view, then a deferred method that names it;
- generated module code: a call above its insertion point, rejected; the
  same call below it, accepted; a forward declaration that a generated
  definition fulfills; late module output containing a specialization and
  an `impl`, which only code after its insertion point sees; and a late
  specialization that would change an earlier request, rejected;
- accepted pointer-only `Links<Node>` and recursive `Vector<Node>`;
- method declarations:
  - lifecycle declarations with `impl` bodies;
  - mutually recursive ordinary and generic methods, through a declaration
    in the structure;
  - a call from code between a structure and its `impl`;
  - missing, duplicate, and mismatched definitions, rejected;
  - an `impl` defining an undeclared lifecycle member, rejected;
  - a body-less declaration inside a type-level `if1`, defined inside an
    `if1` in the `impl`, and one that the `impl`'s branch leaves undefined,
    rejected;
  - attributes on a forward other than the required signature attributes, rejected;
- `impl` order: a method calling one defined below it in its block,
  rejected and then fixed by a forward in the structure or block; a later
  block's method unavailable to an earlier block; an ordinary method's
  attributes evaluated once, at its header; a deferred method's attributes
  that use its own binder, evaluated per specialization; a compiler call to
  an `impl` method evaluating its attributes again; and a compile-time call
  in the block to a method defined above it;
- compile-time items in an `impl`: `if1`, `for1`, `let1`, a compiler
  assignment, a standalone `@` item, and `#`, for a non-generic and a
  generic target; methods they select or insert, called by later methods;
  module code generated in the block, published after it, or before it
  with `meta::module_before`; and, rejected,
  selected or inserted code that adds a field, a type attribute,
  a second forward or an undeclared lifecycle member;
- `let1` lifetime: in an `impl` and in a structure body, a `let1` used by
  the block's `if1` and `#`, accepted; a deferred and an ordinary method
  naming it, rejected; an Advanced value destroyed at the closing brace; a
  pointer to it, saved in a module-level `let1` and used after the brace,
  rejected; and a deferred function in a module-scope `for1` that names
  the loop's header `let1`, rejected;
- borrowed receivers: methods with `&self` and `&mut self`, in the structure
  and in an `impl`, including `init`, `copy`, and `drop`; `self.x`, `self.f()`,
  `&self`, and `copy self`; a write through `&mut self`, accepted, and through
  `&self`, rejected; `*self.target = 5` through a `mut i32*` field in an
  `&self` method, accepted; a field moved out of `&mut self` and refilled; a
  bare name that matches both a field and a module-level name, finding the
  module-level one; and, rejected, `this`, a trailing `mut`, `drop self;` and
  `self.[active] = false;`, a bare name that matches only a field, and a method
  call on a capture inside a builder;
- owned receivers: `self` and `mut self` methods called on a `mut` local
  of an Advanced type, which the caller cannot use afterwards, and on a
  Basic object, which is copied; `drop self;` and `self.[active] = false;`
  only with `mut self`; both
  `p->finish()` and `(*p).finish()` as unchecked extraction from writable
  Advanced storage; rejected fixed Advanced roots, read-only Advanced pointees,
  and owned lifecycle receivers. Check `&self` mutability in all four forms,
  onward transfer from fixed versus mutable owned self, receiver binding before
  arguments (`x.consume(x.field)`), `x = (old x).transform()` skipping
  destruction after an owned transfer, `x = x.transform()` as an error, and
  fresh receivers handed over at entry, with a stable address across the
  call for a non-relocatable receiver;
- static functions: calls such as `Counter::make(10)`,
  `geo::Point::origin()`, `Box<i32>::make()`, and `T::make()` in a generic
  body; a deferred static function declared only in an `impl`, printed
  like a deferred method; static functions selected by `if1` and inserted
  by `#` in an `impl`; and, rejected, `self` in a static function, a
  static function called through an object, a method called through its
  type, a static `init`, `copy`, or `drop`, and a name used for both a
  method and a static function in one structure;
- deduction and `mut`: a `mut Robot*` argument for a `T*` parameter,
  deducing `T = Robot` with a read-only parameter; one specialization
  shared with a caller that passes a `Robot*`; a read-only pointer for a
  `mut T*` parameter, rejected; `P` bound to a whole pointer type, keeping
  `mut`; and, rejected, a captured expression of type `mut Robot*` for a
  `T*` builder parameter;
- selected and generated `impl` blocks: one selected by a module-scope
  `if1`, and one generated by a module-scope `#` item, whose methods code
  below its insertion point can call; and, rejected, a generated `impl`
  whose generation site is in another file or namespace than its target,
  and a generated generic `impl` published after preparation begins;
- generic `impl` blocks for a primary and a partial specialization.
  Reject a header that matches no declaration. Test a name-only use
  before each block and a definition-requiring use after it;
- a query in an `impl` body after completion, the same query in a method
  defined in the structure, a method calling a helper that makes the query, and
  a method passing `&self` to a helper that names members declared above;
- compile-time calls, including implicit `drop` and `copy`, before a
  definition is available, and a deferred `impl` method prepared by its
  first compile-time call;
- recursive `Vector<Node>` copying and cleanup;
- printed HUC0 compiling on its own under declaration order and meaning
  what HUC1 resolved:
  - renamed overloads, including a call in a method body to a later member and
    an `impl` block that adds an overload after the calling method;
  - unchanged constructions with overloaded inits;
  - the declarations that HUC1 added, at the end of the structure body
    after one `// generated` line, and whole in a structure specialization;
  - comments with the specialized source header before each specialization
    and renamed overload, including generated ones;
  - no method bodies in printed structures, even for a one-line method,
    constructor or static function. Keep fieldwise and abstract methods
    complete in the structure. Print constructor entries in the `impl`;
  - concrete function declarations before first printed use. Emit queued
    bodies in order at file end. Put non-generic bodies written in the
    structure after the structure and their dependencies;
  - `Mapper::id<Color>` with `Color` declared later. Print a forward in
    an `impl` after the enum and a single definition at file end;
  - placed code on each side of the function or `impl`, the added forward
    for `Links<Node>` and local variables at their family position;
- HUC0 without overloading: two functions or two methods sharing a name in
  handwritten HUC0, rejected; and a HUC0 construction that chooses between
  a structure's two fieldwise inits, as HUC1 adds them;
- `specialize`:
  - full and partial function specializations, a structure specialization
    with its `impl`, and a variable specialization, each written in a
    type's file;
  - names inside resolving in the family's namespace, with the file's own
    type and a private helper named by qualified names;
  - printed HUC0 placing such a specialization in a section of its family's
    namespace;
  - a function specialization, and a structure specialization with its
    `impl`, generated in the type's file;
  - rejected: an ordinary declaration after `specialize`, an import alias
    as the module name, the file's own module, a module that is not
    visible, a family that is not `pub`, a file that owns neither the
    family nor a type in the pattern, whether it writes or generates the
    specialization, module code generated inside such a specialization,
    and a `module` line that names another module;
- depth 512 accepted and 513 rejected through recursion, mutual recursion,
  preparation, cleanup, and lifecycle calls, with the skipped-frame line in
  the error.

- receiver-only overloads rejected for every pair of receiver forms; distinct
  ordinary-parameter overloads use no ownership-based ranking or fallback.
