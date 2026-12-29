# HUC1 Language Specification

Status: design draft; independent of implementation release 0.1.

HUC1 adds generics, compile-time execution, and code generation to the runtime
semantics of [HUC0](../huc0/README.md). HUC0 is independently specified; it does
not depend on this document. HUC1 emits ordinary HUC0.

The [grammar](huc1.ebnf), [declaration rules](declarations-and-preparation.md),
and [C staging rules](c-integration-staging.md) are normative companions.
The [compilation model](compilation-model.md) explains identities and compiler
state. Section 5 collects the HUC1-only additions to runtime syntax and checking.

## 1. Numbered phase semantics

### 1.1 Source levels and phase classes

Numbered keywords describe availability, not a request to run an arbitrary
number of compiler passes. HUC has two independently usable source levels:

```text
HUC1 source
    |
    | prepare code and evaluate compiler expressions
    v
printable flattened HUC0 source
    |
    | HUC0 compilation
    v
LLVM IR -> object files -> executable
```

The first translator must finish all staging work and write ordinary HUC0.
The second translator consumes that text through the same public HUC0 parser
used for handwritten HUC0. There is no private staged object format between the
two translators.

| Class | Representative spellings | Meaning |
|---|---|---|
| Runtime | `fn`, `struct`, `let`, `if` | Concrete code or storage that survives in HUC0 |
| Generic families | `fn f<T: auto>`, `struct S<T: auto>`, `let v<T: auto>` | Selection fixes the declaration. Preparation follows section 1.5 |
| Compiler storage and imports | `let1`, `import1` | Compiler bindings and dependencies, erased from HUC0 |
| Compiler interface | `meta::Text`, `meta::error` | Built into every HUC1 file, with no import (section 2.1) |
| Compiler-stage control | `if1`, `for1`, `while1` | Select or repeat code during preparation |

Genericity and compiler-only availability are separate. Angle headers defer
definitions; they do not make every instance compiler-only. Runtime demand
produces a concrete declaration. `@` evaluates an expression in the compiler
and uses its value; `#` inserts a generated `meta::Code` value where the
`#` appears (section 3). A compiler call never inserts code into its caller.
Compiler-only types and operations cannot leak into runtime code. Code
preparation has two generation modes:
**program mode** prepares code for HUC0, and **evaluation mode** prepares a
private body for the compiler to execute. Both modes run during compilation;
section 3 defines their insertion and emission rules.

Every successfully prepared translation unit must be independently readable HUC0.
It contains no numbered declaration or control-flow keyword, `import1`, `@`,
`#`, unresolved family binder, specialization request, compiler-only value, or
compiler metadata handle. Both import forms are resolved away. The HUC1
translator writes one flattened file with namespace sections before the
HUC0-to-LLVM translator begins. HUC0 is the public input to the
runtime compiler. The HUC1 translator is planned.

Built-in casts such as `as<T>` and `ptr_as<Target>`, and the layout/category
queries, use type operands without being phase-family requests.
No nominal type or ordinary function application with phase arguments survives
into HUC0.

### 1.2 Uniform generic families

Generic `struct`, `fn`, and `let` declarations use one primary/partial/full
specialization model. The primary's angle-bracket binder list follows the
family name. A generic `fn` then has a separate parenthesized ordinary-parameter
list; write `()` when it is empty. Those parameters are runtime inputs for a
runtime call. A compiler call binds each argument as a compiler value or an
unevaluated expression under section 1.7.1. Bodies remain
deferred until requested, including zero-binder declarations such as `fn answer<>()`.

Primary families have binders and no angle pattern:

```huc
struct Cell<T: auto> {
    let mut element: T;
}

fn convert<T: auto>(mut value: T) -> T {
    return value;
}

let value<T: auto> {
    let value: T = T();
}
```

Partial specializations add an angle pattern:

```huc
struct Cell<T: auto><T*> {
    let mut element: T*;
}

fn convert<T: auto><T*>(value: T*) -> T* {
    return value;
}

let value<T: auto><T*> {
    let value: T* = null;
}
```

Declaration headers have no `if1` condition. Use `if1` inside the selected body
to choose code, members, or a resulting variable declaration. A body-level
condition does not participate in specialization selection.

Full specializations have an empty first list and a concrete second list:

```huc
struct Cell<><i32> {
    let mut element: i32;
}

fn convert<><i32>(value: i32) -> i32 {
    return value;
}

let value<><i32> {
    let value: i32 = 0;
}
```

A phase binder is `Name: auto` or `Name: Type`, with an optional default where
permitted. Phase binders are not writable slots and do not take binding `mut`.
`T: auto` binds a compiler entity whose kind is inferred from its uses; a binder
used in a type position must hold a type. A typed binder such as `Count: usize`
binds a compiler value of that type. That type may be a function type, as in
`Less: fn(T*, T*) -> bool`; the binder then holds a named function, a
virtual slot, or null (section 5.12.3). Primary declarations may give trailing
defaults. Partial and full specializations must not introduce defaults.
Open-ended phase packs are reserved for a later revision.

After a declaration name, `<` starts a deferred header; `(` starts an ordinary
function's parameters. The first list always declares binders as `Name: Type`.
The optional second list always supplies the specialization pattern. Nonempty
binders with a pattern declare a partial specialization; empty binders with a
pattern declare a full specialization. An empty `<>` without a pattern declares
a zero-binder primary. A declaration such as `fn first<T>(...)` is invalid;
diagnose it with a hint for `<T: auto>` (binder) or `<><T>` (full specialization).
These choices require no type lookup. Parenthesize `<` and `>` comparisons in
angle-list value expressions and defaults, for example
`fn choose<Big: bool = (8 > 4)>() -> bool { ... }`.
Nested generic type arguments still use ordinary angle brackets.

Requests use angle brackets uniformly:

```huc
let cell: Cell<u64> = Cell<u64>();
let result: u64 = convert<u64>(input);
inspect(value<u64>);
```

Angle tokens are lexed separately. Where `<` could instead begin a comparison,
the parser preserves an ambiguous angle postfix until name resolution
determines whether the left name denotes a generic family. Square brackets do
not request a compile-time specialization.

A function call, with or without `@`, may omit the entire angle list when all
binders are deduced or defaulted. Deduction unifies ordinary parameter types
with argument types. Value arguments permit the ordinary permission-dropping
pointer conversion: `mut Robot*` to a `T*` parameter deduces `T = Robot`.
Deduction never adds permission. Binding the whole pointer as `P` preserves
its permission. A parameter written `mut? T*` takes its permission from the
argument and still names the pointee (section 5.13).
Captured expression arguments still require exact types
(section 1.7.1); no conversion wraps the captured expression. Explicit arguments
and defaults supply the remaining binders; a binder that cannot be determined
is a diagnostic. `answer()` and `answer<>()` select the same zero-binder primary.
Calls never have two angle
lists: `convert<i32>(x)` requests the family, and selection finds its definition.

Zero-binder `struct S<>` and `let v<> { ... }` are also allowed. Type and variable
requests retain their angle list: `S<>`, construction `S<>()`, and `v<>`.
A generic structure or variable request supplies every non-defaulted binder.
Unlike an ordinary `fn` or `struct`, an unrequested zero-binder definition stays
opaque. `<>` is therefore useful even when there is no parameter to deduce.

#### Specialization patterns

A pattern has one entry for each primary binder. Each entry is a concrete type
or value, a binder, or a type built from them. Selection compares only this
structure (section 1.3). HUC supports C++'s structural specialization forms;
constraint-based and substitution-failure forms have no equivalent.

| Form | Example | Matches |
|---|---|---|
| Concrete type or value | `<><i32>`, `<T: auto><T*, 4>` | Exactly that type or value |
| Binder | `<T: auto, N: usize><T*, N>` | Any type or value, which the binder receives |
| Pointer | `<T: auto><mut T*>` | A pointer with the same `mut`, binding its pointee |
| Family application | `<T: auto><Vector<T>>` | Any specialization of that family |
| Array type | `<T: auto, N: usize><T[N]>` | Matching an array, binding its element type and count |
| Repeated binder | `<T: auto><T, T>` | Only identical arguments in those positions |
| Family binder | `<C: auto, T: auto><C<T>>` | Any one-argument family specialization; `C` receives the family |

The forms combine, as in `<K: auto, V: auto><Map<K, V>*>`. `mut` must agree:
`T*` matches only read-only pointers and `mut T*` only writable ones. `T*` also
matches pointer chains, because `T` may itself be a pointer type. A binder used
in family position receives a family, which must take the same number of
arguments as the pattern supplies.

Library traits therefore need no compiler support:

```huc
fn is_same<A: auto, B: auto>() -> bool {
    return false;
}

fn is_same<T: auto><T, T>() -> bool {
    return true;
}

fn is_pointer<T: auto>() -> bool {
    return false;
}

fn is_pointer<T: auto><T*>() -> bool {
    return true;
}

fn is_pointer<T: auto><mut T*>() -> bool {
    return true;
}
```

A body can then check `if1 (is_same<T, u8>())` without a compiler query.
A pattern can match a function type, as in `fn(A) -> R`
(section 5.12.1). Pattern forms for pack types will follow those types.

### 1.3 Selection and residual declarations

Each generic structure, variable, or function name has one primary family in
a scope; ordinary runtime `fn`
overloading remains a separate facility. In one scope, a function name is
either a non-generic overload set or one generic family, never both. Use a full
specialization such as `fn convert<><i32>(value: i32) -> i32 { ... }` for a
family's concrete case, not a competing `fn convert(value: i32)` overload.
The primary must precede its specializations, and a specialization must be
declared in the primary's namespace. It need not be in the same file, but it
must be in an **owning file**:

- the file that declares the family; or
- a file that declares a type in the pattern, if no binder comes before that
  type when the pattern is read from left to right.

The left-to-right reading includes the arguments of nested types, so the
file that declares `Point` may write `hash<Pair<Point, T>>` but not
`hash<Pair<T, Point>>`. A binder is any placeholder in the pattern: a type,
value, or family binder. Built-in types belong to no file, and a type alias
gives no ownership because it names the same type (HUC0 specification section 4.8). Another
file specializes a family with `specialize canonical.module` before the
declaration; the family must be `pub` and its module visible. Any other placement
is a diagnostic at the specialization.

When a file finishes, check each specialization it declared against the
other specializations of the same family in the files it imports, directly
or indirectly. If both can match one request and neither is more specific,
that is a diagnostic in this file, unless a specialization for exactly their
overlap also exists. The left-to-right condition guarantees that two
specializations from different files that can match one request are always
checked together in this way. The
[compilation model](compilation-model.md), section 9.5, explains why.

A specialization must also precede every request whose result it
would change. Declaring it afterwards is an error if, for an earlier request,
it would have been selected instead of the chosen candidate or would have made
the choice ambiguous. A later specialization that would still lose to the
earlier choice is accepted. C++ has the same rule for specializations that
would be used, but does not require a diagnostic.

Generic `struct` families are module-scope declarations; generic `fn` families may
be declared at module scope or as type members; and generic `let` families may be
declared at module, function, or nested-block scope but never as fields. Local
generic `fn` or generic `struct` declarations and nested type families are deferred.

For a concrete request, selection proceeds as follows:

1. match phase argument count and the structural angle pattern;
2. bind pattern variables;
3. choose the unique structurally most-specific matching candidate.

An exact full pattern outranks a partial pattern. A partial pattern that accepts
a strict subset of another candidate's structural matches outranks that
candidate. The primary is the fallback. Declaration order never resolves a tie.
Equally specific or incomparable matching candidates are an ambiguity
diagnostic. Candidate filtering and ordering use no user-written conditions
and do not inspect candidate bodies.

An `if1` inside the chosen body can select an implementation or report an
invalid request with `meta::error` (section 3.6). A false condition or an
error in that body never causes selection to retry another candidate. Shared
helpers can provide a general implementation where a selected specialization
needs its own fallback.

Selection fixes which declaration supplies a specialization. It does
not require its body. Record the selection even for a name used only
behind a pointer or as a type argument. A later specialization cannot
change that decision (see [err-late-specialization](diagnostics.md#err-late-specialization)).

- **Generic structures.** A pointer, alias, function type, function
  declaration or type argument can use a selected name. Any use needing
  the definition, including member lookup through `::` or a property
  query, starts preparation of fields, compile-time items and method
  headers. Register all matching `impl` blocks after the selected
  definition and before any type selected from it starts preparation.
  A block registered later gives [err-late-impl](diagnostics.md#err-late-impl).
  The structure completes after its closing brace when every type held by
  value is complete. See [recursive containers](declarations-and-preparation.md#5-recursive-containers).
- **Generic functions.** A runtime call or retained function value
  needs the signature immediately and requests one program body
  (section 1.5). A compiler call prepares a private body immediately.
- **Generic variables.** A request selects one concrete `let` and checks
  its initializer (section 1.4).

The family's namespace supplies the canonical name. Resolve outside names,
imports, aliases, private declarations and free-function candidates where
the selected definition was written, including in another owning file.
Argument-dependent operations use the HUC facts available at preparation.
Retain each request's
[completeness context](declarations-and-preparation.md#definition-and-completeness-contexts)
for C types. Check C requirements on reuse too. A `#` belongs to the
definition's file (section 3.2).

**Printing.** Declare a concrete function before its first printed use.
If runtime code needs only the name of a structure specialization,
print just its forward. If it needs the definition, print it once,
after its by-value dependencies and before the first use requiring it.
Forward-declare it for earlier uses of its name. A printed structure
contains fields and method declarations.
Print all method bodies, including static functions, in `impl` blocks.
Put ordinary inline bodies immediately after the structure and anything
they require. Print queued bodies at the end of the requesting file's
output, in queue order, in the namespace of the function or type.
Concrete names and namespace sections preserve resolved targets. See
[Declarations and Preparation section 3.5](declarations-and-preparation.md#35-point-of-call-and-point-of-instantiation)
for late signature types, generated output and source-header comments.

Only specializations needed by retained runtime code are printed.
Evaluation alone never requests a runtime definition. Ordinary
non-generic functions remain runtime definitions (section 1.7).

A generic family may be requested through an ordinary import. The
concrete name is deterministic and includes the family's namespace.
The spelling of the generated identifier is an implementation detail.

This uniform model deliberately permits function-family partial
specialization. It does not use C++ substitution failure, and a failure while
parsing or checking the selected body is an ordinary diagnostic rather than a
reason to try a less-specific candidate.

### 1.4 Generic variable families

A local family sees only names visible at its declaration, its binders, and
its own locals. Preparation at a later request reads the then-current compiler
state, but does not gain locals declared after the family.

A non-generic `let` declares runtime storage. `let1` declares compiler-only
storage. A `let name<...>` family declares neither directly: its selected body
must produce one runtime variable.

Every generic variable uses a braced selection body. This includes a primary
with empty `<>`, a primary with parameters, and partial or full specializations
with two angle lists. The outer header contains only `let`, the family name,
the binder list, and an optional specialization pattern. It cannot carry
attributes, binding `mut`, a type, or an initializer. A module-scope primary
may still be marked `pub` under section 5.1.

Outer attributes and binding `mut` are rejected when the header is parsed,
even if the family is never requested. Their attribute expressions are not
evaluated. This does not change the rule that an unselected enclosing body
is skipped (section 1.5).

The selected inner declaration has the same name and supplies all the
variable's properties:

```huc
let counter<Writable: bool> {
    if1 (Writable) {
        let mut counter: i32 = 0;
    } else {
        let counter: i32 = 0;
    }
}
```

Every selected path must leave:

1. exactly one ordinary, unnumbered `let`;
2. whose source-level identifier is the generic `let` family identifier;
3. and no other residual runtime declaration or statement.

There is no direct-declaration or implicit-name shorthand. For example, these
forms are rejected:

```huc
let mut counter<> { let mut counter: u64 = 0; } // mut belongs inside
let [align(64)] counter<> { let counter: u64 = 0; } // attributes belong inside
let counter<>: u64 = 0;                       // the block is required
let counter<> { let mut: u64 = 0; }           // the inner name is required
let counter { let counter: u64 = 0; }         // the generic header is required
```

Compiler-only setup, `let1`, and phase control are permitted in the selection
body because they disappear. A `#` insertion remains prohibited within a
generic `let` selection body. Parsing generated text does not relax this
separate restriction on variable families.

Different specializations of one family may choose different value types,
initializers, inline values versus raw-pointer forms, pointee permissions,
and slot mutability. The family name is not itself a runtime variable; only a concrete
request such as `counter<true>` denotes one.

A [self-link](#585-constant-initializers) in the selected inner
global names the storage of that concrete declaration. Once its
type is known, forming its address requests no new specialization.
The exception applies only to module-level runtime storage.

**Attributes.** Only the inner ordinary `let` carries attributes:

```huc
let counter<Alignment: usize> {
    let [align(Alignment)] mut counter: u64 = 0;
}
```

Preparing `counter<64>` puts `[align(64)]` on the emitted runtime declaration.
Evaluate and check the list when the inner declaration is reached. Its
arguments may use the selected family's binders and compiler locals already
available there. The usual duplicate-attribute rule applies within that list;
there is no outer list to merge or override. No attributes from an unselected
declaration or branch contribute to the result. The existing restriction on
`#` inside a generic `let` selection body also applies to its attribute lists.

Generic `let` is permitted at module scope and in functions and nested
blocks. It cannot be an instance field. A local specialization stays at
the family's declaration and initializes on every execution reaching it.

For a module-scope specialization, start at its selected declaration
(primary, partial or full). If imported, start after the imports of
the first requesting file. Print it once, as soon as HUC0 can check
its type and initializer. At a shared position print only variables
whose other named globals have been printed. Pick the earliest selected
declaration in depth-first import and source order, breaking ties by
first runtime request. Ignore the variable's own address in a valid
self-link. Report a direct cycle with
[err-variable-cycle](diagnostics.md#err-variable-cycle) and its chain.
Placement does not follow calls. The ordinary
[global order warning](../huc0/huc0-specification.md#222-globals)
applies to early reads through statically resolved calls.

### 1.5 Deferred bodies

Family bodies and phase-control bodies are deferred source
spans. Registration parses their headers, signatures, and patterns,
but does not lex or parse the associated braced body merely to discover its
end. Registering a deferred `fn` or `struct` is not a request to prepare or execute it.

A dedicated delimiter scanner locates the matching outer `}` while recognizing
only what is necessary to avoid false brace matches:

- nested braces;
- string and character literals;
- line comments;
- block comments.

The same scanner finds the closing `]` of a generic `fn` or `struct` header's
attribute list. The following bodies remain opaque until selected:

- every unchosen primary, partial, or full family body;
- every unrequested zero-binder body, including the methods and constructors
  inside an unrequested deferred type;
- the unselected branch of an `if1`;
- the body of a zero-iteration `for1` or `while1`;
- the header attribute list of every unchosen function or structure family
  declaration, which is deferred with its body (section 5.4).

No token, parse, name, type, ownership, or phase diagnostic may originate
inside such a skipped body. A skipped body is explicitly not required to be
valid HUC. The delimiter scanner may report only that it cannot locate the
outer closing delimiter. Once a body is selected, the translator lexes, parses,
resolves, and checks it normally in its inherited context.

Each executed phase-loop iteration prepares its selected body and performs
the iteration's compiler calls and insertions in order. No iteration is skipped
because an earlier iteration produced the same values or text.

**Program mode.** At the first runtime request, fix the selected
function's signature including `callconv`. A forward suffices, and the
definition must match. Prepare definition attributes once at the first
runtime request if the definition is visible, otherwise with the body.

Queue generic functions and methods, including full specializations and
empty `<>` families, and every requested method of a generic structure.
When runtime code first needs a generic structure's definition, queue
its `copy`, `drop` and virtual bodies even if uncalled. Reuse a type first
prepared by a compiler query without repeating its compile-time items.
Selection alone queues nothing. Other methods of a generic structure
need a retained use. Count implicit calls, function values that enter the
program, and calls in field defaults and fieldwise inits.

At the end of the requesting file, prepare each queued program body once
under [the queue rules](declarations-and-preparation.md#35-point-of-call-and-point-of-instantiation).
Run its compile-time operations and process its insertions then. A call
to `bytes<Item>()` returning `usize` can precede the definition of `Item`
when only the queued body uses `size_of<Item>()`. The type name must
already be visible.

Prepare ordinary functions and ordinary `impl` definitions where written.
Check the field defaults of every structure, generic or not, as soon as
its layout is known (see
[Declarations and Preparation](declarations-and-preparation.md),
section 2.1). Then prepare the ordinary inline methods of a non-generic
structure in source order. Defaults and methods see every member of the
structure. Headers and initialization targets keep declaration order.
Check that a field named before `=` in an inline `init` or by a fieldwise
parameter precedes that `init` in the selected source. Its entry
expressions and block see the complete structure.

**Evaluation mode.** A compiler call needs its definition and type facts
at the call. Prepare the body privately and execute it then (section 4.2).
An inline method is available for execution once the structure completes.
An `@bytes<Item>()` call before `Item` completes therefore fails.

Resolve jumps once the prepared body is complete (section 5.8.2).

### 1.6 Compile-time control flow and insertion contexts

`if1`, `for1`, and `while1` execute while HUC1 prepares code. They are legal at all
of these scopes:

| Scope at the phase construct | Legal residual output |
|---|---|
| Module | Module-scope declarations |
| Structure or other type body | Members valid in that type body |
| Impl body | Method and static function definitions, plus [permitted forwards](declarations-and-preparation.md#41-method-declarations-in-the-structure) |
| Function body | Runtime statements and block-scope declarations |
| Nested runtime block | Runtime statements and declarations valid in that block |

The selected output is inserted at the phase construct's source position and
must be legal in that exact insertion context. A function statement selected
at module scope, or a module declaration selected inside a block, is a
diagnostic when the selected body is parsed. Phase control does not implicitly
move output one scope outward.

A phase construct makes no runtime block. So a declaration that an `if1`
selects has the scope of the runtime block around the construct. This
matters for a result local: the scope rule of
HUC0 specification section 7.8 is checked on the prepared body, after the
insertion (section 5.8).

A selected module/type body may interleave residual declarations or members
with compiler-only `let1`, expression, and control statements. Such statements
must use only compiler-available values; they execute during preparation and
erase. Function and block bodies use the mixed HUC1 statement grammar.

```huc
let1 EnableTracing: bool = true;

if1 (EnableTracing) {
    fn trace_enabled() -> bool {
        return true;
    }
}

struct Counters {
    if1 (EnableTracing) {
        let mut traced_calls: u64;
    } else {
        let mut calls: u32;
    }
}

fn run() -> void {
    if1 (EnableTracing) {
        log_trace();
    }
}
```

An `if1` condition must be a compiler `bool`. Only its selected branch is
parsed. A `for1` uses `for1 (initialization; condition; updates)`. As with
ordinary `for`, initialization executes once, the condition is checked before
each iteration, and updates execute from left to right after each completed
iteration. All three clauses use compiler-only values:

- Initialization is one `let1` declaration, one expression, or nothing.
- The condition is a compiler `bool`; omitting it means `true`.
- Updates are a comma-separated expression list, possibly empty, with the
  same optional trailing comma and per-expression boundaries as ordinary `for`.

A header `let1` is local to that loop, visible in its condition, updates, and
selected body, but not afterward. It is initialized once per execution of the
phase loop, not once per iteration. A `let1` declared before the loop may still
be used instead. The header scope creates no runtime block and does not change
where selected output is inserted. An ordinary compiler-only `for` inside a
selected module/type body uses a plain `let` header binding, as other ordinary
compiler loops do; it does not create a residual module declaration or field.

A `while1` reevaluates a compiler `bool`. Both phase loops prepare and insert
their body once per iteration and are bounded by the evaluator's resource
limits. A loop with zero iterations leaves its body opaque.

For example:

```huc
for1 (let1 mut index: usize = 0; index < 3; index += 1) {
    io::println(index);
}
```

The index and loop control disappear during preparation. The output contains
three calls with the arguments `0`, `1`, and `2`, not a runtime loop.

A label may prefix only an ordinary statement. To label generated
statements as a group, write `label work: { #make_work(); }`. Reject
a label directly on `let1`, a deferred declaration, a phase-control
item, an `@` item or an insertion. Ordinary `goto` can neither skip nor
repeat preparation. A `for1` or `while1` supplies no enclosing loop
for an ordinary `break` or `continue`, named or unnamed. Resolve
these exits in the [prepared body](#582-labels-after-preparation).

There are no `if2`, `for2`, or `while2` keywords. In a function executing in
the compiler, or an `@` or `#` operand, ordinary `if`, `for`, and
`while` already execute in the compiler environment. The same holds
for ordinary `switch` and `goto` in a function executed by the compiler.

### 1.7 Generic functions: residual and forced call modes

A generic `fn` has angle-bracket phase binders followed by parenthesized runtime
parameters:

```huc
fn choose<T: auto, Greater: bool = true>(mut left: T, mut right: T) -> T {
    if1 (Greater) {
        if (left > right) {
            return left;
        }
        return right;
    } else {
        if (left < right) {
            return left;
        }
        return right;
    }
}
```

A call retained in runtime code requests a concrete runtime specialization:

```huc
let selected: i32 = choose<i32, true>(runtime_left, runtime_right);
```

The phase arguments and concrete runtime argument types determine the
specialization. In program mode, ordinary parameters are typed symbolic
expressions and remain runtime inputs. Ordinary `if`, `switch`, `for`
and `while` that depend on them remain in the generated `fn`.
Compile-time control uses only compiler values and is resolved while
the function body is prepared.

Prefixing the call with `@` instead requires complete compile-time evaluation:

```huc
let folded: i32 = @choose<i32, false>(3, 5);
```

Each argument of a compiler call determines its parameter's binding kind: an
actual compiler value or a typed, unevaluated expression under section 1.7.1.
A function's name used as a value follows the same three steps as a call: it
selects a specialization, a call in the compiler needs its evaluation body,
and only a use that stays in runtime code requests the printed function
(section 5.12.2). A known-null function value as the callee of a retained
call is a compile-time error (section 5.12.3).
The call prepares the selected body in evaluation mode,
executes it in the evaluator with those arguments, and returns the result.
A compiler call never inserts code into its caller; code reaches a body only
through a `#` statement in that body
(section 3.2).

Preparation never sees ordinary argument values. Phase control, `@`
evaluations, and `#` insertions in a body run while that body is prepared,
once per occurrence, and may use only compiler-known values: phase binders,
`let1` storage, constants, and compiler queries. Ordinary parameters and `let`
locals exist only when the body executes: as symbolic runtime inputs after a
runtime request, and as concrete evaluator values during a compiler call.
Expression-bound parameters describe code instead of holding objects.
Runtime requests and compiler calls follow the same preparation rules, with
their respective generation modes and currently visible compiler inputs.
Preparation does not depend on ordinary argument values. It does know each
parameter's binding kind; `meta::is_expr_param(parameter)` exposes that
metadata without reading an argument.

Expression arguments likewise become available only when the compiler call
executes. An `@` or `#` inside its body cannot inspect its expression parameters
during preparation. Call `meta::expr(parameter)` directly in executing
compiler code instead. Its represented type can be carried by a family binder,
and its binding kind queried with `meta::is_expr_param`, during preparation.

Code that executes in the evaluator may use compiler-only values and call the
compiler library directly, without further `@` (section 1.9). A runtime request
must remove or resolve these operations during preparation, as it does for
`meta::is_expr_param`. Otherwise it rejects the function and names the
compiler-only operation that cannot survive.

The result of a compiler call may stay in compiler code; if it flows into
runtime code, it must be materializable as HUC0. Failure is a diagnostic, with
no fallback to runtime execution.

Preparing a body and emitting HUC0 are separate:

- A deferred `fn` used only in compiler calls has its body prepared and
  checked, but its runtime definition is not emitted merely for those calls.
  Local code inserted into it with `#` is part of its private body; module
  actions in evaluation mode are errors.
- A specialization referenced by retained runtime code is emitted at its
  point of instantiation under section 1.3, together with required definitions.
  Module actions belong to the function, structure or `impl` being
  prepared (section 3.2).
- A later runtime request requires preparation in program mode and emission of
  that definition and its module output. A completed evaluation-mode call
  does not satisfy this requirement or mark module output as
  already emitted.
- A never-requested family body remains deferred. Ordinary unnumbered `if`
  branches in retained runtime code still count as runtime code; only removed
  phase branches and other erased compiler execution remove that demand.

Ordinary `fn` definitions follow section 1.5 and pass through into HUC0,
even if called only at compile time or never called. Calling one from
compiler code under
section 4.1 does not make its emission demand-driven. Later optimization may
remove unused runtime functions.

Code inserted with `#` belongs to the body that contains the `#`, in that
body's generation mode. A code value holds local code only. Module code is
published by the module actions, which have a separate insertion anchor
(section 3).

### 1.7.1 Value bindings and expression bindings

Parameters keep the ordinary `name: Type` or `mut name: Type` spelling. In a
compiler call, each **argument** decides how its parameter is bound:

| Argument | Binding | Available operations |
|---|---|---|
| An actual compiler value, such as a `let1` object or a literal | Value | Ordinary value operations and supported method calls |
| An expression referring to runtime storage, including locals, parameters, and module-level globals | Expression | Binding-kind query, text extraction, and unchanged forwarding |

A function's name also supplies an actual compiler value: it names a
declaration, not runtime storage (section 5.12.4).

A runtime `let` therefore supplies an expression, while a `let1` supplies a
value. A plain `let` **inside an executing compiler function** also holds an
actual compiler value: its keyword does not turn it into an expression.
Module-level runtime bindings count too, even when their initializers are
constants. For example, if `calls` is a runtime global, `next(calls)` is a
runtime-dependent expression; capturing it does not read or update `calls`.
A `staged_file()` or `staged_line()` call written in the argument counts in
the same way: it is a constant that exists only when the staged file is
lowered (section 5.10).
Value bindings obey the usual copying, relocation, permissions, and cleanup
rules. Expression bindings hold descriptions, not objects; they have no value
slot or cleanup. Even a parameter declared `mut name: Type` cannot be mutated
when expression-bound. A represented type such as `mut Vector<Widget>*` still
retains its pointer permissions.

For example, this builder expects an expression for `items` and actual compiler
text for the two names, without declaring separate parameter kinds:

```huc
fn loop_forward<P: auto>(
    items: P,
    item: meta::Text,
    index: meta::Text,
) -> meta::Code {
    let source: meta::Text = meta::expr(items);
    let c: meta::Text = "__items_" + item;
    return meta::around(
        "{ let " + c + ": auto = " + source + "; "
            + "for (let mut " + index + ": usize = 0; "
            + index + " < " + c + "->size(); " + index + " += 1) { "
            + "let " + item + ": auto = " + c + "->data() + " + index + ";",
        "} }",
    );
}
```

These bindings are properties of individual compiler calls, not function types
or declarations. They apply to ordinary and deferred HUC functions; an ordinary
function must still have a valid eagerly prepared runtime definition. Use an
angle header for compiler-only builders such as the one above. Foreign calls,
constructors, explicit method receivers, and built-in operations keep their own
contracts: this rule does not give them symbolic execution. In particular, a
method executed in the compiler needs an actual receiver object.

Calls use ordinary argument syntax; no caller-side `capture` operation is
required. This applies in `#`, `@`, `let1` initializers, and nested compiler
calls, not only to functions called directly after `#`:

```huc
fn draw_all(widgets: Vector<Widget>*) -> void {
    let1 loop: meta::Code = loop_forward(widgets, "item", "index");
    #loop; {
        item->draw(index);
    }
}
```

#### Classifying arguments

Classify an argument before evaluating it, using its source context and the
declared types, not optimizer results or trial execution:

- During compiler execution, an existing parameter forwarded unchanged keeps
  its binding kind.
- A `let1`, literal, phase binder, or actual evaluator-owned object supplies a
  value. Operations using only compiler values also supply values.
- A HUC0-capable expression that depends on a runtime binding supplies an
  expression. Examples include `widgets`, `&widgets`, `scene.widgets`,
  `widgets + Offset`, and `get_widgets(scene)`, where `scene` is a runtime
  binding. Calls or constructors inside that captured expression do not run.
  A `staged_file()` or `staged_line()` call written in the argument is a
  runtime input too, so `staged_line()` and `count + staged_line()` both
  supply expressions.
- An explicit `@` subexpression is evaluated as compiler code, as are
  subexpressions with compiler-only types. Their calls can in turn receive
  expression arguments. For example, `@describe(widgets)` can produce a
  compiler text value by describing, rather than reading, `widgets`. Treat
  the result as a value when classifying the enclosing argument; runtime
  references inside that compiler computation do not propagate outward.

The compiler call itself is executed; these rules classify its arguments, not
the whole call as an expression to capture. A nested call with no runtime
input, such as `make_count()`, is a value computation. Do not inspect its body
to guess that it was meant as runtime code: if evaluation reaches an unsupported
operation, diagnose it. Never try evaluation and silently fall back to capture.
This holds even when that body uses a staged call: only a staged call written
in the argument itself is a runtime input.
Use the text-building interface when runtime code with no runtime inputs needs
to be emitted rather than evaluated.

Classification is structural, before executing ordinary short-circuit or
conditional operators: a runtime-dependent operand makes the enclosing
HUC0-capable argument an expression even if another operand is a constant.
Compiler-known components inside a captured expression must have HUC0
representations; substitute their values when rendering the text. A pointer
into compiler storage cannot be smuggled into generated code this way.

While preparing a body, its ordinary parameters and locals are code being
prepared, not available evaluator objects. Passing such a reference to another
compiler call can describe that code, but cannot inspect an incoming value or
recover an incoming expression's text early. Preserving an incoming binding by
forwarding applies when the function actually executes.

For an expression argument, resolve names and determine the type in the
argument's source context, without executing the expression. The argument may
refer to visible runtime globals as well as parameters or locals in the body
being prepared for later execution, in either program mode or evaluation mode.
Its represented type must be usable in HUC0. A compiler-only result is computed
as a value, not captured. No value is
copied, relocated, constructed, destroyed, or read by this binding operation.
Checked-use and cleanup effects belong to any later inserted occurrences, not
to the capture itself. Ordinary syntax, type, and access-permission errors in
the original expression still diagnose.

Process argument positions left to right: evaluate value arguments normally
and bind expression descriptions without executing their represented effects.
Capturing a call does not itself request emission of its runtime definition;
an inserted call that survives into HUC0 creates runtime demand normally.

An error in a body does not change a binding kind. Reading an expression-bound
parameter cannot make it a value, and calling `meta::expr` on a value-bound
parameter cannot capture it retroactively. Runtime bindings remain expressions
even if an optimizer could replace their reads with constants.

Deduction uses the expression's represented type. Match that type exactly to
the substituted parameter type; no implicit conversion wraps the
captured expression. Use an explicit cast in the argument if needed. Existing
structural specialization selects the implementation. There is no declaration-
level parameter-kind map and no new overload-ranking dimension. The same
specialization can receive different binding kinds on separate compiler calls;
prepare each call with its own binding metadata. This does not change public
name mangling or add caching. Failure in a selected body does not cause another
specialization to be tried.

#### Querying a parameter's binding kind

`meta::is_expr_param(parameter)` returns `bool`: `true` for an expression
binding and `false` for a value binding. Its single operand must name a parameter
of the current function, optionally parenthesized. A local, literal, member
access, or other arbitrary expression is a diagnostic. The query is compiler-
known and non-overloadable, not a first-class function. It neither evaluates nor
copies, moves, or otherwise observes the represented argument.

The query is available during body preparation and during compiler execution.
It is the narrow exception that exposes a parameter's **binding metadata** to
`if1`, not its value or expression text:

```huc
fn describe_argument<T: auto>(argument: T) -> meta::Text {
    if1 (meta::is_expr_param(argument)) {
        return meta::expr(argument);
    } else {
        return argument.describe();
    }
}
```

Here a value argument must provide a supported `describe()` returning
`meta::Text`. An expression argument needs no such method: the other branch
is not parsed or checked. An ordinary `if` would still check both branches and
is not a substitute for this `if1`. Two parameters of the same call may have
different binding kinds; query each separately.

For a retained runtime definition, all ordinary parameters are value parameters
and this query resolves to `false` during preparation. It is not a query for
"is this a compiler value?": those runtime parameter values remain unavailable
to preparation. No binding tag or compiler query survives into HUC0. Runtime
calls retain their ordinary argument evaluation and value semantics.

#### Using and forwarding expression bindings

Inside an executing compiler function, an expression parameter may only be
passed unchanged to another compatible function parameter, or supplied to
`meta::expr` or `meta::is_expr_param`. Parentheses around the parameter
are harmless. Forwarding preserves its represented type and original
expression, rather than capturing the helper's formal parameter name. Do not
read its fields, call its represented object's methods, dereference it, take
its address, assign it, compare it, return
it as a value, or store it in a `let`. Those operations would need a real object.
The represented type can be inspected through existing binder-based queries;
this adds no general reflection API or symbolic execution of its methods.

`meta::expr(parameter)` is a compiler-known, non-overloadable operation
with exactly one expression-parameter operand and result type `meta::Text`.
It is not a first-class function. A value parameter, local, literal, or arbitrary
expression used as its operand is a diagnostic. It returns parenthesized HUC0
expression text, with HUC1 substitutions and necessary concrete naming applied;
whitespace and comments need not match the source. It does not evaluate the
expression. Calling it twice produces text twice, not two executions.

The text renders a `source_file()` or `source_line()` call as its literal, with
the position where the argument is written. It keeps a `staged_file()` or
`staged_line()` call as written; HUC0 accepts that spelling too (section 5.10).

For a resolved family reference, "concrete naming" means the canonical qualified
HUC0 name of the selected specialization, using the same name as ordinary HUC0
printing (section 1.3). Assign that name when resolving the concrete signature;
the function body need not be emitted or prepared for runtime merely to name it.
When the text is inserted in the same translation unit, that ordinary concrete
name resolves to the recorded specialization. A reference retained in program
code requests its runtime definition and dependencies normally. A reference in
a private evaluation body follows compiler-call rules and does not by itself
require runtime emission. Unused text requires neither.

The final HUC0 contains the required concrete declarations and definitions;
its reader needs no HUC1 name table. Generated names remain opaque implementation
details: builders may reuse the returned text, but must not construct names by
guessing a mangling scheme or expect them to be portable between compilations.
This is ordinary lookup of compiler-assigned names, not hidden links attached
to text. Source names left unqualified still follow insertion-site lookup.

The result is ordinary text, not a bound syntax handle. Builders concatenate,
store, or edit it normally and pass it to `meta::local`, `meta::module`,
or `meta::around`. Constructing `meta::Code` does not validate the
fragments as expressions or statements; insertion performs the checks in
section 3. Unqualified names in the inserted text use insertion-site lookup.
There is no hidden link back to the original declarations or a hidden assertion
that inserted text must retain the type used for dispatch. A generated variable
can shadow an original name and still type-check; avoiding unwanted rebinding
is the generator author's responsibility.

To reduce accidental rebinding, initialize one nonconflicting temporary from
the expression before introducing loop indices or other helper declarations,
then use that temporary in the generated code. Prefer `__`-prefixed names for
builder-authored helpers, such as `__loop_items`. This is a recommendation, not
a reserved namespace or an enforced rule. Collision avoidance remains entirely
the author's responsibility; bindings already shadowed at the insertion site
remain shadowed. This idiom is not automatic name hygiene; section 7.4 of
[Use Cases and Examples](use-cases-and-examples.md#74-a-generated-loop-around-an-original-block)
shows the difference.

No capture-specific runtime lifetime or scope restriction is added. The text
owns no represented object and may be retained after the builder returns.
An unavailable name at insertion is an ordinary lookup error; a name that
resolves differently uses that new binding. Each inserted occurrence executes
under normal control flow, with the usual value, permission, and lifetime rules.
Duplicated text can therefore duplicate side effects. To evaluate an expression
once, generate one binding and reuse it. Temporary values, including Advanced
containers, are permitted: an enclosing generated binding can own them through
the wrapped block. No lifetime extension is implicit, and unchecked pointer
misuse remains the programmer's responsibility.

These rules do not change ordinary runtime calls: a materializable `let1`
scalar can still supply a runtime value parameter. They do not add general
struct-value materialization or allow a pointer into compiler storage to escape.

### 1.8 Unified functions, types, and compiler storage

A function can name module-level `let1` values and those in its own body,
not enclosing structure/impl block values or module-level phase-loop counters.
Those block values die at their closing brace; methods and field defaults
cannot capture them.
A late private preparation that places a module `let1` does not add it to the
module snapshot used by later method preparation. See the normative
[impl scope rules](declarations-and-preparation.md#43-initial-scope).

Design status: the restrictions on capturing enclosing block `let1` values
and later naming a `let1` created only in a discarded private view are
provisional, pending a separate capture/lifetime design. These cases remain
errors under the current rules; this is not a permanent exclusion of such
capabilities.

There is no separate `fn1` or `struct1` declaration. Use `fn` and `struct`,
with a deferred angle header for compiler helpers and compiler data types.
`<>` alone is enough; nonempty binders add parameterization. The same partial
and full specialization rules apply to compiler helpers, runtime functions, and
types.

Fields and working locals use plain `let`. Their storage belongs to runtime
code or the evaluator according to the use of the definition. `let1` still
declares explicit compiler storage, including module-level compiler state or
a variable needed while preparing retained runtime code. Function parameters
and fields do not require a numbered declaration.

```huc
struct BuildOptions<> {
    let tracing: bool;
    let inline_limit: usize;
}

fn add<>(left: i32, right: i32) -> i32 {
    let result: i32 = left + right;
    return result;
}

let1 answer: i32 = @add(20, 22);
```

`BuildOptions<>` is not inherently compiler-only: its scalar fields also permit
runtime storage. A type containing a compiler-only field, such as
`meta::Text` or `meta::Type`, cannot be stored at runtime. This applies
transitively through its fields. Compiler-only types may appear in a deferred
function's ordinary parameters and result for compiler calls; a runtime request
for such a signature is rejected. Merely registering it is not a runtime request.

A function body may contain `@` evaluations and `#` insertions; these run
while it is prepared and need not make its runtime definition invalid. Its
executed code may also use compiler-only values when the function runs in the
compiler. What must not survive a runtime request is a compiler-only value,
operation, or dependency in the retained signature, storage, or executable
body. An ordinary declaration without an angle header requests runtime
preparation immediately, so use `<>` when a definition is intended only for
compiler use. For example, `fn counter_decl() -> meta::Code` without `<>`
is rejected, because its runtime signature would be compiler-only. A function
type that uses a compiler-only type is compiler-only too, and a value of it
lives only in the compiler (section 5.12.1). Ordinary
methods and constructors inside a deferred type are processed in that type's
requested context.

Compiler-only values may be used by phase control, family arguments,
evaluation, reflection, and generation. None may leak into HUC0. A deferred
function without compiler-only types is allowed at runtime if its resulting
definition is valid after preparation; there is no replacement `consteval`
marker. Compiler calls may reuse ordinary functions under section 4.1; this
does not make their runtime emission lazy.

#### Compiler storage

A `let1` is typed compiler storage with a scope. A module-level declaration
has one identity per translation unit, but its value belongs to the current
module's **compiler state**. Imports merge values into that state as described
in section 1.8.1. A function-local `let1` belongs to one preparation or compiler
call; different calls, specializations, and phase-loop iterations get their own.

Compile-time code that can name a `let1 mut` may assign it: compiler
assignment items, phase-control clauses, `@` and `#` operands, and deferred
functions executing in the compiler.
Ordinary functions evaluated under section 4.1 still cannot name `let1 mut`
storage directly. They may change compiler objects through pointers they
receive, including a borrowed receiver. Mutation permissions and access checks do not change.

An assignment, pointer write, or method call changes only the active compiler
state. It never changes a dependency's saved state or a sibling module's state.
This applies equally to numbers, structures, pointers, and allocated objects.
There is no separate configuration declaration or scalar-only restriction.

A read during preparation is fixed into that prepared body. An executing
compiler call reads current values in its active state. Compiler calls inherit
that state, including calls to imported functions: lexical name lookup still
uses the callee's source, but calling it does not switch storage to its module.
Thus an imported helper can update the caller's version of an imported
`let1 mut`, or an object passed by pointer. Repeated calls execute again.

Preparing a retained runtime definition is different from executing a compiler
call. Program-mode preparation uses the selected definition's source module:
its working state if still being processed, otherwise a private working view
of its completed state. It does not use the requester's merged state. The same
rule applies to preparing canonical type layouts and other shared declarations,
even if requested during evaluation. A late preparation cannot modify the
completed source module. This prevents importer values from changing the
meaning of one shared runtime definition or type. Existing program definitions
remain once-only; use explicit generic arguments for distinct versions.

Each distinct late program-mode preparation gets a fresh working view of the
completed defining-module state. Never reuse a previous preparation's changed
view, including for another specialization of the same family. Compiler calls
executed within one preparation share that preparation's view; a nested request
for a different retained definition starts its own preparation. An in-progress
recursive reference does not start another one. Keep a view until its dependent
work and queued insertions finish, then clean it up privately under section 1.8.1. Do not
publish its writes back to the completed module.

Late writes remain allowed. Consequently, a module counter is not a unique-name
allocator across late preparations: each starts from the same saved value.
Generated names must distinguish their declarations independently of that
counter. The existing duplicate-definition checks still apply.

Evaluation-mode preparation and execution use the active requesting state.
They may deliberately observe different `let1` values from program-mode
preparation. This is compiler-state behavior, not a change to ordinary runtime
value operations. An already prepared body retains constants it has embedded;
a later state change does not rewrite it.

Declaring a `let1` twice in one scope is a redefinition error, including across
namespace sections. Importing the same declaration through different branches
does not redeclare it. Use ordinary assignment to change a mutable value.

A function-local `let1` lasts until preparation completes in program mode,
or until its compiler call finishes in evaluation mode. Module-level state is
saved when its source finishes and remains available until translation ends.
section 1.8.1 defines merging and cleanup of those saved states. Ordinary
assignment still destroys the replaced value under HUC0 specification section 6.3; import merging
is not an assignment expression.

### 1.8.1 Isolated compiler state and ordered imports

Each module is processed from its own source and its own ordered imports, not
from its importer's current compiler state. A completed module saves the values
and lifetime state of its module-level `let1` objects and supporting memory.
That result includes inherited state, not just objects the module changed.

Process direct imports in source order. Merge each dependency's completed state
into the importing module. For the same logical object, the later import's
complete value and lifetime state replace the earlier import's entry. Entries
found only in one branch remain. A later unchanged value wins too: there is no
special distinction between a default and an explicit override.

For example, if `a::t` starts at 3, `c` imports `a` and changes its value to 5,
and `d` separately imports `a` and changes its value to 7:

| Context | Value of `a::t` |
|---|---|
| Completed `a` | 3 |
| Completed `c` | 5 |
| Completed `d` | 7 |
| Parent importing `c`, then `d` | 7 |
| Parent importing `d`, then `c` | 5 |

If `d` does not change `t`, it contributes 3 and replaces `c`'s 5 in the
parent. If both independently increment the inherited 3, both contribute 4;
the parent gets 4, not 5. No assignment is replayed during merging.

“Same object” means the same declaration or allocation identity, not the same
name, type, or bytes. Two unrelated modules' `t` declarations remain different
objects. Independently created allocations remain different too. Subobjects
belong to their containing object: merge a whole structure or allocation block,
not fields or elements from different versions.

All source import forms use this rule, including `import1`, `pub import`, and
`as _`. Loading source once and merging its result are separate operations:
a later import reuses the completed state without repeating initializers,
compiler calls, declarations, or specialization registration. Normal duplicate
direct-import and import-cycle diagnostics remain.

State includes supporting private objects and allocations needed by imported
values. Carrying this state grants no additional name access. Existing
`pub`, visible-module, and pointer-permission rules continue to apply.

#### Reads of objects missing from the active state

A generic prepared in a library's state may evaluate a specialization written
in the file of a caller-defined type. That specialization can name its own
file's compiler objects even though they are absent from the library's state.
Resolve such reads as follows:

1. Use the active state's entry if one exists. An inactive, uninitialized, or
   deallocated entry is still an entry; never bypass it with a fallback.
2. If a module-level object has no entry, read its version from its declaring
   module's completed state. This is a read-only fallback, not an import or
   a merge. Do not consult an importer's or sibling's modified version.
3. If that module has not completed, or its saved entry is unavailable or
   invalid, diagnose the access. Do not finish a module recursively or guess
   its future value. Pass the needed value explicitly when an earlier request
   must work before that module finishes.

Name visibility is checked first using the executing code's lexical context.
Fallback does not let library source spell otherwise invisible names. Only
already resolved objects are eligible; there is no implicit module loading.

Read supporting allocations through the same saved state when their IDs are
also absent from the active state. Active entries always take priority. Mark
fallback entries read-only even if their types permit mutation. Direct writes,
writes through aliases or methods, relocation out, construction, destruction,
and deallocation of such entries are diagnostics. Explicit copying is allowed
when the type supports it and its `copy` method does not modify fallback
storage.

Fallback entries are not owned by the working state: do not forward them as
import-merge entries or destroy them during that state's teardown. Retain the
provider-state reference for borrowed pointers and record it as a dependency
for diagnostics and future package artifacts. No function-local or expired
allocation is made live by fallback.

#### Objects and pointers

Compiler pointers identify logical objects and positions within them. Resolve
a pointer through the active state, with the read-only missing-object fallback
above, not through a host address. Two aliases of one object resolve to the
same version within that state.

For example, `a` may declare:

```huc
pub let1 mut t: u64 = 3;
pub let1 p: mut u64* = &t;
```

After an importer assigns 7 to its `a::t`, reading `*a::p` there gives 7 too.
The saved state of `a` still contains 3. Writing through `a::p` changes the
same importer-local object as direct assignment. Reassigning a mutable pointer
changes its target; it does not itself replace the pointed-to value.

The same rules cover Advanced values and their allocations. An importer may
relocate or destroy its version under the usual permissions and lifetime rules.
The dependency's version remains intact. Save inactive slots and deallocated
object identities too, so a later state cannot accidentally restore an earlier
live version where the winning state says it is dead. Ordinary checked-use and
evaluator diagnostics still apply to the resulting state, including stale
pointers and invalid ownership created by user code.

Saving and merging state are compiler operations, not HUC value operations.
They do not call a `copy` method, run `drop`, relocate the dependency's
source, or require a type to be copyable. A `[norelocate]` value keeps its
logical identity across them; the implementation may move host storage only
when HUC code cannot observe the move. The compiler may share unchanged
representations internally, provided writes remain isolated and aliases keep
their meaning.

#### Cleanup

Ordinary assignments, scope exits, explicit destruction, and deallocation run
normally in the active state. A saved dependency state is never changed by
those operations. Function-local objects cannot outlive their ordinary scopes.

After program output is complete, clean up each completed module state in its
own private working view, in reverse module-processing order. Within a view,
destroy its remaining live module-level values in reverse recorded
initialization order, including inherited values, then apply the existing leak
checks. Each value is destroyed once in that view; separate views have separate
lifetimes. A `drop` may change accessible mutable dependency objects in that
view, but cannot change any other saved view. Compiler metadata discarded when
one imported version loses a merge does not itself run user cleanup.

Only memory needed by surviving state entries, pointers, or lifetime records
needs to be retained. Discarding an unselected saved version is not a HUC leak;
leaks caused by executing HUC code remain errors. End-of-unit cleanup writes
are not published back as a module's completed result.

This rule can repeat cleanup of inherited values across many module states.
It is an accepted compile-time cost, not a promise of one destructor call per
declaration for the entire build. Shared backing storage alone does not permit
skipping a state's cleanup: a destructor may read that state's other values or
report an error. Basic values without cleanup need no destructor work. An
error during cleanup names the state being cleaned up and ends the
translation. Shared cleanup would need a separate design decision.

#### Definitions, generated code, and later package builds

Module state and name lookup are separate. Ordinary names generated after a
module finishes retain preparation-local visibility. Late specializations and
impl blocks instead apply prospectively under section 3.2's late checks.
Runtime globals remain one shared runtime
object per declaration; this isolation applies only to compiler state.

Generated text uses its insertion site's active state. The insertion request
keeps that context when output waits for a forward anchor; strings themselves
carry no state. Building code and inserting it remain separate operations.

Runtime specialization identity and mangling do not acquire an implicit state
argument. Program-mode preparation uses its source module as described above.
Packages must preserve each module's completed state, logical object identities,
and existing prepared definitions. Importing a saved result then performs the
same merge as importing source. The dependency record includes the order of
imports; parallel completion order must not affect the result.

See the
[single-document walkthrough](compilation-model.md#87-one-walkthrough-values-objects-and-pointers)
for the complete diamond example.

### 1.9 The `@` evaluation-island operator

`@` goes before an expression and evaluates it at compile time. This is called
an evaluation island because the surrounding code may still be runtime code.
It does not mark a declaration and never forms part of a type.

The following illustrates the spelling when a compiler query API is available;
the query itself belongs to the future reflection library:

```huc
let1 function: meta::Function =
    @meta::find_function("render");
```

The declared type above is `meta::Function`, not `@Function` and not
`@meta::Function`.

The whole operand of `@` is compiler code: calls, operators, constructors, and
method calls inside it need no further `@`. The same holds in other places that
only hold compiler code: `if1`, `for1`, and `while1` clauses,
`let1` initializers, compiler assignment items, and the operand of `#`.
Automatic expression binding at a function argument boundary
is the exception: runtime-dependent arguments are
described rather than executed (section 1.7.1). An explicit inner `@` requests
evaluation of that subexpression, with the same argument-binding rules for its
own calls. Elsewhere a redundant `@` has no effect.

Code that executes in a compiler call is compiler code too, so a function used
that way calls the compiler library directly. In any function body, however,
`@` keeps its preparation meaning: it marks a value computed once while the
body is prepared, which cannot read the body's parameters or `let` locals
(section 1.7).

An evaluation island must not read a runtime-only value. Its result may be used
by compiler code without materialization. Passing runtime expression text to an
expression-bound parameter is not a read (section 1.7.1). The binding-kind query
can inspect a parameter's metadata during preparation, not its value or text.
A result flowing into residual runtime code must have an exact HUC0
representation, such as a scalar, boolean, floating value, or string literal
accepted at that location. A floating value whose bits cannot survive
a literal prints with [`bit_as`](#583-bit-reinterpretation-and-field-offsets).
A closed enum value prints as a qualified enumerator (section 5.8.1).
A function value prints as the name
of its function or method, with a cast when needed, or as `null`
(sections 5.12.5 and 5.12.6). Compiler handles, `meta::Code` values,
compiler-only structures, and pointers to compile-time objects, including
values that contain them, cannot be materialized as runtime values.

A standalone phase-expression item has this form:

```huc
@compiler_check();
```

It is legal at module, type-body, function, and nested-block scope. The
expression must completely evaluate in the compiler and have type `void` or
`never`, which suits compile-time checks. The item itself is erased. A standalone expression
of type `meta::Code` is rejected with a hint to use `#`.

A compiler assignment item changes compiler storage directly:

```huc
module options.fast;

import options.defaults;

defaults::checks = false;
```

It is legal at module scope and at type-body scope, including inside selected
phase bodies there. It runs in the compiler, changes only the active state
(section 1.8.1), and is then erased. Its target must be compiler
storage: a `let1 mut`, or a place reached from compiler storage through fields
or pointers, such as `a::pair.x` or `*a::p`. Both sides are compiler code, so
calls in them need no `@`. Compound assignment such as `count += 1;` is
allowed. The item cannot be marked `pub`, and it cannot assign a runtime `let`
global; runtime code changes those at run time. Directly at module or
type-body scope, a bare expression that is not an assignment still needs `@`.
Inside a selected module or type phase body, other compiler-only expression
statements remain allowed as before (section 1.6).

At module scope, the item runs in source order. In a type body, it runs when
that body is prepared, in the state that preparation uses:

```huc
module shapes;

pub let1 mut declared: usize = 0;

struct Point {
    declared += 1; // Runs while Point is prepared: 1.
    let x: i32;
    let y: i32;
}
```

Names resolve as in the type body. The type's own fields are runtime members,
not compiler storage, so `x = 1;` in the body above is a diagnostic. An
ordinary structure is prepared when encountered, in its module's working
state, so its assignments act like module-level ones at that point. A generic
structure runs them once per prepared specialization. A specialization
prepared after its module finished uses a fresh private view of the completed
state, and its writes are discarded (section 1.8). A counter in a generic body
therefore cannot count specializations requested from other modules.

`@` does not insert code into the code around it, except for direct
program-mode `meta::module` and `meta::module_before` actions
(section 3.2). When an evaluated function
inserts local code into its own body with `#`, that code stays in its private
body (section 3.3). Code enters a body only through a `#` statement there.

Compiler-supplied intrinsics have their specified behavior in the active
preparation; they have no user body to prepare privately. In particular,
`meta::emitting()` reads the active generation mode, including as an `if1`
condition.

`@this` is reserved for a future contextual-reflection proposal. Bootstrap
HUC1 diagnoses it rather than treating the receiver as compiler metadata.

A generic `fn` call retained in runtime code requests a residual specialization.
Applying `@` selects the same family and specialization rules but requires
compiler execution. A bare call reached while code executes in the compiler
also executes there; lack of `@` alone does not create a runtime-emission
request.

### 1.10 Imports and residual HUC0

Each HUC1 source file imports only HUC1 modules (section 5.1). An
ordinary import may also re-export.

```huc
import app.data;
import1 app.schema;
pub import app.shapes;
```

`import` processes the imported source in the same translation unit under
section 5.1. It exposes the module's `pub` declarations of every kind:
runtime declarations, generic families, and compiler-only declarations such
as `let1`, each under its usual phase rules. Importing a
compiler-only value does not make it usable as runtime storage.
`import1 app.schema;` exposes only the compiler-only declarations of
`app.schema` and creates no runtime dependency. `pub import` also
re-exports the imported module (section 5.1). Import cycles are rejected
with the complete cycle path.

Every HUC1 file already has the [`meta` namespace](#21-bootstrap-boundary).
It adds no source import, re-export or module state to merge. All imports
and the built-in binding disappear from flattened HUC0. Retained declarations
use namespace sections and canonical references.

Residualization removes the phase mechanism itself:

- retain ordinary syntax after phase selection, with method declarations
  in structures and all method bodies in `impl` blocks (section 1.3);
- native unions keep their typed members and explicit alignment.
  Addresses in global initializers keep their symbols and paths.
  Sections 5.8.4 and 5.8.5 give the checks;
- enum declarations retain their representation, member order and
  explicit aliases. Preserve labels, the names on loop exits and the
  block boundaries that determine their scopes, including separate
  switch arms (section 5.8);
- generic structure, function, and variable requests become concrete declarations
  and references;
- generic family declarations, phase control, compiler-only declarations, `import1`,
  evaluation-island calls, and `#` statements disappear;
- a forced materializable result becomes ordinary HUC0 syntax;
- the declarations that HUC1 added to a structure are printed in that
  structure, as fieldwise inits and a fieldwise copy (section 5.15.6);
- each `source_file()` and `source_line()` call becomes a literal, in every
  HUC1 file of the translation unit. Each
  `staged_file()` and `staged_line()` call is printed unchanged (section 5.10);
- generated code parsed and checked under section 3 is printed at its
  specified insertion points in program mode; private evaluation-mode bodies
  are not printed merely because they were evaluated.

The emitted translation-unit text, rather than an internal HUC1 AST, is the contract
between rounds. Running the HUC0 translator on it must require no compatibility
mode and must reject any remaining numbered construct.

### 1.11 Identity, recursion, and determinism

A concrete family specialization is identified by:

- the primary family's stable declaration identity and definition hash;
- serialized explicit and deduced phase arguments;
- for a normal generic `fn` call, its concrete runtime argument types;
- for a function with `mut?` parameters, one hidden `bool` for each such
  parameter, which says whether that version is writable there
  (section 5.13.2);
- the target ABI and enabled language features;
- hashes of imported or reflected declarations on which selection or preparation
  depended.

A closed enum value contributes the enum's nominal identity and its
representation value. Two names for one value select the same
specialization. Equal representations from distinct enums remain distinct.

An alias adds no identity. This includes `usize` and `isize`, which name
fixed-width types of the target (HUC0 specification section 4). With 64-bit
pointers `Vector<usize>` and `Vector<u64>` are one specialization, whichever
is requested first. For a generic variable `value<T: auto>`, `value<usize>`
and `value<u64>` are then one variable. With 32-bit pointers they are two. Two
overloads or full specializations that differ only in such names conflict on
the target where the names agree.

A floating phase argument contributes its type and exact target bits.
For example, `bit_as<u32>` can distinguish `0.0f32` from `-0.0f32`
and distinguish two NaN payloads. A specialization must preserve
those distinctions.

A function value bound to a phase argument is part of the key, like any
other phase argument. Its kind is part of it too: an exact implementation
and a slot of one method are different values (section 5.12.3).

Runtime argument values are not part of a normal function-specialization key.
They are concrete evaluator inputs only for a forced generic call using `@`. Equivalent
requests within one program produce one concrete specialization.

The translator processes one translation unit in deterministic source and
first-import order. Queue each concrete program body once in the file
whose code led to the request, even when a library asks on its behalf.
Follow first-request order. Break simultaneous requests by declaration
order in the structure. Append nested requests to the back. Drain the
queue before final file checks and saving the module's state. The
output depends on the complete runtime-needed specialization closure, including
requests from importing sources. A caller-defined type is a valid phase
argument; the family need not import the caller. Substitution carries canonical
type identity, while names in the body still resolve in the source context of
the selected definition (section 1.3), not the requester's.
Program-mode specialization preparation uses the selected definition's module
state, not the requester's merged state (section 1.8). This isolates compiler
storage, not late generated declarations: late specializations and impls can
make request/import order observable (section 3.2).

The translation unit records each program definition, its checked body,
generation origins, and ordered module output. Each ordinary function definition
or concrete generic `fn` specialization is prepared and publishes its
program-mode output once. Repeated runtime uses reference that definition;
they do not replay generation. This is definition identity, not reuse of a
compiler call's result. Different specializations and distinct `#` insertions
within one preparation remain
distinct requests; only identical resulting module declarations are shared
(section 3.3).

Each `#` statement runs while its containing body is prepared and inserts the
code its operand produces at that point. A function that builds code runs on
every compiler call, even with identical arguments. A caller may explicitly
store its result in `let1` and use that value again; every `#` still performs
its own insertion. Module actions are errors in evaluation mode; a private
evaluation never consumes the later program-mode emission opportunity.
Runtime calls execute prepared bodies; they do not rerun their
compile-time operations. Generation mode, compiler-state values, and dependency
fingerprints do not add inputs to name mangling.

An identical runtime function specialization requested while it is already being
constructed denotes a recursive reference to the in-progress function. Compiler
calls instead execute with the normal recursion/resource limits: an in-progress
evaluation is not a computed result. An
infinitely recursive concrete type layout is a diagnostic. An error in a
program definition ends the translation. Each compiler call resolves its
private body using its saved lexical lookup environment and currently
applicable dependent members/specializations. It cannot see pending output or
unrelated names from the requester's scope. Declaration availability is not
part of name mangling.

The core compiler environment is deterministic. It has no implicit access to
wall-clock time, randomness, process environment, network, or arbitrary
filesystem state. A future build API may expose tracked external inputs, but
each such operation must register its identity and content hash in the
dependency graph.

At most 512 HUC calls may be active during compiler execution; entering call
513 is an error. Count written and generated lifecycle calls through body
preparation, execution, and cleanup, but not intrinsic or automatic field
cleanup frames. Arguments execute before the callee frame starts. `@` and `#`
do not reset the count. Show the five innermost and five outermost frames,
the skipped count, and the initiating site; a full trace is optional.
See
[Declarations and Preparation §6](declarations-and-preparation.md#6-at-most-512-active-compile-time-calls).

An implementation may impose configurable instruction, allocation,
specialization-depth, and generated-byte limits. The specialization-depth
limit follows the chain of first requests, including queued bodies that
never nest on the compiler's stack. Stop an unbounded sequence such as
`f<N>` requesting `f<N + 1>` and show the chain. Exceeding a limit is a
compile-time diagnostic with the phase call stack. Deterministic source order,
candidate ordering, serialization, and generated naming are required.

## 2. Compiler environment and future reflection

### 2.1 Bootstrap boundary

The bootstrap HUC1 language does not standardize the full reflection and
structured-editing library. It supplies the phase evaluator, internal canonical
type and declaration identities needed for specialization, the
generated-code values, `#` insertion, generation-mode query, and explicit
compile-time diagnostics in section 3, and compile-time allocation in
section 4.3. This deliberately keeps the first HUC1-to-HUC0 milestone
independent of an unfinished public compiler object model.

Every HUC1 file starts with `meta` bound to the built-in compiler
interface, before the first import. Use `meta::` directly, including in
[inserted HUC1 source](#32-code-values-and--insertion). The same binding
is available in program mode and evaluation mode. The usual phase rules
still apply. For example, HUC1 checks `T` while preparing this function.

```huc
fn require_basic<T: auto>() -> void {
    if1 (!is_basic<T>()) {
        @meta::error("expected a Basic type");
    }
}
```

The compiler supplies one versioned, inspectable interface before it
indexes user modules. Lookup of `meta::` never searches the import roots.
Its members have ordinary qualified names. Write `meta::Code` as a type
without `@`. The compiler supplies no other alias for this namespace.
[Section 5.1](#51-source-keywords-and-imports) covers name conflicts.

| Bootstrap interface | Rules |
|---|---|
| `meta::Text`, `meta::Code`, `meta::local`, `meta::around` | [Local code and insertion](#32-code-values-and--insertion) |
| `meta::module`, `meta::module_before` | [Module actions](#32-code-values-and--insertion) |
| `meta::expr`, `meta::is_expr_param` | [Expression bindings](#171-value-bindings-and-expression-bindings) |
| `meta::is_writable` | [Pointer permissions](#5137-a-test-in-the-body) |
| `meta::emitting` | [Generation mode](#31-program-mode-and-evaluation-mode) |
| `meta::error` | [Compile-time errors](#36-explicit-compile-time-errors) |
| `meta::allocate`, `meta::deallocate` | [Compile-time allocation](#43-compile-time-allocation) |

### 2.2 Future reflection model

A future member-list query returns a snapshot: additions during iteration do
not change that list. Querying again observes the then-known members.
A snapshot of an incomplete type exposes its known declarations.
Only copyability and relocatability
have [early answers](#53-layout-and-property-queries).

A later compiler-library specification is expected to expose immutable
semantic snapshots and stable IDs for concepts such as:

```text
meta::Environment
meta::Module
meta::Declaration
meta::Type
meta::Function
meta::Class
meta::Statement
meta::Expression
meta::Instruction
```

These names are design directions, not a specified API. In particular, this
document does not yet standardize their constructors, query methods, ownership,
or serialization.

The future environment should let compiler programs discover their complete
tracked compilation environment; inspect modules, declarations, types,
functions, statements, and expressions; ask explicit semantic questions; and
use the results to generate code. The model must obey these constraints:

- handles identify immutable snapshots rather than exposing mutable compiler
  AST nodes;
- IDs and metadata iteration order are stable for one translation;
- queries record their inputs for reproducibility and dependency reporting;
- structured changes, validation, and commits are explicit operations;
- there are no ambient mutable arrays named `types`, `functions`, or
  `variables`;
- only concrete runtime declarations and already materialized family
  specializations are enumerable as declarations; an uninstantiated family
  does not imply an infinite set of types or functions.

`meta::Code` already exists in the bootstrap as generated text (section 3.2). A future
structured generation API may extend it with typed syntax or
semantic builders, hygiene, and pre-commit checking. Its design is a separate language-library
proposal and does not replace the text-generation rules below.

### 2.3 Reserved contextual `@this`

A future proposal may make `@this` produce the narrowest compiler handle for
the lexical location:

- in a function, method, or nested block: `meta::Function`;
- in a type body outside a method: `meta::Class` or the corresponding
  future general type-declaration handle;
- at module scope: `meta::Module`.

It would not return a universal environment object. A function handle could
deliberately navigate to its owning class or module and from there reach other
APIs. In a method, `@this` would mean the enclosing compiler function, while
ordinary `self` remains the runtime receiver object, and `&self` its address.

This is only a reserved direction. A separate design must settle exact handle
types, navigation, dependency tracking, identity, nested declarations, and
behavior during code preparation. This proposal may be specified before the
compiler implements it, but no program may depend on it until its rules are
adopted and its implementation support is declared.

## 3. Text generation and insertion

### 3.1 Program mode and evaluation mode

Preparing a function body means resolving its phase arguments, selecting phase
branches, running its `@` evaluations and `#` insertions, and checking the
resulting code. There are two **generation modes**:

| Mode | Purpose | Local code from `#` | Module actions |
|---|---|---|---|
| Program mode | Prepare code for the HUC0 program | Insert into that code | Publish at the stated anchor |
| Evaluation mode | Prepare a private body for the compiler to execute | Insert into that private body | Error |

Both modes run during compilation. They do not describe when runtime code
executes. Retained modules, types, ordinary `fn` definitions, and runtime-needed
generic `fn` specializations are prepared in program mode. A compiler call to
any user `fn` prepares a private body in evaluation mode and then executes it.
Inserted local statements are parsed and checked before subsequent statements
use their names. No runtime function body or module output is published merely
for that evaluation request. An ordinary `fn` may independently need both
preparations because its runtime definition remains in HUC0 under section 1.7.

A `#` always inserts into the body that contains it, in that body's mode. A
compiler call prepares its callee's body separately and never changes where the
caller's code goes. When a generic type needs preparation, its fields
belong to that type.
One nominal type specialization must have a consistent field definition and
layout across its compiler and runtime uses.

#### Querying the mode

The query `meta::emitting()` returns a compiler `bool`. It is `true`
while the current body is being prepared in program mode and `false`
in evaluation mode, including in code executing in a compiler call.
The value is fixed for one preparation. Structural specialization
selection never depends on the mode (section 1.3).

Phase control resolves the query before either branch is parsed, so one
definition can take a different path in each mode:

```huc
fn square_decl<>() -> meta::Text {
    return "fn square(x: i32) -> i32 { return x * x; }";
}

fn area<Scale: i32>(side: i32) -> i32 {
    if1 (meta::emitting()) {
        @meta::module_before(square_decl());
        return Scale * square(side);
    } else {
        return Scale * side * side;
    }
}
```

The emitted `area<2>` calls the generated `square`. The evaluated `area<2>`
never refers to it. Without the guard, evaluating `area` attempts a module action in
evaluation mode and is an error.
The two bodies may differ by design, and the compiler does not compare them;
keeping their results consistent is the programmer's responsibility.

### 3.2 Code values and `#` insertion

Generated code is a compiler-only value of type `meta::Code`. The built-in
`meta` module provides two local-code constructors.

```huc
meta::local(text)           // code that takes the place of the `#`
meta::around(before, after) // local code with one hole for the next block
```

`+` joins code values in order. Constructing or joining code inserts nothing; a
function that builds code returns it. A code value contains at most one hole.
Text arguments are compile-time text: string literals or `meta::Text`
values.

A `#` statement inserts a code value:

```huc
#counter_decl();
```

`#` begins an insertion statement; it is not an expression operator. Its
operand is compiler code (section 1.9) and must have type `meta::Code`.
The statement is legal at module, type-body, function, and nested-block scope.
In HUC1, `#expression` without `;` may also be an entry of an attribute list,
where it inserts attributes (section 5.5).
It runs while the enclosing body or module is prepared, once per occurrence,
and is then erased. A `#` inside a runtime loop therefore inserts its code once,
into the loop body. Phase loops prepare their bodies once per iteration, so a
`#` inside a `for1` body inserts once per iteration.

A **generation site** is the position of a `#` or direct module action. An **insertion
point** is the destination of each part of its code. An **origin** records the
`#` site and the compiler call chain that built the code, for diagnostics. A
**module insertion anchor** is the top-level declaration or module item whose
completion releases queued module code. Keep the anchor separate from the
code's namespace. When `app` requests a specialization from `library`, the
module code that its preparation generates stands in the output of `app` and
keeps the `library` namespace. A `source_file()` or `source_line()` call in
inserted text reports its generation site (section 5.10).

Inserted code uses the namespace and lexical context of its `#` site. Local
code takes the place of the `#` statement and must be valid there:

- at module scope, complete module declarations;
- in a type body, complete members;
- in a function or nested block, statements and local declarations.

Names in inserted text follow the rules of the file that contains the `#`
site:

- The built-in qualifier `meta::` is available at every HUC1 insertion site
  (section 2.1). A source module path in inserted text is a canonical module
  name. Import aliases are not consulted, even at the `#` site, so a
  builder writes `library::output::record`, not `output::record`. The module
  must be visible at the `#` site (section 5.1). Locals, fields, methods
  and unqualified names follow the normal rules of the insertion site.
  Resolve labels within the prepared function (section 5.8.2).
- Inserted text may name only `pub` declarations of other files. A helper
  that a builder's returned code names must therefore be `pub`. A generic
  body, and a `#` in the builder's own file, are checked in that file and may
  use its private declarations.
- A declaration inserted by `#` belongs to the file of that `#`. It is
  private unless the inserted text includes `pub`.
- A `#` in a deferred body belongs to the file that wrote that body: the
  family's file for the primary, or the owning file that wrote a
  specialization (section 1.3). This holds even when its module output
  appears in the requesting file's output. Code returned by a builder and
  inserted by a caller belongs to the caller's `#`.
- Module code goes into the namespace of its action's site and follows the
  namespace rule of section 5.1: it cannot add ordinary declarations to
  another module's namespace. So a module action in a specialization
  that another file wrote in the family's namespace is a diagnostic. Put such
  helpers in that file's own namespace.

The original block wrapped by a code value with a hole is authored code and
keeps its file's aliases. `meta::expr` already renders module references
with canonical names.

**Module actions.** `meta::module(text)` and
`meta::module_before(text)` return `void`. They are allowed only directly
in program-mode preparation, normally in an `@` item. A user function executed
by the compiler always runs in evaluation mode, so a builder returns Text and
the preparation site performs the action. No action is silently suppressed.
`module` publishes after its top-level insertion anchor; `module_before`
processes output after the site's computation and makes it visible from that
point. Place its declarations before the anchor. Processing placed code
must generate no further module code while that processing is active.
A body queued by it may generate module code later.

A module action uses the function, structure or `impl` being prepared as
the anchor. An inline method body has an implicit `impl` immediately after
the structure or, for a queued method, at the end of the requesting file.
A queued function is its own anchor. A structure is the anchor for the
compile-time items in its body and in its generic `impl` blocks, which run
with it. An item that only requests a specialization never becomes its
anchor. Earlier items see neither the generated declarations nor the
body's changes to `let1` storage. Module-scope actions anchor at their own
item. Preserve the generating file, namespace and ownership.

Late ordinary names remain private to the preparation that generated them.
Late specializations and `impl` blocks apply prospectively, subject to the
existing late-specialization and late-generic-impl errors. Import/request
order can therefore affect generation and overload choices; earlier resolved
calls never change. The complete timing, visibility, late-state, and printing
rules are in [Declarations and Preparation §3.4](declarations-and-preparation.md#34-generated-code).

Local text is parsed before the following source is processed. If the code has
a hole, the `#` statement must be followed by a braced source block, which
fills the hole. The text before the hole, that block, and the text after the
hole must together parse as complete items at that position, so the block's
names, `break`, and `continue` have the proper context. A missing block is a
diagnostic. A hole stands where a statement could, never inside an expression;
no other unmatched braces or partial fragments are accepted.

The text after the hole follows ordinary control flow; it is not guaranteed
to execute if the block returns or otherwise jumps past it. Use values with
`drop` for cleanup that must run when leaving a generated scope normally or
through `return`, `break`, `continue` or an outgoing `goto`. Preserve the block
that fills the hole when resolving generated labels (section 5.8.2).

For example, a builder can wrap a caller's block in a loop without seeing that
block, assuming a `Vector` with `size()` and `data()`:

```huc
fn loop_forward<P: auto>(items: P, item: meta::Text, index: meta::Text)
        -> meta::Code {
    let source: meta::Text = meta::expr(items);
    let c: meta::Text = "__items_" + item;
    return meta::around(
        "{ let " + c + ": auto = " + source + "; "
            + "for (let mut " + index + ": usize = 0; "
            + index + " < " + c + "->size(); " + index + " += 1) { "
            + "let " + item + ": auto = " + c + "->data() + " + index + ";",
        "} }",
    );
}

fn draw_all(widgets: Vector<Widget>*) -> void {
    #loop_forward(widgets, "item", "index"); {
        if (item->hidden()) {
            continue;
        }
        item->draw(index);
    }
}
```

The generated loop keeps `item` and `index` local, so two such loops in one
block do not collide, and `continue` runs the generated updates. A richer
`for` header does not replace `around`: the builder also evaluates the container
expression once in an outer scope and introduces `item` inside each iteration
before the caller's block. Other builders can wrap a block in scoped resources
or multiple statements, not just a loop header; the scoped-lock example in
[Use Cases and Examples](use-cases-and-examples.md#74-a-generated-loop-around-an-original-block)
shows this distinction.
Names are not made unique automatically; the helper name here is derived from
the caller's binding name. `items` binds as an expression for this runtime
pointer without evaluating it; `meta::expr(items)` provides parenthesized text. Existing
specialization can choose another traversal for a different pointer type.
The text-based builder remains a valid lower-level alternative.

After an anchor completes, publish its queued `meta::module` output in
generation order before continuing with the next source item. Pending output
cannot satisfy a reference above that boundary. Write a forward declaration
or use `module_before` if the current declaration needs the helper. The printer
never invents source visibility merely because the helper will eventually exist.

### 3.3 Code owned by functions

A function that builds code returns it, and the caller's `#` decides where it
goes:

```huc
fn counter_decl<>() -> meta::Code {
    return meta::local("let mut generated_counter: i32 = 0;");
}

fn main() -> i32 {
    #counter_decl();
    generated_counter += 1;
    return generated_counter;
}
```

The declaration enters `main` because the `#` is in `main`. Calling
`counter_decl` inserts nothing, and builders compose as values, for example
`return counter_decl() + limit_decl();`. An imported builder works the same
way; its text is parsed in the context of the `#` site, under the name rules
of section 3.2.

A function can also insert code into its own body. The `#` then runs while that
body is prepared, whether the function is later executed at runtime or in a
compiler call:

```huc
fn answer<>() -> i32 {
    #meta::local("let result: i32 = 42;");
    return result;
}

fn use_answer() -> i32 {
    let folded: i32 = @answer(); // Private result; no result local in use_answer.
    let live: i32 = answer();   // Runtime definition contains its own result.
    return folded + live;
}
```

`@answer()` evaluates privately and inserts nothing into `use_answer`. Local
code inserted into a body must not be skipped when that body is evaluated;
doing so could change the computed result.

To compute a value and generate code together, return both, keep them in
compiler storage, and insert the code separately. Here `helper_name` and
`helper_source` stand for ordinary functions that build text:

```huc
struct Helper<> {
    let name: meta::Text;
    let code: meta::Text;

    fn init(&mut self, name: meta::Text, code: meta::Text) : name = name, code = code {
    }
}

fn make_helper<T: auto>() -> Helper<> {
    let name: meta::Text = helper_name<T>();
    return Helper<>(name, helper_source<T>(name));
}

let1 helper: Helper<> = @make_helper<Packet>();
@meta::module(helper.code);

fn helper_label() -> c8* {
    return helper.name; // printed as a string literal
}
```

`make_helper` runs once. `@meta::module(helper.code);` inserts its declarations after that
item, and `helper_label` receives a copy of the name. Keep values that later
compile-time code needs in `let1`: compile-time code cannot read runtime
storage, even when a compile-time value initialized it. Code values never enter
runtime storage. Inserting the same code twice inserts it twice: identical
module declarations are shared as described below, and a duplicated local
declaration is an ordinary error.

A definition that is both emitted and evaluated has separate preparations, and
each runs its `@` evaluations and `#` insertions. As with macros, a builder that
reads or changes mutable `let1` state can therefore return different code each
time. A builder whose result depends only on its arguments and on
`meta::emitting()` gives predictable results.

For each translation unit, publish the program-mode output of one ordinary
function definition or concrete generic `fn` specialization once. Repeated runtime
uses reuse that definition and its ordered module output. An evaluation-mode
preparation does not consume this opportunity; later program-mode demand must
still produce the required output.

This rule does not discard a second `#` in one preparation, later phase-loop
iterations, different specializations, or separate `#` statements. All keep
their normal order. Code inserted into a retained type or at a module item
likewise belongs to that item's preparation, not to a process-global "already
emitted" flag.

A generated module-scope declaration whose tokens are identical to those of a
generated declaration already inserted in the same namespace in this
translation unit is not inserted again when its lexical naming context also
matches. Both requests share the existing declaration, and its origins record
both. Whitespace and comments do not affect the comparison. Identical text at
module scope is compared within the same canonical namespace and resolved
lexical naming context, not across different import aliases. Sharing must not
change a lookup. Any other duplicate remains an ordinary duplicate-declaration
error, reported with both origins.

**A generated `let1` is never shared.** Its initializer runs in the compiler
and may change compiler state, so sharing would hide whether it ran once or
twice. A second generated module-level `let1` with the same name is a
duplicate-declaration error, also when its tokens are identical:

```huc
fn ticket_decl<>() -> meta::Text {
    return "let1 ticket: i32 = next_ticket();";
}

@meta::module(ticket_decl());
@meta::module(ticket_decl());   // error: `ticket` is declared twice
```

`next_ticket` runs once, for the first declaration. The error names both
origins. A program that wants one such binding declares it once in its
source, and the generated code names it.

Sharing must not change a reported position either. A `source_file()` or
`source_line()` value that is read through a shared declaration must be the
same for all its origins (section 5.10).

### 3.4 Parsing, diagnostics, and source locations

Inserted text is HUC1 source valid in the insertion context. It may contain
families, `impl`, `specialize`, phase control, `let1`, `@`, and `#`. Imports
still belong only to the file's initial import block; generation cannot add
a late import or a foreign `module` section. Process selected items in order;
deferred bodies remain deferred. Resource limits stop recursive generation.
The original block in `around` and generated text are checked together.

Ordinary names require prior declarations. Resolve labels over the
complete prepared block, including labels inserted after their first
use (section 5.8.2). A compiler call also needs a checked body;
pending module output cannot satisfy it. Reject conflicting late insertions
instead of replaying earlier preparation. The printer records resolved call
targets and emits distinct names for overloads, so changed printed positions
cannot trigger different overload choices. HUC0 has no ordinary overloads. It
selects each init again. Only an unused init can be missing there, so the
choice stays the same ([Printing](declarations-and-preparation.md#printing)).

HUC0 independently parses and validates the final emitted program. HUC1 and
HUC0 should share syntax and semantic-checking rules, not trust an unchecked
private object format. The printable HUC0 boundary remains unchanged.

Original and generated text occupy separate immutable source buffers. A source
location identifies its buffer and offset; inserting output does not renumber
earlier original locations. Imported files also retain their own buffers;
record their import chains and the active namespace separately from physical
locations. A syntax node may span generated code and an
original block, so its source information must allow multiple spans. The final
HUC0 output map connects printed ranges to their source origins.

A position in a generated buffer helps no reader. So `source_file()` and
`source_line()` in generated text report the generation site, not a place in
that buffer (section 5.10).

Diagnostics should retain:

1. the offending original or generated span;
2. the `#` site and module insertion anchor;
3. the compiler call chain that built the code, and the specialization chain;
4. the generated HUC0 location, when an output file exists.

Errors in an untouched user block point primarily to that block. Errors in
generated text show the generated span and its origin chain. No automatic name
isolation or fresh-name API is introduced: generated identifiers use ordinary
lookup and can still collide. Code builders must form valid identifiers and
escape literals correctly.

Use the same origins for warnings. The [diagnostic reference](diagnostics.md)
gives the messages and examples. Attach the
[note-insertion](diagnostics.md#note-insertion) and
[note-specialization](diagnostics.md#note-specialization) locations
when available. Keep errors in a selected body distinct from unchecked
operations reached only during execution (section 5.8). For a queued body,
trace the first request for each body from the failing operation outward.
A mandatory method's trace leads to the first runtime use needing the
structure's definition. For a compiler call show the actual failing
invocation, even when earlier calls succeeded.

### 3.5 Facilities not added by text generation

HUC does not define `quote`, structural syntax values, a first-class expression
handle, `meta::fresh`, splicing, `emit`, `gen`, `gen_global`, `gen_up`,
`gen_module`, `gen_huc0_module`, or a public `parse_huc` operation. Parsing
inserted HUC1 is compiler behavior, not a new user-callable parsing API.
Phase control prepares selected ordinary HUC syntax; text becomes code
through local `meta::Code` values inserted with `#` or explicit module
actions in program-mode preparation. The bootstrap constructors
take compile-time text; accepting ordinary string values there is a planned
relaxation. Expression parameters and `meta::expr` supply typed dispatch and
text extraction under section 1.7.1, not hygienic AST splicing. General operator
overloading remains separate. Generated loops use the ordinary `for` rules in
HUC0 specification section 7.3; text generation adds no special loop syntax.

### 3.6 Explicit compile-time errors

`meta::error(message)` reports the supplied text
([err-user](diagnostics.md#err-user)) and fails the current translation
when execution reaches it. It accepts exactly one
compile-time text argument, using the same text forms as the code constructors
in section 3.2. Its result type is `never` (HUC0 specification section 7.1).
Control does not continue past a reached call. This compiler operation
has no runtime definition.

Use it inside `if1` to reject an invalid generic request without a condition
on the declaration header:

```huc
fn bounded_count<Count: usize>() -> usize {
    if1 (Count > 64) {
        @meta::error("bounded_count requires Count <= 64");
    }
    return Count;
}
```

This check runs when the selected body is prepared, in either generation mode.
An unselected phase branch or an unrequested deferred body does not execute
the operation. Code already executing in the compiler can call
`meta::error(message)` directly, including with a message computed from
its ordinary parameters. An untaken ordinary branch in such execution does
not report the error. It does not provide a runtime failure operation.

Report the supplied message at the operation's source location, with the
request site and compiler call/specialization chain. Failing a selected
specialization does not try another candidate. No HUC0 program is successfully
produced for a translation that reaches this operation.

**Sharing a check with runtime code.** Suppose the program has declared
[a reporting function](../huc0/huc0-specification.md#71-runtime-functions)
`fn panic(message: c8*) -> never`. The same check can use that function
in the emitted program and report a translation error during evaluation.

```huc
fn checked_count(n: i32) -> i32 {
    if (n < 0) {
        if1 (meta::emitting()) {
            panic("negative count");
        } else {
            meta::error("negative count");
        }
    }
    return n;
}
```

The [mode query](#31-program-mode-and-evaluation-mode) selects the
operation while preparing the body. The ordinary `if` decides whether
it runs. Thus `@checked_count(7)` yields 7 and `@checked_count(-1)`
reports `negative count` with [err-user](diagnostics.md#err-user).
Writing `@meta::error` here would run the check during preparation,
before the ordinary `if` could guard it.

## 4. Compile-time execution model

The language specifies observable results, not a particular evaluator. A
conforming implementation may interpret typed HUC IR, compile it to a sandboxed
VM, or use another equivalent technique.

Code that runs in the compiler follows HUC's semantics for the selected target.
Ordinary value operations compute what they would at run time, or evaluation
fails with a diagnostic. A function that reads compiler state or branches on
generation mode or parameter-binding metadata, directly or through a callee, can
deliberately choose different behavior. The compiler does not prove the branches
equivalent. No marker is needed: any function whose HUC body is available may
run in the compiler, and eligibility is checked along the path that actually
executes (section 4.1). C++ instead requires `constexpr` on such functions.

Compile-time values have HUC value semantics. Raw addresses into the compiler
process are not materializable and must not be used as stable declaration or
type identities.

Deferred `fn` definitions can compute values, including `meta::Code`
values, under the call rules in section 1.7, section 1.9. Code executing in a
compiler call can also use compiler-only values, call compiler APIs directly,
and assign `let1 mut` storage (section 1.8). Compiler-only fields, parameters,
and results are permitted for these calls but not for runtime requests.

These operations never run in the compiler:

- reading or writing runtime storage, which does not exist yet;
- calling foreign or native code, including any declaration without an
  available HUC body;
- reading untracked external state, such as files, environment variables,
  clocks, randomness, processes, or networks;
- observing the numeric address of a compile-time object, by converting a
  pointer to an integer or by ordering pointers into different objects;
- reading a position in the staged file with `staged_file()` or
  `staged_line()`: it is a constant when HUC0 is lowered, but HUC1 cannot know
  it (section 5.10);
- undefined behavior, which is a diagnostic instead (section 4.1).

These limits apply to deferred and ordinary code alike; an unsupported
operation cannot be hidden inside a deferred wrapper. Explicit compiler APIs
have only their separately specified capabilities. Future tracked compiler APIs
may read declared inputs, such as files, but do not make arbitrary runtime APIs
evaluable.

### 4.1 Ordinary functions in compiler execution

The evaluator may call an ordinary `fn` whose HUC definition is available.
Arguments bind as compiler values or unevaluated expressions under section 1.7.1. An expression
binding does not permit reading the runtime value merely
because its type is supported; use the binding query and text operations or
forward it unchanged. Within code that executes in
the compiler, use normal call syntax. From otherwise runtime source,
`@` requests complete evaluation under the same rules. No new function marker
or alternative declaration is required.

The evaluator supports the runtime language, including:

- `bool`, every integer type, `c8`, closed enums, `f32` and `f64`,
  with `void` results;
- [native unions](#584-native-unions) with member lifetimes and
  written parts tracked in compiler storage;
- structures, Basic and Advanced: construction with `init`, fields, methods,
  `copy`, destructive relocation, `drop`, the `drop` statement, `[noinit]`,
  `[result]`, assignments to `.[active]`, and the checked-use rules of
  HUC0 specification section 6.12. A `[norelocate]` value keeps a
  stable logical identity, not a host address;
- raw pointers to compile-time objects: `&`, `*`, `->`, `null`, equality, and
  arithmetic and ordering within one object or allocation;
- function values: naming, storing, comparing, and calling through a plain
  or a `[virtual]` value (section 5.12.4);
- arrays, byte-array backing storage, `init_at`, `drop_at`, `take`,
  and extraction through writable pointers, fields, and elements
  (HUC0 specification section 6.4, HUC0 specification section 6.6.1, HUC0 specification section
  6.7);
- compile-time allocation (section 4.3);
- string literals, as read-only compile-time data;
- immutable constants with compiler-known values, without accessing runtime
  storage;
- local mutation where `mut` permits it, ordinary control flow including
  switches and jumps (section 5.8), and recursion.

Integer arithmetic uses HUC's target widths, and unsigned arithmetic wraps.
Integer narrowing keeps the low bits, exactly as at runtime.
Floating-point arithmetic is IEEE 754 binary32 or binary64, rounding each
operation to nearest, ties to even, with no fused or reassociated operations
(HUC0 specification section 5.2). `size_of`, `align_of` and `offset_of`
use the selected target layout.
[`bit_as`](#583-bit-reinterpretation-and-field-offsets) uses the
target's representation and byte order.

When binary `+`, `-`, `*`, `/` or a conversion between `f32` and `f64`
produces a NaN during compiler execution, use the quiet NaN with
a clear sign bit and zero payload. Its bits are `0x7fc00000` for `f32`
and `0x7ff8000000000000` for `f64`. This keeps printed values and
specialization keys independent of the host for a given target
(section 1.11). At runtime the same operation may give a different
NaN (HUC0 specification section 5.2).

Copies, `bit_as`, unary `+` and a floating cast to the same type
preserve every bit. Unary `-` flips only the sign bit. Apply these
rules to the value each operation receives, including a NaN from
an earlier arithmetic operation.

```huc
let1 x: f32 = bit_as<f32>(0x7fc12345u32);
let1 negated: u32 = bit_as<u32>(-x);                // 0xffc12345
let1 sum: u32 = bit_as<u32>(x + 1.0f32);            // 0x7fc00000
let1 negated_sum: u32 = bit_as<u32>(-(x + 1.0f32)); // 0xffc00000
```

Round each floating literal directly to its suffixed or inferred type
before any widening (HUC0 specification sections 3.2 and 5.2.1).
Preserve subnormals and rounded zeros. For example, `1e-50f32` widened
to `f64` is still zero, while `1e-50f64` is nonzero. A literal that
would round to infinity is a type-checking error
([err-literal-range](../huc0/diagnostics.md#err-literal-range)).

The evaluator checks every executed operation. Each of these is a compile-time
diagnostic with the evaluation call stack, never host undefined behavior:

- signed overflow, integer division by zero, and invalid shifts. A quotient
  that does not fit is an overflow for `%` too, as in `-128i8 % -1i8`;
- a [floating-to-integer conversion](../huc0/huc0-specification.md#55-casts)
  of a nonfinite operand or one whose value after truncation toward
  zero is outside the destination range;
- an executed `enum_as` with an unnamed representation or a read of
  an invalid closed enum value (section 5.8.1);
- access through a null, dangling, or past-the-end pointer, or an operation
  requiring a live value in a slot whose value was relocated, extracted,
  destroyed, or never built. A plain scalar store through a valid pointer
  can initialize writable storage (HUC0 specification section 4.9.8);
- pointer arithmetic beyond one past the end of its object or allocation;
- reading an unwritten scalar, including data that `[noinit]` left
  unwritten, or reinterpreting any unwritten bits with `bit_as`.
  Whole-aggregate representation copies can carry unwritten
  bytes, but a value that holds a HUC structure that was not built is a
  diagnostic in each whole-value operation: the ordinary copy of a Basic
  value, a `copy` expression, and a relocation
  (HUC0 specification section 4.9.8);
- destroying an inactive Advanced slot. Construction may replace a value
  without cleanup, but leaked resources still follow section 4.3;
- relocating an enclosing object that carries a live `[norelocate]` payload;
- `drop` on an Advanced place whose lifetime ended or that still has an
  inactive part. Restoring an ordinary field permits cleanup. Rebuilding only a
  virtual base does not restore the derived object (section 5.11,
  HUC0 specification section 7.6).
- a read or cleanup that reaches a missing value after its automatic
  state was set to Active. Flag writes affect only cleanup state
  (HUC0 specification section 7.7).
- handing over an incomplete value, using a pre-handover pointer to access a
  handed-over value, or accessing a relocatable non-scalar result's reserved
  storage independently (including building there with `init_at`);
- a marked local with no live value at return, or a non-relocatable result
  left without a live value when the call finishes
  (HUC0 specification section 7.8);
- deallocation errors and leaks (section 4.3);
- calling a null function value, and calling a function through a type that
  differs from its own type in more than pointers
  (HUC0 specification section 4.11.12);
- an executed Advanced `take` whose source overlaps its destination, or
  whose source was invalidated by the cleanup of the old destination
  (HUC0 specification section 6.6.1);
- an executed operation that would cause a
  [fatal runtime error](../huc0/huc0-specification.md#65-destruction-order).
  Report [err-eval-panic](diagnostics.md#err-eval-panic) at that expression
  with the evaluation trace. Stop the evaluation without terminating the
  compiler process.

**Ordinary calls.** A function named `panic` follows ordinary lookup and
evaluation rules. For example, the following initializer yields 7.

```huc
fn panic() -> i32 { return 7; }
let answer: i32 = @panic();
```

If a different definition calls a foreign function on the executed path,
that call gets [err-eval-body](diagnostics.md#err-eval-body). The name
`panic` cannot intercept a fatal runtime error.

**End pointers.** For an addressable array of length `N`, evaluate
`&a[i]` by selecting the array and then evaluating the index, once each.
At `i == N` form the end pointer, including for a computed index. Keep
the bounds of this array, including a single row of a nested array.
Report an index outside `0..N` for direct address formation, or outside
`0..N-1` for an element, and any read or write through the end pointer
([err-eval-bounds](diagnostics.md#err-eval-bounds),
HUC0 specification section 4.7.4).

**Direct-result `take`.** The evaluator uses the result slot and the order
of HUC0 specification section 6.6.1. For an Advanced `dst = take src`, it
drops the old destination if active, evaluates the source place, relocates
directly into the destination slot, and constructs the default at the
source address. A valid write to the source by the old destination's
destructor is therefore visible. `init_at` uses the same boundary without
dropping an old value. Only marked `old` operands run before its pointer
is evaluated. A Basic `take` remains a read. An untaken branch does not execute
the operation, and merely preparing a runtime `take` does not require a
proof that its operands are distinct.

**Manual initialization.** Evaluate `old` operands and the pointer
once. For scalar destinations and plain Basic copies the old lifetime
ends after the value has been read, before the store. For all other
initializers it ends before the in-place build, including a Basic
constructor. Apply HUC0 specification section 6.7.1 to each concrete
specialization, both during evaluation and in emitted code.

**Assignment order and `old`.** The evaluator runs an Advanced assignment
as HUC0 specification section 6.3 gives it: the destination, the cleanup of
the old value, and then the right side, built in the destination. It runs
the `old` operands of a full expression first, in the order in which they
are written (HUC0 specification section 5.1). A part of a new value is live
as soon as it is built, and a field of a fieldwise init is live as soon as
its argument is bound. A right side that reads the old value of its
destination with no `old` meets a slot that holds no live value. The
evaluator also checks accesses through aliases on the executed path
when the static check could not establish the identity of the slot.

In `dst = as<Base>(source);` for an Advanced destination, destroy the old
`dst` if active before evaluating the conversion and cleaning up the
derived parts. In `dst = (old as<Base>(source));` evaluate the conversion
before selecting `dst`. The same order applies to nested conversions.

A move from a direct Advanced field cancels that field's cleanup.
A move through a pointer or index leaves cleanup due. An empty slot
reached at destruction gives [err-eval-empty-drop](diagnostics.md#err-eval-empty-drop).
Both `drop` and `drop_at` leave Basic values live. Evaluate the pointer
operand of `drop_at` once, even for Basic values.

**Call boundaries and marked locals.** The evaluator uses distinct logical
objects for a fresh relocatable argument and its parameter, and for a
relocatable result and its destination. The argument handover occurs at
call entry, after all arguments have been bound. The result handover occurs
at return. Expression bindings have no value to hand over (section 1.7.1).
Returning a marked relocatable local ends it before the remaining cleanups.
At handover the evaluator preserves unwritten scalar data, but
reports a missing HUC
subobject, or a live non-relocatable object in an Advanced owner's inline
bytes. It reports access through a pointer derived from the value before
handover. A pointer to a separate allocation can still be used while that
allocation lives.

For a call returning a relocatable non-scalar, the destination is reserved
until the call finishes. Before return, access through the result or a pointer
derived from it follows the ordinary lifetime rules. The evaluator reports
access through an independent path. During the remaining cleanup nobody may
access the result. A Basic assignment uses a separate RHS result, and a
scalar result reserves no storage.

A marked local of any type must be Active at `return name;` and must actually
hold a live value. A marked non-relocatable local shares the caller's
destination. Cleanup may change it, and the evaluator checks that a live
result is still present when cleanup finishes.

Taking or comparing addresses does not access storage. The evaluator's
separate-object comparison for relocatable values is fixed across hosts and
targets. Native code may give another permitted answer. Only the path actually
executed is checked; the evaluator does not try the other placement. Target
layout queries still use the selected target.

An ordinary function cannot name `let1 mut` storage, which has no run-time
equivalent. It may still change compile-time objects through pointers it
receives, including a borrowed receiver (section 1.8). Actual `u8` and `c8` objects, such
as string literal bytes or `Vector<u8>` elements, are accessed like any other
values. Viewing an object of another type as bytes through `u8*` or `c8*` is
deferred; it needs a byte-level model of target representation. Constructing
and accessing typed payloads inside byte-array storage is supported: the
evaluator tracks target offsets, live payloads, and written bytes without
exposing another type's raw representation. Check the remaining space
and target alignment at each executed `init_at`, Advanced `drop_at`,
scalar load and scalar store. A dynamic offset can fail even when no static
[warn-byte-slot](../huc0/diagnostics.md#warn-byte-slot) was possible.

Eligibility is checked along the executed path, following the call chain into
ordinary and concrete generic callees. An unsupported operation in an untaken
ordinary branch does not prevent evaluation. That branch must still be valid
HUC and undergo normal parsing and type checking; it does not receive the
opaque-body exemption of an unselected `if1`. Reaching an unsupported
operation or exceeding an evaluator resource limit is a diagnostic with the
call stack. There is no fallback to a runtime call.

For example:

```huc
fn count_digits(mut value: u32) -> u32 {
    let mut count: u32 = 1;
    while (value >= 10) {
        value /= 10;
        count += 1;
    }
    return count;
}

fn field_width<>(value: u32) -> u32 {
    return count_digits(value);
}

let1 width: u32 = @field_width(12345); // 5
```

Structures and methods work the same way:

```huc
struct Span {
    let first: i32;
    let last: i32;

    fn init(&mut self, first: i32, last: i32) : first = first, last = last {
    }

    fn length(&self) -> i32 {
        return self.last - self.first;
    }
}

let1 span_length: i32 = Span(3, 10).length(); // 7
```

The evaluator uses the function's prepared, checked evaluation-mode body.
Calling it from compiler code never inserts code at the caller. Local code
inserted into the body with `#` is parsed and checked before that body
executes, and these rules apply to it too. Compile-time operations that run
while it is prepared may still use compiler text and other compiler-only
facilities. A module action in evaluation mode is an error (section 3.2);
use an emitting guard when a definition also supports compiler calls.

### 4.2 Repeated compiler calls

Every compiler call behaves as if its callee's body were freshly prepared in
evaluation mode and then executed with that call's arguments. Repeated calls
with identical arguments still run, including their preparation-time
operations, permitted changes to compiler state, and `meta::error` checks.
This applies to ordinary functions, deferred helpers, and code builders.
Compiler intrinsics execute their specified operation directly in the active
context.

An implementation may reuse work, such as a parsed body, only where no program
can observe the difference.

Preparation still cannot read ordinary arguments (section 1.7). The current
compiler storage and published declarations supply the inputs visible to each
new preparation. Explicit `let1` storage can retain a computed value; that is a
programmer-written variable, not automatic result reuse. It may also own
compile-time allocations (section 4.3). Instruction, call-depth, and memory
limits apply across preparation and execution of the complete nested call
chain, including recursive calls.

For example, these identical calls both execute:

```huc
let1 mut next: usize = 0;

fn next_id<>() -> usize {
    next += 1;
    return next;
}

let1 first: usize = @next_id();  // 1
let1 second: usize = @next_id(); // 2
let1 saved: usize = first;      // 1; reads stored data without calling next_id
```

The compiler still records declarations, canonical types, in-progress requests,
and completed program definitions. Those records establish identity, detect
recursion, and ensure once-only program preparation and publication. They do
not allow it to skip compiler calls or their effects. A translation's results
never depend on an earlier build.

Evaluating an ordinary function does not suppress its HUC0 definition. A
generic `fn` specialization used only at compile time need not emit a runtime
definition; a retained runtime reference requires program-mode preparation and
its module output even if evaluation mode has already completed the same
specialization. section 1.7 defines these emission rules independently of
compiler-call execution.

### 4.3 Compile-time allocation

Two compiler operations allocate memory while code runs in the compiler:

```huc
meta::allocate<T>(count)          // mut T* to count inactive slots
meta::deallocate<T>(slots, count) // releases them
```

`allocate` returns a pointer to `count` suitably aligned inactive slots for
`T` on the compiler heap; `count` may be zero. Values enter and leave the
slots through `init_at`, `drop_at`, and
extraction (HUC0 specification section 6.7), and pointer arithmetic stays within the allocation.
`meta::deallocate` requires the original block, pointer, element type
and count. Reject a live Advanced value anywhere in the allocation,
including a union or byte-buffer payload
([err-eval-live-slot](diagnostics.md#err-eval-live-slot)).
Clearing an active flag does not end a lifetime. Release runs no
destructors and ends any remaining Basic lifetimes. Allocated memory
counts toward the evaluator's memory limit.

Both operations exist only in compiler execution. A runtime request that
retains a call to either is rejected, so a library allocator selects them with
the mode query, and the same container works in both phases:

```huc
extern "C" {
    #include <stdlib.h>
}

fn allocate_slots<T: auto>(count: usize) -> mut T* {
    if1 (meta::emitting()) {
        // Overflow checking of count * size_of<T>() is omitted here.
        return ptr_as<mut T*>(c::malloc(count * size_of<T>()));
    } else {
        return meta::allocate<T>(count);
    }
}
```

Deallocation follows the same pattern. An allocation lives until it is
deallocated, not until the compiler call that made it returns. A value in
`let1` storage can own allocations, so data such as a `Vector` built in one
compiler call remains available to later calls in that `let1`'s scope
(section 1.8). C++ instead requires memory allocated during constant
evaluation to be freed before that evaluation ends.

When a top-level compile-time evaluation finishes, such as an `@` or `#`
operand, a phase clause, or a `let1` initializer, every live allocation must
be reachable from `let1` storage. An unreachable allocation is reported as a
leak. At the end of the translation unit, after module-level `let1` values are
destroyed, no allocation may remain.

Pointers into compile-time allocations never become runtime values
(section 1.9). To use such data at run time, generate code from it with `#`.

## 5. Staging additions to the runtime language

The [HUC0 specification](../huc0/huc0-specification.md) defines runtime semantics.
This section defines syntax and preparation rules that HUC1 adds, including
features that must disappear before HUC0 is printed.

### 5.1 Source, keywords, and imports

A `.huc1` file may import only `.huc1` files. HUC0 imports only HUC0.
For `app.io`, `import`, `import1` and `pub import` search all configured
roots for `app/io.huc1`. A HUC0 file in an earlier root does not hide
a HUC1 module. Resolve equivalent paths to one provider.

| Available sources | Result |
|---|---|
| Neither file | [err-module-not-found](../huc0/diagnostics.md#err-module-not-found) |
| Only `app/io.huc0` | [err-huc0-import](diagnostics.md#err-huc0-import) with both paths |
| One `app/io.huc1` with or without a HUC0 file | Use the HUC1 file |
| Distinct HUC1 providers | [err-module-identity](../huc0/diagnostics.md#err-module-identity) |

Moving a module to HUC1 requires HUC1 versions of its imports. In HUC1
code `#` means insertion.

The HUC0 keywords `union`, `enum`, `switch`, `case`, `label` and
`goto` are reserved in HUC1 too. `default` remains an identifier. Use `enum_as`
with the same type and value operands as in HUC0 specification section 5.5.
The [intrinsics](../huc0/huc0-specification.md#34-core-intrinsic-names)
`bit_as`, `size_of`, `align_of` and `offset_of` take a type in
angle brackets. The type may depend on the current specialization.

The root and imports form one translation unit. Each source is processed once,
with its own lexical environment and isolated compiler state. An import merges
the dependency's completed state into the importer; later values win without
changing a dependency or sibling's saved state (section 1.8.1).

HUC1 keeps strict namespace ownership even for its root: a `module` section may
reopen only the file's own namespace. Another module's specialization or its
`impl` uses `specialize module.name` (section 1.3). HUC0's more permissive
root-file rule does not change this source check.

Ordinary `import` gives runtime and compiler-only access. `import1` gives
compiler-only access without a runtime dependency. There is no `pub import1`.
All forms share one file-wide duplicate-import check. Families and `let1` follow
ordinary `pub` visibility. A specialization has no `pub` of its own. A private
caller-defined type may be passed to a generic: the generic uses the supplied
type identity, not permission to spell its name.

**The built-in namespace.** HUC1 reserves `meta` as the namespace name of
the [compiler interface](#21-bootstrap-boundary). In a HUC1 file the
qualifier `meta::` always means this interface. The word remains an
identifier. A local variable named `meta` can coexist with the qualifier.

| Source in a HUC1 translation | Result |
|---|---|
| `module meta;`, or a module name that starts with `meta.` | [err-reserved-name](../huc0/diagnostics.md#err-reserved-name) |
| A top-level declaration named `meta`, such as `struct meta` | [err-reserved-name](../huc0/diagnostics.md#err-reserved-name) |
| `import meta;`, `import1 meta;` or `pub import meta;`, with any alias | [err-builtin-import](diagnostics.md#err-builtin-import) |
| `import app.meta;` or `import app.tools as meta;` | [err-import-alias](../huc0/diagnostics.md#err-import-alias) |
| `import app.meta as tools;` | The user module is available as `tools::` |

Apply the alias rule to every import form. An alias of `_` binds no
name.

The rules apply in every file of a HUC1 translation. Generated code uses
full module names, so `meta.tools` would conflict with `meta::tools`.
Standalone HUC0 does not reserve `meta`.

`if1`, `for1`, `while1`, `let1`, and `import1` are indivisible keywords. The
suffix means compiler control flow, storage, or access, not genericity.
Use `fn` for functions, `struct` for structures, `union` for native
unions and `enum` for closed enums. An angle header on a function
or structure declares a family,
including empty `<>`. Forms such as `fn0`, `fn1`, `fn2`, `struct1`,
`struct2`, `let2`, `if2`, and `import2` in those grammatical positions receive
an unsupported-phase diagnostic. There are no compatibility aliases or `var`.
`in` remains an identifier; `for1`, like `for`, has a three-part header.

`mut?` is one token, like `let1` (section 5.13). No whitespace may stand
inside it: `mut ? T*` is an error, and the message says to write `mut?`.
After `::`, `.`, or `->`, a keyword is read as a name, so the word there is
the name `mut` and no `mut?` token is formed: `c::mut?1:0` means
`c::mut ? 1 : 0`. `type_of` is a reserved name, like `size_of`
(section 5.14).

Phase binder, pattern, and request lists allow one trailing comma, as ordinary
argument lists do. An empty list has no comma. `@` has unary precedence;
family requests have postfix precedence. Neither language has `++` or `--`;
use compound assignment. Both use leading-zero octal: `0100` is 64 and `089`
is invalid.

Residual code is the runtime code left after compile-time work. Residualization
produces it; materialization writes a compiler-known value as runtime syntax.
Generated text is parsed and checked where inserted. Printed HUC0 is
checked independently before LLVM lowering. Arbitrary compile-time programs
are not promised to terminate.

### 5.2 Inference, arrays, and concrete output

A local, a `let1` or a global may use `: auto` if it has an initializer. It
deduces one type, not a reference or expression category. `auto` may also
stand for a part of the type (section 5.2.1). Fields, runtime parameters and
results need explicit types; generic parameters have their own rules. An
omitted `: Type` and destructuring declarations are not shorthand forms.

```huc
let number: auto = 5;                 // i32
let bytes: auto = [1u8, 2, 3];         // u8[3]
let grid: auto = [[1, 2], [3, 4]];     // i32[2][2]
```

The printer spells the exact concrete type of every inferred declaration. A
type that came from `usize` prints as the fixed-width type of the target. A
foreign type with no HUC spelling requires a C typedef, rather than leaving
`auto` in the output. See [C staging](c-integration-staging.md).

Array counts may be any compile-time `usize` expression. They must be positive,
and the layout must fit the target. Every printed count is a literal. A library
needing zero capacity must select a form without an array field. Array literals
support inference, generic deduction (such as `T[N]`), overload matching, and
contextual `?:` arms. Numeric defaulting applies when inference or generic
deduction supplies no destination.

Integer attribute arguments may be any compiler expression of integer type;
they are range-checked before printing as literals. Option arguments such as
`gpu_kernel` are fixed option names, not variable lookup. Generate an attribute
with `#` to choose an option. `let1`, `import1`, `if1`, `for1`, and `while1`
take no attribute lists. A generic `let` header has neither a list nor binding
`mut`; its inner ordinary declaration supplies them.

#### 5.2.1 `auto` inside the type of a `let`

In the type of a local, a `let1` or a global that has an initializer, `auto`
may stand for a part of the type. Each `auto` is deduced from the
initializer. The examples use locals.

```huc
let view: auto* = &robot;            // Robot*, also when robot is writable
let writer: mut auto* = &robot;      // mut Robot*; an error if robot is fixed
let bytes: u8[auto] = [1, 2, 3];     // u8[3]
let pair: auto[2] = [first, second]; // the count is checked
let items: Vector<auto> = load();    // must be a Vector of something
```

**The local is deduced the way a parameter is.** A local with `auto` in its
type acts like a parameter of a function with one unnamed binder for each
`auto`. The initializer is the argument. So `let view: auto* = &robot;`
deduces as `fn f<T: auto>(view: T*)` does for `f(&robot)`.

No second set of rules is needed: it is the deduction of
section 1.2. That gives these results:

- **A permission may be dropped, never added.** `auto*` accepts a writable
  pointer and gives a read-only one. `mut auto*` rejects a read-only pointer.
- **Nothing is converted up.** With `Circle` derived from `Shape`,
  `let shape: auto* = &circle;` is a `Circle*`
  (section 5.11). A base pointer still needs its type
  written.
- **The known parts give literals a destination.** In `u8[auto]`, the
  elements are `u8`, as for a parameter of type `u8[N]`. In `auto[3]`,
  the elements are typed as in any array literal: `[1u8, 2, 3]` gives
  `u8[3]`, because a typed element supplies the type. Literals take their
  default type only when no element supplies one.
- **`auto` never chooses an overload.** It matches a type that the
  initializer already has. An overloaded function name has none until a
  full function type is expected (section 5.12.2). So
  `let f: fn(i32) -> auto = overloaded_name;` is an error, and writing the
  result type resolves it.
- **A mismatch is a compile-time error.** `let items: Vector<auto> = 5;`
  names the expected form and the type found.

Plain `let name: auto = value;` is the same rule with the whole type as the
one unnamed binder. Its meaning does not change.

A `let1`, also at module level, and a global follow the same rules, for
plain `auto` and for `auto` as a part of the type:

```huc
pub let max_commands: auto = 64usize;      // u64 with 64-bit pointers

let commands: Command[auto] = [            // Command[2]
    Command("help", show_help),
    Command("quit", quit),
];
```

**Deduction never makes a declaration legal.** A declaration with `auto` is
accepted only if it would be accepted with the deduced type written out.
`Command[auto]` is short for `Command[2]`. It is never a way around a rule
for storage or layout. The rules for a global are in
HUC0 specification section 2.2.2.

What stays out:

- **A `let` with no initializer.** There is nothing to deduce from.
- **A field,** also one with a default. The layout needs the type of every
  field before the defaults are checked, and it must not depend on a value.
  Write `Text[3]`, not `Text[auto]`
  ([err-auto-field](diagnostics.md#err-auto-field)).
- **A parameter and a result.** They have no initializer. They keep written
  types. `fn f<T: auto>(value: T)` already deduces a parameter's type and
  gives it a name. A written result lets a caller see the type without
  reading the body, and allows a call before the body is prepared.
- **A family name.** `auto<i32>` is an error.

`auto` may stand as a type, as an argument of a family, or as an array
count. Each `auto` is separate. Two of them may deduce different types.
Code that needs two parts to be equal names a binder in a generic function.

**The cost.** A reader may have to look at the initializer to know the type
of a `pub` global. With `Text[auto]` that is a small step. With plain `auto`
it is a larger one, and the author chooses it.

The printer writes the full type:
`let view: Robot* = &robot;`. A global is printed with its full type too, so
HUC0 still has no `auto` and every count is a literal.

**Left out.** Three related forms are not provided:

- **Deducing a structure's arguments from its constructor call**, as in
  `Vector(1, 2)`. It needs a rule to pick among `init` overloads before
  the type is known. `let v: Vector<auto> = make();` covers the common
  case.
- **A named binder in a local's type.** `type_of` names any part afterward
  (section 5.14).
- **`mut` on a value type.** It would make two types of every type, and
  deduction would need rules to strip it.

### 5.3 Layout and property queries

These queries take one complete runtime object type and no value
arguments. Only `offset_of` takes a field path. None can be overloaded
or used as a function value. `type_of`, which takes an
expression and gives a type, is in section 5.14. `void`, `never`, phase-only
types, and types with recursive inline layout are invalid operands.

| Query | Result |
|---|---|
| `size_of<T>()` | Target representation size, as `usize` |
| `align_of<T>()` | Target alignment, as `usize` |
| `offset_of<T>(.field)` | Byte offset of an inline field from the start of `T`, as `usize` (section 5.8.3) |
| `is_basic<T>()` | Whether the type is Basic; arrays follow their elements |
| `is_relocatable<T>()` | False exactly for non-relocatable types, including propagation |
| `is_copyable<T>()` | Whether `copy` is supported |
| `is_default_initializable<T>()` | Whether default initialization is supported |

A function type, plain or `[virtual]`, is Basic, relocatable, and copyable,
and it can be default-initialized, to null (section 5.12.1).

The four property queries return constant `bool` values. They report facts;
they do not declare traits or generate operations. Raw pointers are complete
regardless of pointee completion. A pointer to a non-relocatable type is still
relocatable. A byte array is still relocatable even if it carries a live
non-relocatable payload; that payload remains the programmer's responsibility.

For a complete [native union](#584-native-unions) all four queries
return `true`. Its default is empty. These answers describe the
union itself. They grant no right to duplicate an Advanced member
or transfer an address-dependent payload.

`is_copyable<T>()` and `is_default_initializable<T>()` ask about a **whole
value** of `T`. Both return false for an abstract structure, even a Basic one
with a zero-argument `init`. A derived object can still build the part of an
abstract base (HUC0 specification section 4.10.9) and copy it
(HUC0 specification section 4.10.11). A pointer to an abstract structure is
itself an ordinary copyable, default-initializable pointer.

`is_basic<T>()` and `is_relocatable<T>()` ask about a **property** of `T`, not
about an operation on a whole value. For an abstract structure they answer as
for any other structure: its category, and whether it is non-relocatable.
Both properties pass on to the structures derived from it, where its part
counts as a field. A true answer does not mean that a whole value of an
abstract structure can exist.

For a type that is not abstract, `is_copyable` is false for `[nocopy]` and for
an Advanced structure with no `copy` declaration, written or added
(section 5.15). HUC1 adds none to a structure with a written `drop`, so
such a structure can be copied only when it declares a `copy` itself.
Default initialization is supported for closed enums with a named
zero, all other scalars and pointers, structures
with a zero-argument init, written or added, and arrays whose elements
support it. `[noinit]` on a binding does not change the answer for the
binding's type. A `[noinit]` field can change the answer for the structure
that declares it, because it changes which inits HUC1 adds
(section 5.15.1). Whether HUC1 adds a `copy` is decided for each selected
concrete structure body, and it is not used as a specialization
predicate.

A native structure or union queried before its closing brace counts as
copyable and relocatable. On a structure, `[nocopy]` and `[norelocate]`
respectively make these **early answers** false. The answers apply from
the first declaration of a non-generic type and ignore members read so
far. Each forward of a non-generic structure must match both attributes
of its definition, in either order, even without a query. A union or
family forward has neither. A query on a generic structure needs the
selected definition (section 1.3), which may generate its attributes
(section 5.5).

An early query requires the type to complete. Check the answer then,
including the declarations added under section 5.15. Report
[err-early-answer](diagnostics.md#err-early-answer) with the query and
cause if they disagree. A query about a specialization currently being
prepared uses its early answer without restarting preparation. A query
may inspect a specialization that holds an unfinished type by value.
Use the held type's early answer to compute the requested property.
Check only the queried type at completion. See
[recursive containers](declarations-and-preparation.md#5-recursive-containers).

Every other property or layout query requires the complete type at the
query, including in ordinary code. For a C type, check the supplied
completeness context at each request (C staging section 1).
Before printing, HUC1 replaces each `is_*` query with `true` or
`false`. Keep `size_of`, `align_of` and `offset_of` in ordinary
expressions, substituting the concrete type and preserving the
[field path](#field-offsets) where present. When staging needs the
answer, evaluate the query using the selected target. See the
[completion rules](declarations-and-preparation.md#2-incomplete-and-complete-types).

A generic body is checked for each specialization (section 1.5). This
wrapper is for relocatable elements: its `init` transfers the parameter
into the field when `T` is Advanced. It declares its own `copy` only when
the element supports copying, so it can count the new live wrapper:

```huc
struct Tracked<T: auto> {
    let mut value: T;
    let live: mut u32*;

    fn init(&mut self, mut value: T, live: mut u32*) : value = value, live = live {
        *live += 1;
    }

    if1 (is_copyable<T>()) {
        fn copy(&self) -> Tracked<T> {
            return Tracked<T>(copy self.value, self.live);
        }
    }

    if1 (is_default_initializable<T>()) {
        fn reset(&mut self) -> void {
            let mut fresh: T;
            self.value = fresh;
        }
    }

    fn drop(&mut self) -> void {
        *self.live -= 1;
    }
}
```

Without the first `if1`, `Tracked<File>` is invalid when `File` does not
support copying, because its `copy` body is checked. With it, that
specialization has no written `copy`, and HUC1 adds none: its inline
`value: T` cannot be copied (section 5.15.2). A pointer field would not
impose that restriction, but the written `drop` does: it stops the added
copy by itself. So a pointer-backed owner that omits its deep-copy method
needs nothing more (see the
[vector example](value-semantics-staging.md), section 1). `Tracked` must
not declare a fieldwise copy: that copy runs no `init`, so it would not
count the new wrapper.
The second `if1` omits `reset` when `T` cannot be default-initialized.

After growth, a copied Basic source can stay live until its slot is
reused or released. A library can reject types that cannot relocate
before attempting a transfer.

```huc
// destination is suitable storage, disjoint from the live source.
fn relocate_one<T: auto>(destination: mut T*, source: mut T*) -> void {
    if1 (!is_relocatable<T>()) {
        @meta::error("relocate_one requires a relocatable element type");
    } else {
        init_at(destination, *source);
    }
}
```

The query adds no runtime bit. The `[norelocate]` attribute itself survives
printing, so HUC0 still rejects relocations of the concrete type.

### 5.4 Attributes on generic families

A generic `fn` or `struct` header can use deferred attributes (section 1.5).
After `fn` or `struct`, the parser decides whether a declaration
is a family by skipping the balanced `[ ... ]`, reading the name, and checking
for `<`:

- **Not a family.** The list is parsed at once, like the rest of the
  declaration.
- **A family.** Keep the list as an opaque span until the selected
  header needs preparation. For a structure, do this when a use needs
  its definition. For a function, use the timing in section 1.5.
  Selecting a name alone never prepares the body.

When the list is parsed, the family's binders are already bound, so its
arguments may use them, even though the binders appear later in the source:

```huc
struct [align(Alignment)] Aligned<T: auto, Alignment: usize> {
    let mut value: T;
}

fn example() -> void {
    let mut a: Aligned<f32, 64>;   // prepared with [align(64)]
    let mut b: Aligned<f32, 16>;   // a different type, with [align(16)]
}
```

- **Errors are per specialization.** `Aligned<f32, 3>` is a diagnostic because
  3 is not a power of two. `Aligned<f64, 2>` is a diagnostic because 2 is below
  `f64`'s natural alignment. Errors in the list of a family that is never used
  are not reported, as with its body.
- **Each specialization has its own list.** A partial or full specialization,
  such as `struct [align(8)] Aligned<T: auto><T*, 8>`, carries its own list,
  parsed only when that specialization is selected. Specializations do not
  inherit attributes from the primary declaration, just as they do not
  inherit its body.
- **A base clause is deferred in the same way.** A generic structure's base
  clause is kept with its list and its body, and it is resolved when a
  specialization is prepared (section 5.11).
- **Statement attributes need nothing extra.** An `unroll(Lanes)` inside a
  generic function's body is deferred with the body.
- **Variable families.** A generic `let` header cannot carry attributes or
  binding `mut`. Attributes belong only to the inner ordinary `let` and are
  deferred with the selection body. They are checked when that declaration
  is reached (section 1.4).

### 5.5 Generated attributes

In HUC1, an attribute list entry may be a `#` insertion. The entry is `#`
followed by one complete expression of type `meta::Code`. The parser reads
the longest expression it can, and the token after it must be `,` or `]`.
Commas and brackets that belong to the expression, as in `#make<T, U>()` or
`#codes[index]`, do not end the entry. Generated and written entries can be
mixed.

```huc
module gpu_attrs;

pub fn kernel<>(gpu: bool) -> meta::Code {
    if (gpu) {
        return meta::local("callconv(gpu_kernel), launch_bounds(256)");
    }
    return meta::local("");   // no attributes on the CPU
}
```

```huc
module app;
import1 gpu_attrs;

fn [#gpu_attrs::kernel(Gpu)] saxpy<Gpu: bool>(...) -> void { ... }
```

`saxpy<true>` is prepared with `[callconv(gpu_kernel), launch_bounds(256)]`.
`saxpy<false>` is prepared with no attributes and appears in HUC0 as
`fn saxpy(...)`.

- **Result.** The inserted text must parse as zero or more attributes
  separated by commas. A code value with a hole is a diagnostic here.
- **Empty results.** The attributes from all entries form one list. An empty
  result contributes nothing, and its separator is dropped. If no attributes
  remain, the brackets are dropped too. HUC0 never contains `[]`.
- **Checks after insertion.** Unknown names, placement, conflicts, and ranges
  are checked on the full list. Generated entries get no exemption.
- **Order.** Entries are processed from left to right. Each entry is finished,
  including evaluating its arguments, before the next one starts. In
  `[align(current), #change_alignment()]`, `align` reads `current` before the
  builder runs.
- **Generated HUC0 stays literal.** `#` disappears during expansion, and
  all integer attribute arguments in HUC0 are literals.

### 5.6 Attribute evaluation order

A compiler expression or `#` entry in an attribute list is evaluated when its
declaration or statement is prepared, in the state that preparation uses
(section 1.8, section 4.2).

**Once: types and program definitions.** The canonical layout of each struct
type, including its struct and field attributes, is prepared once. So is each
retained program definition: a runtime function or a `let` global. For an
ordinary declaration, this uses the declaring module's state. For a
specialization, prepare the header attributes at the
point specified in sections 1.5 and 5.4. Use the defining module's
working state or the fresh private view of a late preparation. It
never uses the state of the importer that requested it. A generic type's
layout therefore depends only on its definition and its generic arguments.

**Every time: compiler calls.** A compiler call behaves as if the callee were
freshly prepared in evaluation mode, in the active requesting state. That
preparation includes the callee's attribute list and the statement attributes
in its body. Their expressions and builders run again on every call, with any
changes to compiler state they make. Two identical calls run a builder twice.
In evaluation mode, function and statement attributes are evaluated and
checked, but they do not change what the call computes. Struct layout always
comes from the canonical type. `[noinit]` and `[result]` are attributes of
a local declaration, and they keep their meaning in a compiler call.

**`[fieldwise]` belongs to the type.** The declaration of an `init` or of
a `copy` in the prepared structure fixes the mark for that specialization,
also when a `#` entry generates it. A fieldwise init or copy is complete
there, and it has no later definition. Running one in a compiler call
evaluates its attributes again, but that never changes what the function
does, or what `is_copyable` and `is_default_initializable` report
(section 5.15).

### 5.7 Ordinary overloads

HUC1 permits overloading by arity and ordinary parameter types. HUC0 has no
ordinary function or method overloads: HUC1 prints distinct selected-target
names. Constructors are the exception. The structure body fixes the set of
inits, and HUC0 selects again among those printed. Resolution uses:

1. exact type matches;
2. built-in lossless numeric promotions;
3. pointer conversions: dropping `mut`, and converting up to a base
   (HUC0 specification section 4.10.6). Fewer steps up are better. For the
   same structure, keeping `mut` is better than dropping it.

No user-defined implicit conversion participates. A derived value does not
match a parameter of a base type (section 5.11).

One candidate must win against each other one: at least as good for every
argument, and better for at least one. Never add up the ranks of the
arguments. If no candidate wins, the call is ambiguous. With overloads for
`(Circle*, i64)` and `(Shape*, i32)`, `f(circle, 1i32)` is ambiguous for a
`Circle*` and for a `mut Circle*`. A bare `null` fits every pointer and
function type equally well. A null with a type ranks like any value of that
type.

There is no ADL. Unqualified lookup uses lexical scopes; qualified lookup
uses its named namespace or type. Argument types never add free-function
candidates. A method name cannot also name static functions. Overloads cannot
differ only in receiver form. Rank distinct ordinary parameter lists first,
then check the selected receiver's permissions and ownership; these checks
never select a fallback overload.

An overloaded function name is a value only where a function type is
expected, and the overload with exactly that type is chosen.
No second overload may differ from a function only in the permission of a
`mut?` parameter, because that function already covers both
(section 5.13.2). Competing
parameters may supply different callback kinds to one virtual method name
(section 5.12.2).

An argument whose type depends only on literals, such as `1` or `1 + 2`, is
matched before its type is fixed:

- it is an exact match for its default type;
- it matches any other type of the same kind that can represent its value at
  the level of a lossless promotion (this section, rule 2).

A candidate is viable only if the exact value fits its type (HUC0
specification section 5.2.1). Otherwise the candidate is skipped rather than
reported. So `f(200 + 100)`, whose exact value is `300`, skips `f(x: u8)` and
picks `f(x: i32)`. The fit error applies only when there is no overload. A
zero divisor or a wrong shift count that no type can change is an error
before any candidate is tried.

For example, `f(1)` picks `f(x: i32)` over `f(x: i64)`, and is ambiguous between
`f(x: u8)` and `f(x: u16)`. `f(1 << 31)` picks `f(x: i64)`, like
`f(2147483648)`. More examples are in HUC0 specification section 7.5.

An array literal argument (HUC0 specification section 4.7.5) is matched the same way, element by
element. It is an exact match for its default type. It matches another array
type with the same count when each element matches that element type, and
its rank is the worst rank of its elements. A candidate whose count differs,
or whose element type some element doesn't fit, is skipped.

```huc
f([1, 2, 3]);   // picks f(x: i32[3]) over f(x: i64[3]): exact match
f([1, 2, 300]); // with f(x: u8[3]) and f(x: i32[3]): 300 doesn't fit u8, so i32[3]
f([1, 2]);      // with only f(x: i32[3]): wrong count, error
```
### 5.8 Runtime checks and compiler execution

Apply both checks of HUC0 specification section 6.12 to every concrete
prepared body and to emitted HUC0. Resolved `if1`, `for1` and `while1`
contribute the selected operations only. The same source can copy a
Basic value twice or attempt two moves of an Advanced one. Identify
the specialization and generation chain in diagnostics.

**Guards and warnings.** Apply HUC0 specification section 5.1 to each
prepared full expression after phase selection and insertion, before
folding runtime conditions. An `old` marker inside a call in the right
operand of `&&` or `||` or in either value arm of `?:` is an error
([err-guarded-old](../huc0/diagnostics.md#err-guarded-old)).
An `if1` selects statements. The discarded branch contributes no
marker, and each selected statement keeps its own full expressions.

Apply the [shared warnings](diagnostics.md#shared-diagnostics) to the
resolved program, including inserted operations. Check the actual
receiver kind, bindings, layout and storage of each specialization.
An expression binding alone creates no local slot whose address could
escape. Check global initialization order after the program is complete.

Suppose `Holder<T>` has a mutable `item: T`. The statement
`holder->item = flag ? wrap(old holder->item) : make<T>();` is an
error for every `T`. An ordinary `if` separates the assignments. In
the true branch a Basic `T` copies the field, while a relocatable
Advanced `T` moves it out. For a `wrap` that takes and returns `T`
by value, write the two cases explicitly.

```huc
fn renew<T: auto>(holder: mut Holder<T>*, flag: bool) -> void {
    if (flag) {
        if1 (is_basic<T>()) {
            holder->item = wrap(old holder->item);
        } else {
            init_at(&holder->item, wrap(old holder->item));
        }
    } else {
        holder->item = make<T>();
    }
}
```

For Basic `T`, assignment reads before storing. For relocatable
Advanced `T`, `init_at` builds in the empty slot. Ordinary assignment
through the fixed pointer would attempt a second destruction
([err-empty-slot](../huc0/diagnostics.md#err-empty-slot)). The address
must remain valid. A non-relocatable field cannot be moved out.

Inside a method, `self.item = wrap(old self.item);` works for both
Basic and relocatable Advanced `T`. For the latter, the direct move
makes `self.item` Inactive. Assignment then builds without a drop.
A borrowed `self` must be whole on return.

**The result local.** The rules of HUC0 specification section 7.8 are
checked on each prepared body too. In this example, `T` is copyable and
declares `fn append(&mut self, source: T*) -> void`.

```huc
fn doubled<T: auto>(source: T*) -> T {
    let [result] mut value: T = copy *source;
    value.append(source);
    return value;
}
```

| `T` in `doubled` | `return value;` with no mark | `return value;` with the mark |
|---|---|---|
| Basic | Valid; copies | Valid; handover ends the local at return |
| Advanced and relocatable | Valid for a writable source; relocates | Valid; handover ends the local at return |
| Non-relocatable | Error: the local cannot relocate | Valid; built in the caller's place |

- **The type of the local is checked when it is known.** With `auto` in
  the declaration, the deduced type must be the result type of the
  function (section 5.2.1).
- **The scope rule is checked after phase constructs are resolved**
  (section 1.6). A result local that an `if1` selects has the scope of the
  block around the `if1`. A later `return` in that scope must name the
  selected local. An `else` branch selected in its place may return
  another value. The same check covers a `for1`. Two rounds that put their
  result locals into one runtime block are an error, and rounds that each
  write a block of their own are valid.
- **A mark can be generated.** `let [#mark_for<T>()] mut value: T = ...;`
  is checked on the full list, after the insertion (section 5.5).
  `return value;` is valid with the mark and without it, for a relocatable
  type.
- **HUC1 neither adds nor removes the mark.** Which pointers can be used by
  cleanup can depend on it. Use `is_relocatable<T>()` if a generic needs
  to know whether the final address is guaranteed; there is no query for
  registers or physical placement. The printer preserves the mark, the local,
  and each written return
  ([Declarations and Preparation](declarations-and-preparation.md),
  section 3.5).
- **A `let1` cannot take the mark.** It takes no attribute list
  (section 5.2).

A body that keeps the address of its result local is correct only for a
non-relocatable `T`. `is_relocatable<T>()` selects that code. Here `T`
declares an `init` that takes an `i32`, and `remember` stands for code
that keeps the pointer:

```huc
fn make_node<T: auto>(value: i32) -> T {
    let [result] mut node: T = T(value);
    if1 (!is_relocatable<T>()) {
        remember(&node);        // the address is promised for this `T`
    }
    return node;
}
```

For a relocatable `T`, the printed function has no call of `remember`.
For a non-relocatable `T`, the kept address is that of the caller's object
(HUC0 specification section 7.8).

Runtime unchecked operations do not permit the evaluator to corrupt its host.
Its general invalid-access checks still apply to assignment, extraction,
non-relocatable payloads, and cleanup. It tracks which bytes are written;
aggregate transfers may carry unwritten bytes, but scalar reads may not.

Floating-point evaluation always uses strict target rules, even when the runtime
backend permits relaxed math. Results can therefore differ in that mode.
Volatile intrinsics and foreign calls are rejected in compiler execution.

An executing compiler function uses ordinary `if`, `switch`, `goto`,
`for` and `while`. An ordinary `for` uses plain `let` in its header. That
storage belongs to the compiler call, not the runtime program. `for1` instead
uses `let1` and prepares a deferred body once per iteration.

Function-local `let1 mut` bindings with scoped cleanup and their direct
fields admit `drop` and `.[active]`. Module-level `let1` and expression
bindings do not. Only Basic `[noinit]` locals change state on a flag
write among Basic values. A flag write never excuses a leaked allocation.

In `Vector<T>`, `reserve` transfers the live prefix into new storage,
then releases the old block. `pop` shortens the vector and returns the
last element. A copied Basic source can stay live outside the length
until `push` reuses the slot with `init_at` or the block is released.
`clear` still visits live elements in reverse order. Only Advanced
elements need destruction (section 4.3).

The [generic value examples](value-semantics-staging.md) show container guards
and manual element lifetime management. The
[declaration rules](declarations-and-preparation.md) define lexical lookup,
forward families, `impl` preparation, and the provisional restrictions on
capturing block-local `let1` values.

#### 5.8.1 Closed enums and switches

Use the [HUC0 enum rules](../huc0/huc0-specification.md#411-closed-enums)
in authored and generated declarations. Resolve the representation and
its ranges for the selected target, including the signedness of `c8`.
Resolve qualified references in declaration order. Compute offsets
exactly and check range and uniqueness. Only a qualified reference alone
introduces an alias. An alias leaves automatic numbering unchanged.

```huc
enum Kind : u8 {
    end,
    name = 1,
    number = Kind::name + 1,
    word = Kind::name,
}

fn width(k: Kind) -> usize {
    switch (k) {
        case Kind::end { return 0; }
        case Kind::word { return 1; }
        case Kind::number { return 8; }
    }
}

let1 bytes: usize = width(Kind::name);     // 1
let1 digits: usize = width(Kind::number);  // 8
```

The enum keeps its type in overload selection, type queries and phase
arguments. It is Basic, relocatable and copyable. Existing families
can take enum types and values. The enum itself has no family form.

Check all arms in each prepared body before folding ordinary control
flow. Apply [HUC0 switch coverage](../huc0/huc0-specification.md#731-switch-statements)
after conversion. Another `case Kind::name` would duplicate `Kind::word`.
Omitting `Kind::number` without adding `else` would leave 2 uncovered.
The evaluator saves the selector once, finishes its temporary cleanup
and executes only the chosen body. Each `old` operand inside that arm
runs with its own full expression. A call such as `width(Kind::name)`
in a `let1` initializer needs no runtime dispatch. The ordinary `width`
definition still has a program-mode body.

After substitution, check the exact representation type of `enum_as`.
`enum_as<Kind>(2u8)` yields `Kind::number`. If a binder supplies `3u8`,
diagnose `enum_as<Kind>(3u8)` at the request, even in an untaken ordinary
`if`. For a computed input, diagnose an unnamed value when required
[constant evaluation](#585-constant-initializers) or compiler
execution reaches the conversion. Leave a runtime-dependent
conversion explicit in the printed program.

Print a materialized value with the original qualified enumerator name.
The value of `Kind::word` prints as `Kind::name`. In the declaration,
retain `word = Kind::name`. Printing `word = 1` would cause a duplicate
when HUC0 checks the output. Preserve the order of all enumerators.

#### 5.8.2 Labels after preparation

After phase selection and insertion, collect all labels in every block
of the prepared function or method. Reject duplicate names within a
block and shadowing of any enclosing label before resolving jumps.
Apply the [HUC0 jump rules](../huc0/huc0-specification.md#732-labels-and-goto)
to the resulting declarations, including inserted `[noinit]` bindings.
A discarded `if1` branch contributes no labels or jumps. Check both arms
of an ordinary `if`, even when its condition is constant.

```huc
fn twice() -> void {
    for1 (let1 mut i: usize = 0; i < 2; i += 1) {
        #meta::local("{ goto done; label done: {} }");
    }
}
```

The braces in the inserted text make two sibling scopes. Neither
`for1` nor `#` supplies a runtime scope. Removing those braces puts two
declarations of `done` in one block. Adding `label done: {}` after the
`for1` instead makes each inner declaration shadow the outer one.
Report both source locations and the insertion origins, including
the iteration that produced each conflict.

Keep the original block in a `meta::around` insertion. A label in
the block can conflict with a label in the wrapper. Two nested wrappers
must choose distinct names for overlapping label scopes. Preserve those
scopes and the `label` spelling when printing HUC0.

Check tracked state to convergence over every incoming edge before
diagnosing uses. During compiler execution a backward jump repeats
ordinary operations and cleanup under the evaluation limits of
section 4. It never re-executes an insertion or a phase loop.

**Named loop exits.** Resolve the name after `break` or `continue`
in the prepared function using the
[ordinary loop rules](../huc0/huc0-specification.md#733-labeled-loop-exits).
The label must directly prefix an enclosing ordinary `for` or `while`.
An inserted exit may name an enclosing loop in the surrounding source.
An exit in the original block of an `around` insertion may name a
loop supplied by the wrapper. An erased phase loop provides no target.
Compiler-only statements at module or type scope have no labels and
keep their unnamed exits.

```huc
fn scan(stop_at: i32) -> i32 {
    let mut visits: i32 = 0;
    let mut completed: i32 = 0;
    label rows: for (let mut r: i32 = 0; r < 2; r += 1) {
        for (let mut c: i32 = 0; c < 2; c += 1) {
            for1 (let1 mut i: usize = 0; i < 2; i += 1) {
                #meta::local(
                    "visits += 1; if (visits == stop_at) { break rows; }");
            }
        }
        completed += 1;
    }
    return completed;
}

let1 first: i32 = scan(1);     // 0
let1 second: i32 = scan(5);    // 1
let1 all: i32 = scan(0);       // 2
```

The phase loop disappears before label lookup. It leaves two tests
per column, four per row. Each `break rows;` exits both ordinary loops
before the row is counted. Printing `break;` would exit only the
column loop and make all three calls return 2.

Both compiler execution and runtime execution clean up the same scopes.
On `continue`, keep the selected loop's header binding and run only
that loop's updates before retesting. On `break`, leave the selected
loop and skip its updates. Print the name on each exit and keep the
label on its loop. Report the source and insertion origins of an
invalid generated exit. See the
[shared diagnostics](diagnostics.md#shared-diagnostics).

#### 5.8.3 Bit reinterpretation and field offsets

```huc
let1 one: f32 = 1.0;
let1 bits: u32 = bit_as<u32>(one);         // 0x3f800000
let1 order: u8[4] = bit_as<u8[4]>(0x01020304u32);
let1 payload: f32 = bit_as<f32>(0x7fc12345u32);
let kept: f32 = payload;
```

**Reinterpreting bits.** After substitution check the
[operand and result types](../huc0/huc0-specification.md#551-reinterpreting-bits-with-bit_as)
and their target sizes in every prepared expression. A size mismatch
is an error even on an untaken ordinary branch. When execution reaches
`bit_as`, evaluate the operand once. Use the target representation,
including array order. Above, `order[0]` is 4 on a little-endian target
and 1 on a big-endian target. An executed read of unwritten bits gives
[err-eval-unwritten](diagnostics.md#err-eval-unwritten).
The operation grants no access to arbitrary objects through byte
pointers (section 4.1).

Keep all bits through a pure reinterpretation, including signed zero
and NaN payloads. If a floating literal cannot reproduce the exact
value, print the bits as a typed `u32` or `u64` and apply `bit_as`.
Only an infinity or a NaN needs this form. Every finite value has an
exact literal, with a leading minus when it is negative. Negative zero
prints as `-0.0f32` or `-0.0f64`.
The `let1` bindings disappear. The last declaration prints as
`let kept: f32 = bit_as<f32>(0x7fc12345u32);`.
Preserve a runtime operand, including any `old`, in its original
full expression. The materialization limits of section 1.9 still apply.

##### Field offsets

`offset_of<T>(.field)` uses the
[HUC0 field path and layout rules](../huc0/huc0-specification.md#674-target-layout-queries).
As with `size_of` and `align_of`, the use of the result determines
what HUC1 prints. Consider the `Packet` and `Header` declarations
in that section.

```huc
let length_offset: usize = offset_of<Packet>(.header.length);
let mut prefix: u8[offset_of<Packet>(.header.length)];
let [align(align_of<Packet>())] mut storage: u8[size_of<Packet>()];
```

For a target with four-byte `u32` alignment, the declarations
print as follows.

```huc
let length_offset: usize = offset_of<Packet>(.header.length);
let mut prefix: u8[8];
let [align(4)] mut storage: u8[12];
```

The ordinary initializer keeps the field path so the standalone
translator can check it against `Packet`. Counts and integer
attributes need their values during preparation and print as
literals (section 5.2). If a layout change affects those values,
regenerate the output. A result computed in `let1` or by `@` and
then used in runtime code follows the
[ordinary printing rules for compiler values](#5126-printing).

Resolve `T` and the entire field path when preparing the query.
In the [`Frame` example](../huc0/huc0-specification.md#674-target-layout-queries)
both `offset_of<Frame>(.count)` calls are valid. The inline body of
`position` sees every field of the completed `Frame`, so it could also
read `self.count`. Print that body in an `impl`. Moving the global
above `Frame` would fail for both `let` and `let1`. A C record must be
complete in the [supplied C context](c-integration-staging.md#1-inputs-and-staging).

#### 5.8.4 Native unions

Apply the [runtime rules](../huc0/huc0-specification.md#412-native-unions)
after substitution and insertion. A union can be a generic argument.
It has no family form of its own. When the member list depends on
phase arguments, build the union declaration as text and publish it
as [module code](#32-code-values-and--insertion). Add no methods,
implicit tag or member checks to the emitted union. A library can
generate an enclosing structure with a tag and checked accessors.
Apply the
[ordinary structure rules](#515-declarations-that-huc1-adds-to-a-structure)
to that wrapper.

**Preparation.** Check target alignment and addresses even on
an untaken ordinary path. A union member contributes zero to an
[`offset_of` path](#field-offsets). Preserve the query in ordinary
code even when taking the field's address is forbidden. Apply
[lifetime evidence rules](../huc0/huc0-specification.md#lifetime-evidence)
to concrete member paths. A scalar or plain Basic copy may read the
live member before replacement. For an in-place build, report a
proven read of an ended member and the corresponding insertion origins.

**Compiler execution.** Start with no live member on default
initialization. Track each selection by declaration, including
inside arrays and nested unions. Equal offsets and types do not
identify the same member. Preserve the path in pointers and
track the parts written during each lifetime. Forming an address
or changing a binding flag leaves the selection intact.

For a Basic store, evaluate the right side before selecting members
from the outside in. A store through an already live array preserves
its other elements. Switching away and back starts a new lifetime.
Follow the [copy and handover table](../huc0/huc0-specification.md#412-native-unions)
even when no bytes move. The evaluator applies these checks with
warnings enabled or disabled.

| Executed operation | Diagnostic |
|---|---|
| Read an inactive member or store through an unbuilt HUC structure or array of structures | [err-eval-inactive](diagnostics.md#err-eval-inactive) |
| Read an unwritten part of a live member | [err-eval-unwritten](diagnostics.md#err-eval-unwritten) |
| Destroy an inactive member | [err-eval-empty-drop](diagnostics.md#err-eval-empty-drop) |
| Transfer an owner with a live non-relocatable payload | [err-eval-payload](diagnostics.md#err-eval-payload) |
| Leave a compiler allocation unreleased at the top-level evaluation boundary | [err-eval-leak](diagnostics.md#err-eval-leak) |

The [materialization limits](#19-the--evaluation-island-operator)
on compiler-only aggregates still apply.

#### 5.8.5 Constant initializers

Check each selected runtime global against the
[HUC0 constant rules](../huc0/huc0-specification.md#223-constant-initializers)
after substitution and insertion. Preserve operand types. A phase
argument of `257u16` in `as<u8>(257u16)` gives 1. A fixed runtime
global still requires a read even when its initializer is a literal.

Check names, types and [literals](#581-closed-enums-and-switches)
even on untaken ordinary paths. Reject any undefined operation
reached during required constant evaluation, including signed
overflow. This rule also applies when evaluating the condition
of `?:` or the left operand of `&&` or `||` in constant form.
Elsewhere in runtime code, an operation that its known operands make
undefined gets
[warn-undefined-operation](../huc0/diagnostics.md#warn-undefined-operation).
Preserve the request or insertion site. For a computed invalid
conversion the context determines the diagnostic.

| Context | Action |
|---|---|
| Required constant evaluation | Reject a reached invalid cast with its value and target type, as in standalone HUC0 |
| Compiler execution | Report [err-eval-enum](diagnostics.md#err-eval-enum) or [err-eval-overflow](diagnostics.md#err-eval-overflow) only when execution reaches the operation |
| Ordinary runtime code | Retain the conversion and its precondition. Give [warn-undefined-operation](../huc0/diagnostics.md#warn-undefined-operation) for a known invalid operand. Add no implicit test |

**Addresses.** Given the `table` declaration in
HUC0 specification section 2.2.3, a generic variable can supply the
index.

```huc
let cell<I: usize> {
    let cell: mut u32* = &table[I].value;
}
```

For `cell<3>` and a target with 64-bit pointers, print
`&table[3u64].value` as the concrete initializer: the index is a
compiler value of type `usize`. Keep the symbol, index and field path
so HUC0 can check bounds and permissions and emit the target relocation.
Report `cell<4>` at the index with the request site. The direct
end pointer `&table[4]` remains valid.

Never substitute a host address. Preserve the pointer or integer
operands of `adjacent`, `tail` and `gap` from
HUC0 specification section 2.2.3. After conversion to `usize`,
comparison and subtraction use unsigned integer rules even when
the address bits require startup.

A self-link uses the concrete global being emitted. Its type must be
known without reading its value. Preserve a runtime index in the
generated address expression. The ordinary rules for choices determine
whether the index runs at startup. Evaluating the address of runtime
storage in compiler execution gives
[err-eval-runtime](diagnostics.md#err-eval-runtime). Printing a
reference to that storage reads no object.

### 5.9 Driver boundary

```text
huc stage <root.huc1> --out-dir <huc0-directory>
huc build <root.huc1> --out-dir <build-directory>
```

`stage` writes one flattened HUC0 file and the explicit C input record.
`build` also lowers that file under the ordinary HUC0 rules. The output
keeps namespaces and concrete declarations; original
imports and aliases are resolved before printing. A root HUC0 file can reopen
all required namespaces, and its private declarations share one file's scope.
This does not relax HUC1's original import, privacy, or owning-file checks.

`usize` and `isize` stay where the source wrote them, because every HUC0 module
has the same two aliases. An inferred type, a type argument and the suffix of a
compiler value name the fixed-width type instead. For a target with 64-bit
pointers and `let1 amount: usize = 1 + 2;`:

| HUC1 | Printed HUC0 |
|---|---|
| `let n: auto = 3usize;` | `let n: u64 = 3usize;` |
| `let limit: usize = amount;` | `let limit: usize = 3;` |
| `Count(amount)`, with inits for `i32` and `usize` | `Count(3u64)` |

### 5.10 Source positions

HUC0 specification section 3.5 defines four intrinsics that report the position
of their own call. Staged code has two positions: where its author wrote it,
and where it stands in the staged HUC0 file after HUC1 has flattened, copied,
and generated code. Each pair keeps one of them:

| | `source_file()`, `source_line()` | `staged_file()`, `staged_line()` |
|---|---|---|
| Position of | The code as written | The code in the staged HUC0 file |
| Known | While HUC1 runs | Only when the staged file is lowered |
| When staging needs its value | A constant | An error |
| In the staged file | A literal, such as `"app/main.huc1"` or `12u32` | The same call, unchanged |

```huc
module app.main;

extern "C" {
    #include <stdio.h>
}

fn report(file: c8*, line: u32, staged_in: c8*, staged_at: u32) -> void {
    c::printf("%s:%u (staged %s:%u)\n", file, line, staged_in, staged_at);
}

fn main() -> i32 {
    report(source_file(), source_line(), staged_file(), staged_line());
    return 0;
}
```

The staged file then holds, in outline:

```huc
module app.main;

extern "C" {
#line 4 "app/main.huc1"
    #include <stdio.h>
}

fn report(file: c8*, line: u32, staged_in: c8*, staged_at: u32) -> void {
    c::printf("%s:%u (staged %s:%u)\n", file, line, staged_in, staged_at);
}

fn main() -> i32 {
    report("app/main.huc1", 12u32, staged_file(), staged_line());
    return 0;
}
```

The program prints `app/main.huc1:12 (staged app/main.huc0:13)`.

#### The written position

`source_file()` and `source_line()` mean in HUC1 what they mean in HUC0: the
place where the call is written.

- **Compile-time constants.** Compiler code may use them wherever it may use
  a literal: in a `let1` initializer, an `if1` condition, an `@` operand, an
  attribute argument, or a binder default. `source_file()` is compile-time
  text there, as a string literal is (section 3.2). Like `size_of`,
  these core names are written without a qualifier.
- **Every file.** A `source_*` call in `library/text.huc1` keeps its
  file and line even after flattening or moving a body to an `impl`.
- **Generic and deferred bodies.** A call in a generic body reports its place
  in the definition, so every specialization gets the same value. A
  specialization that another file wrote reports that file (section 1.3). A
  binder default is part of the definition: it reports the line of the
  default, not the point of call.
- **Printing.** Before printing, HUC1 replaces each call that remains in
  runtime code by a literal: a string literal for the file, and a `u32`
  literal such as `12u32` for the line. It does the same for the `is_*`
  queries (section 5.3). Lowering the staged file cannot change the value.

```huc
let1 this_file: meta::Text = source_file(); // "app/main.huc1"
let1 this_line: u32 = source_line();        // the line of this declaration
```

The literals are part of the checked HUC0 form, so they are part of a copy's
hash ([compilation model](compilation-model.md), section 13.7). File names
hold no machine paths, so builds in different folders still match.

#### Positions in generated text

Text inserted by `#` or by a module action lives in a buffer of its own
(section 3.4). So a `source_file()` or `source_line()` call in generated text
reports its generation site: the position of the `#` statement or module
action that inserted the text (section 3.2). Inserted code already takes its
namespace and its lexical context from that site. If the site is itself in
generated text, the rule applies again. The answer is therefore always a place
in a source file.

Three things keep their own position:

- **A wrapped block.** The block that fills the hole of `meta::around` is
  authored code. Its calls report their own lines.
- **An expression argument.** `meta::expr` renders the calls in a captured
  expression as literals, with the position where the argument is written
  (section 1.7.1).
- **The builder's own code.** A call that a builder executes, outside any
  text, reports the builder's own line. The bootstrap compiler library has no
  operation that turns a number into text, so a builder cannot yet put that
  line into the text it returns.

A check written as a code builder therefore reports its user:

```huc
module app.main;

extern "C" {
    #include <stdio.h>
    #include <stdlib.h>
}

fn fail(file: c8*, line: u32) -> never {
    c::printf("check failed at %s:%u\n", file, line);
    c::abort();
}

fn check<C: auto>(condition: C) -> meta::Code {
    return meta::local(
        "if (!" + meta::expr(condition) + ") { "
            + "fail(source_file(), source_line()); }");
}

fn run(count: i32) -> void {
    #check(count > 0); // reports this line
}
```

The text that `check` returns is inserted at the `#` in `run`. So its two calls
report line 20 of `app/main.huc1`, and the staged `run` is:

```huc
fn run(count: i32) -> void {
    if (!(count > 0)) { fail("app/main.huc1", 20u32); }
}
```

#### Positions in shared declarations

HUC1 shares identical generated module declarations (section 3.3). A written
position that is read through a shared declaration must be the same for all
its origins. Otherwise the second user would silently get the first user's
line.

- **Reading, not spelling.** The comparison of section 3.3 looks at tokens
  only, and a `source_file()` or `source_line()` call is the same tokens at
  every site. The rule applies when normal preparation resolves such a call
  and its value depends on where the declaration was inserted. It makes no
  difference whether the call stands in the declaration's own text or comes
  from nested insertion.
- **A live call.** Suppose two module actions on lines 10 and 40 insert the
  identical `fn helper() -> void { log(source_line()); }`. One copy would log
  10 and the other 40. This is a duplicate-declaration error that names both
  sites. HUC1 does not pick the first origin. The same holds when the
  helper's body is `#make_log();` and `make_log()` returns
  `log(source_line());`.
- **A call that is never resolved.** A call in a skipped body reads no
  position: for example `if1 (false) { log(source_line()); }`, or a deferred
  body that is never requested. Such a call does not prevent sharing, and
  HUC1 does not open a skipped body to look for one (section 1.5).
- **Equal values.** Two sites in one file agree on `source_file()`. So a
  helper that reads only the file is shared.
- **Late errors.** The error may come late, when the body that reads the
  position is first prepared.
- **The fix.** A helper that needs its user's position takes it as an
  argument.
- **The staged pair is exempt.** `log(staged_line());` is the same call in
  both declarations. The helper is shared and printed once, and HUC0 gives
  that one occurrence its line.

#### The staged position

`staged_file()` and `staged_line()` give the position of the call in the
staged HUC0 file: the file that `huc stage` writes and `huc lower` reads. HUC1
checks their types, read-only text that converts to `c8*` and a `u32`, and
prints the calls unchanged. Only the HUC0 translator supplies the values, and
nothing runs at run time.

- **A constant in HUC0.** HUC1 accepts `let line: u32 = staged_line();` and
  `let file: c8* = staged_file();` as fixed runtime globals. Each initializer
  is a constant in HUC0, although HUC1 cannot compute it.
- **Not a compiler value.** Compiler code cannot read a staged position.
  Evaluation that reaches a staged call is an error with the call stack, as
  for a foreign call (section 4). This holds wherever compiler code runs: a
  `let1` initializer, a phase condition, an `@` operand, a `#` operand, a
  binder argument or default, an attribute argument, or an array count. An
  argument of a compiler call is not evaluated but captured, as described
  below.
- **Reaching, not containing.** A staged call that evaluation does not reach
  is not an error, as for any other operation (section 4.1). So
  `let1 quiet: bool = false && (staged_line() != 0u32);` gives `false`: `&&`
  stops at its first operand.
- **An argument captures it.** A staged call written in an argument of a
  compiler call counts as a runtime input (section 1.7.1), like a runtime
  global whose initializer is a constant. So `#builder(staged_line());` and
  `#builder(count + staged_line());` both bind expressions, and
  `meta::expr` keeps the call in the text. The represented type is `u32`
  for `staged_line()` and `c8*` for `staged_file()`.
- **Only a call written in the argument.** `#builder(where_staged());` is a
  value computation even when the body of `where_staged` returns
  `staged_line()`, and it fails when evaluation reaches that call. An
  explicit `@staged_line()` in an argument asks for evaluation, so it fails
  too.
- **The spelling is kept.** Capture, forwarding, reinsertion, and printing
  keep both staged calls as written. If a builder inserts
  `count + staged_line()` on two lines of the output, each occurrence gets
  its own line. With `count + source_line()`, both copies carry the same
  literal.
- **Method bodies.** A `staged_line()` in an inline source method
  reports its actual line inside the printed `impl`.
- **A coordinate, not an identity.** The line depends on how the printer lays
  out the staged file. It is the same for one compiler version and one input,
  and a program should assume nothing more. For a staged root module
  `app.main`, `staged_file()` gives `"app/main.huc0"`.

A function that is both emitted and evaluated guards the call:

```huc
fn trace_line() -> u32 {
    if1 (meta::emitting()) {
        return staged_line();
    } else {
        return 0u32;
    }
}
```

`source_line()` in a generic body is the same in every specialization.
`staged_line()` can tell apart copies that are printed on different lines. A
message can then say which copy ran, and a person who reads the staged file
can go straight to the code that failed. The origin map gives tools the same
link from the other side.

#### The caller's position

- **A code builder.** `#check(condition);` above reports the line of the `#`,
  with no extra argument. This is HUC1's answer for checks and logs.
- **Explicit arguments.** As in HUC0, the caller can pass
  `source_file(), source_line()`.
- **Not a binder default.** `fn check<Line: u32 = source_line()>(ok: bool)`
  reports the line of the definition. A default that reports the point of
  call is not provided: each call site would request its own specialization.

C blocks keep `__FILE__` and `__LINE__`. The `#line` directive that HUC1 prints
inside each copied block carries the written position
([C staging](c-integration-staging.md), section 4). C code has no counterpart
of the staged pair.

### 5.11 Inheritance

HUC0 specification section 4.10 defines inheritance and virtual methods. HUC0
has the whole feature, so nothing here has to disappear before printing. This
section adds only the staging rules.

#### Generic structures

- A generic structure may be marked `[base]` or `[virtual]`, and it may have
  a base. The base may use the structure's binders:
  `struct Stack<T: auto> : Collection<T> { ... }`.
- The base clause is deferred with the body, like the attribute list
  (section 5.4). It starts at the `:` after the angle header, and it ends
  before the `{` that opens the body. It is resolved when a specialization is
  prepared. The base must then be a complete structure marked `[base]` or
  `[virtual]`.
- Each primary and each specialization writes its own base clause. A
  specialization does not inherit the primary's base, as it does not inherit
  the primary's body.
- Each specialization is an ordinary structure. Its own attribute list and
  base say whether it is virtual (HUC0 specification section 4.10.1). So one
  specialization may be virtual while another is plain. A virtual one has its
  own table.

#### Virtual methods

- **A virtual method cannot be a method family.** `[virtual]`, `[abstract]`,
  and `[override]` are errors on a method with an angle header, even an empty
  one. The table must be complete when the structure body is prepared, and a
  family has no fixed set of members. C++ forbids virtual member templates for
  the same reason.
- **Compile-time code may produce virtual methods.** `if1`, `for1`, and `#` in
  the body of a virtual structure may produce virtual methods and fields, as
  they produce other members. The table is fixed when the body's preparation
  ends. Generated members never decide the hidden pointer: the structure's
  `[virtual]` attribute does. An `impl`, written or generated, cannot add a
  virtual method.
- **No overloads.** The name of a virtual method cannot be overloaded in its
  hierarchy (section 5.7).

#### Calls, deduction, and containers

- **Deduction uses the argument's own type.** For
  `fn show<T: auto>(item: T*)`, a `Circle*` argument deduces `T = Circle`. For
  a parameter `item: T`, a `Circle` value deduces `T = Circle` in the same
  way. Nothing is converted up during deduction. A request with explicit
  arguments, such as `show<Shape>(&circle)`, then converts the pointer as an
  ordinary call does.
- **Overload ranking.** A nearer base is better than a farther one
  (section 5.7). With overloads for `Shape*` and `Circle*`, a `mut Circle*`
  takes the second one.
- **A value never converts up by itself**, also after substitution. For a
  parameter of type `Base`, or an inherited method with an owned receiver,
  the caller writes `as<Base>(derived)`
  (HUC0 specification section 4.10.8).
- **A container may hold a `[base]` structure by value.** Slicing is allowed
  and unchecked (HUC0 specification section 4.10.7). A generic container that
  relocates its elements through pointers therefore accepts a leaf structure
  and a `[base]` structure alike. Its elements are exactly the element type,
  so moving them is correct. Putting a derived value into a container of base
  values needs the cast. To keep whole objects of different structures, the
  container holds pointers:

```huc
let squares: Vector<Square>;           // Holds Square values.
let mut polygons: Vector<Polygon>;     // Holds values that are exactly Polygon.
let mut handles: Vector<mut Polygon*>; // Can point to any derived structure.

polygons.push(as<Polygon>(square));    // Keeps only the Polygon part.
handles.push(&other_square);           // Converts the pointer; nothing is lost.
```

- **A container pays for dispatch only when its element type asks.** Its
  `drop_at` calls are direct calls, and no code for a Basic element type.
  They are dispatched only when the element type is a `[base]` structure
  with a virtual `drop` (HUC0 specification section 4.10.10).
- **A helper that rebuilds a slot treats it as exactly `T`.** A generic
  function that moves a value out through a `mut T*` and builds it back with
  `init_at`, such as a swap, must not be given base pointers to derived
  objects. `init_at` builds exactly a `T`, so in a virtual hierarchy the
  object is no longer a derived one afterward. A helper that must keep the
  object assigns, or uses `take`.

#### Naming the base structure

No member names the base part. The base is named by its structure
(HUC0 specification section 4.10.2), and `base` is an ordinary name. The
same holds in HUC1.

**The call that names its structure.** `object.Type::method()` picks one
version of a virtual method, with no dispatch. Staging adds little:

- **The structure may be a specialization or a binder.**
  `cell->Cell<i32>::get()` names one specialization. In a generic body,
  `value->T::describe()` is resolved when the body is prepared for a concrete
  `T`.
- **The rule is checked for each specialization.** The named structure must be
  the structure of the object or one of its bases, and the method must not be
  abstract there.
- **Compiler execution** runs that version directly. It does not look at the
  dynamic type that the compile-time object carries.
- **Printing.** The call prints as written, with the concrete name of the
  structure. HUC0 binds it in the same way.

Generic code can use the call to skip the table when it knows that the objects
are exactly `T`:

```huc
fn sum_areas<T: auto>(items: T*, count: usize) -> f64 {
    let mut total: f64 = 0.0;
    for (let mut index: usize = 0; index < count; index += 1) {
        total += items[index].T::area();    // T's own version: a direct call
    }
    return total;
}
```

**The base entry.** The first entry of an initializer list may be an expression
alone, and it builds the base part:

```huc
struct Labeled<T: auto> : Box<T> {
    let caption: c8*;

    fn init(&mut self, mut value: T, caption: c8*)
        : Box<T>(value), caption = caption {
    }
}
```

- **A generic base** is written with its arguments, as anywhere else.
- **Printing.** The entry prints as an expression with the concrete name of the
  base.
- **Compiler execution** builds the base part first, as HUC0 does.

**The base part as a value.** It is reached through a pointer to the base, in
runtime code and in compiler execution alike. The rules of section 5.11 for a
value read through a base pointer cover it.

**Choosing the pointer type before deduction.** Suppose `Circle` derives from
`Shape`, and `show<T: auto>` takes a `T*`. With a fixed `circle`:

```huc
show(&circle);                // T = Circle
show(as<Shape*>(&circle));    // T = Shape: the argument is already a Shape*
let shape: Shape* = &circle;
show(shape);                  // T = Shape for the same reason
show<Shape>(&circle);         // T is explicit; argument binding converts up
```

No deduction rule changes. The explicit pointer upcast checks the base
relationship and write permission; it does not slice or transfer `circle`.
Print it as a checked `as`, not a `ptr_as` or a saved pointer, so HUC0 sees the
same root for its syntactic lifetime checks
(HUC0 specification section 4.10.6).

**The cast in generic code.** The target of the cast may use a binder, as in
`as<Base*>(pointer)` with a binder `Base`. In some specializations `Base` is
then the pointer's own structure, and not one of its bases. The cast accepts
that too, because it accepts whatever a binding accepts
(HUC0 specification section 4.10.6). So generic code needs no special case.

#### Compile-time execution

- The compiler runs virtual calls like any other call. Each compile-time object
  carries its dynamic type, including while `init` and `drop` run.
- A whole value read through a base pointer is exactly the base. That covers
  the base part of a named object, which is reached as `*as<Base*>(&object)`. A
  copy has the dynamic type of its own structure, not of its source. An
  assignment to a live base part keeps the dynamic type of the object.
- `init_at` builds exactly its pointee type, whatever was there before.
  Building only a base over the base part of a virtual derived object does
  not repair that object. As at run time, `x.[active] = false;` may still
  cancel the cleanup of the local that is this object or that contains it
  (HUC0 specification section 7.7). Basic `take` leaves the source
  unchanged. Advanced `take` builds a default base part and keeps the
  object's dynamic type. It moves the value straight into its destination
  (section 4.1).
- `as<Base>(derived)` leaves a Basic source unchanged. For an Advanced source
  it destroys the derived part and moves the base part to the result.
- `drop_at` through a base pointer follows the HUC0 rule. Without a
  virtual `drop`, it cleans up the base part only. If a compile-time
  allocation becomes unreachable that way, the existing rule reports the leak
  (section 4.3).
- The undefined cases of HUC0 specification section 4.10 are diagnostics when
  the compiler executes them (section 4.1). They are: using a wrong `ptr_as`
  conversion to a derived structure; pointer arithmetic on a base pointer
  outside an array of exactly that type; and calling a method on a virtual
  derived object, or using or destroying it whole, after only a base was
  built over its base part.
- A call on `self` to an abstract method from its own structure's `init`,
  `drop` or field default is a compile-time error
  ([err-abstract-call](../huc0/diagnostics.md#err-abstract-call)).
  Any other call that reaches the abstract slot during construction or
  destruction causes a fatal runtime error. During compiler execution, report
  [err-eval-panic](diagnostics.md#err-eval-panic) only if execution reaches
  that slot (section 4.1).

#### Printing

- A structure prints with its base clause and its attributes unchanged. A
  specialization prints under its concrete name, and so does its base.
  Keep each virtual declaration in place. Put the body and constructor
  entries in an `impl`. Repeat `virtual` and `override` where required.
- Base entries, calls that name their structure, the pointer cast
  `as<Base*>(pointer)`, virtual calls, and `as<Base>(value)` print as written,
  with concrete names. HUC0 applies the same exact-place rule, so a call that
  HUC1 bound directly stays direct. Keep a conversion in its original
  full expression, including any enclosing `old`. Moving an unmarked
  conversion into an earlier local can reverse the order of destructors.

#### Left for later

- **Type queries.** Whether generic code can ask if a structure is a `[base]`
  structure, if it is virtual, if it is abstract, if it has a virtual `drop`,
  if one structure derives from another, and if the part of an abstract
  base can be copied in place (section 5.15.3).
- **Patterns.** Whether a specialization pattern can match "any structure
  derived from `B`".

### 5.12 Function types and function values

HUC0 specification section 4.11 defines function types. HUC0 has the whole
feature, so function types and function values are printed as they are. Staging
adds three things: function types in generic code, a function as a phase
argument, and function values in compiler execution.

#### 5.12.1 Function types in generic code

- **A function type may use binders.**

```huc
fn apply<T: auto>(operation: fn(T) -> T, mut value: T) -> T {
    return operation(value);
}

let doubled: i32 = apply(twice, 21);    // deduces T = i32
```

- **Deduction matches a function type part by part.** The kind (plain or
  virtual), calling convention, parameter types, and result type must match
  exactly. For a bare virtual method name, a parameter pattern starting with
  `fn` or `fn [virtual]` supplies the kind before the signature is matched.
  Deduction never changes the kind of an already-formed value.
- **A pattern can match a function type.** section 1.2 leaves this form open
  until function types exist. A pattern such as `fn(A) -> R` matches a function
  type with that number of parameters and the same kind and calling convention.
  Its binders receive the parameter types and the result type:

```huc
fn takes_one<F: auto>() -> bool {
    return false;
}

fn takes_one<R: auto, A: auto><fn(A) -> R>() -> bool {
    return true;
}
```

- **One pattern matches one parameter count.** A pattern for every count needs
  packs, which are not designed yet.
- **A local may be inferred.** `let operation: auto = twice;` gives the local
  the function's type.
- **The type queries.** A function type is Basic, relocatable, and copyable,
  and it can be default-initialized, to null (section 5.3).
- **A function type that uses a compiler-only type is compiler-only.**
  `fn(usize) -> meta::Code` is the type of a code builder. A value of that
  type lives only in the compiler, like every compiler-only value
  (section 1.8).

#### 5.12.2 Naming a function as a value

- **A specialization is a function, so its name is a value.** `convert<i32>`
  names one function. The request must fix every binder, with explicit
  arguments or defaults. No call arguments exist to deduce from.
- **A family name alone is not a value.** `convert` names many functions.
- **Naming is not printing.** HUC1 already keeps three steps apart for calls
  (section 1.7). Function values follow the same steps:

| Use of a specialization | What it needs |
|---|---|
| Its name, as a value | The specialization is selected and its type is fixed. No body is prepared. |
| A call in the compiler, by name or through a value | Its evaluation body, as for any compiler call |
| A value or a call that stays in runtime code | The function, printed in HUC0 (section 5.12.5) |

- **A helper that only the compiler uses is never printed.** Compiler code may
  store it in a function value, pass it, call it, and return a plain number.
  Such a helper may use compiler-only types, which could not be printed at all.
- **An ordinary function** has no such steps. It is printed in any case
  (section 1.7).
- **An overloaded name needs a typed destination.** HUC1 allows ordinary
  overloads (section 5.7). Such a name is a value only where a function type is
  expected. The overload with exactly that type is chosen. With no expected
  type, or with no exact match, the use is a diagnostic.
- **A function with a `mut?` parameter has two versions.** Its name, with
  its angle list, is a value where an expected function type picks the
  version. There is no default version (section 5.13.6).
- **Methods.** `Cell<i32>::get` names a method of one specialization. In a
  generic body, `T::method` is resolved when the body is prepared for a
  concrete `T`. A method family is named with its own arguments, as in
  `Type::method<i32>`.
- **Overloaded registration functions.** Each candidate supplies its own
  expected callback type. If one takes a plain callback and another a virtual
  callback, a method name that fits both matches both exactly. If the other
  arguments do not break the tie, the call is ambiguous. Passing an ordinary
  typed local resolves it without a cast (section 5.12.8). So does
  `as<F>(name)` with the wanted type (HUC0 specification section 4.11.11).

#### 5.12.3 A function as a phase argument

A typed binder binds a compiler value of its type (section 1.2). With function
types, that type may be a function type. Its value is known while the body is
prepared: a named function, a virtual slot, or null. For example:

```huc
fn sort_by<T: auto, Less: fn(T*, T*) -> bool>(
    items: mut T*,
    count: usize,
) -> void {
    // ...
    if (Less(items + right, items + left)) {
        // ...
    }
}

fn by_age(left: Person*, right: Person*) -> bool {
    return left->age < right->age;
}

sort_by<Person, by_age>(people, count);
```

- **The call is a call by name.** In the printed function, `Less(...)` is a
  call to `by_age` by name. No function value exists at run time. For an
  ordinary function such as `by_age`, the call is direct and can be inlined.
- **The binder preserves the selected call.** With `Shape::describe` as the
  argument, a virtual binder prints `Shape::describe(pointer)`, which
  dispatches like `pointer->describe()`. A plain binder selects Shape's
  implementation and prints `pointer->Shape::describe()` instead. It is an
  error if that method is abstract in `Shape`. Both use existing HUC0 calls,
  evaluate the receiver once before the other arguments, and need no forwarding
  function. Both need the complete `Shape` at the call. A call through a
  stored plain callback does not, because it only passes the pointer.
- **A binder that holds a cast address.** When the signatures differ only in
  raw pointers (HUC0 specification section 4.11.12), print the named call and
  convert the differing pointer arguments and result with `ptr_as`. Here
  `Window::handle` is not virtual:

```huc
// Handler holds ptr_as<fn(mut u8*, Event*) -> void>(Window::handle).
Handler(target, event);                                // as written
Window::handle(ptr_as<mut Window*>(target), event);    // as printed
```

- **A cast binder that holds an exact implementation.** If `Window::handle` is
  virtual, the same binder holds `Window`'s own version, and the named call
  above would dispatch instead (HUC0 specification section 4.11.6). Print the
  call that names its structure, and convert the receiver in the same way:

```huc
ptr_as<mut Window*>(target)->Window::handle(event);    // as printed
```

- **Why this is right.** It is what a call through the cast value means
  (HUC0 specification section 4.11.12). A printed
  `Window::handle(target, event)` would be a type error in HUC0, because
  `target` is a `mut u8*`. For any other signature mismatch, keep the cast on
  the callee. Staging must not turn an invalid call into a valid call to the
  original function.
- **Identity.** The bound function value is part of the specialization's
  identity, like any other phase argument (section 1.11).
- **The binder's type may use earlier binders,** as `Less` uses `T` above.
- **An `auto` binder may hold a function value too.** When the binder takes a
  value but supplies no callback type, a bare virtual method name supplies the
  slot. A later use cannot change that choice.
- **Targets with no indirect calls.** They accept this form whenever they
  accept the same call written by name. A call that dispatches is an indirect
  call in every form, so the binder does not make it available there.

A parameter and a binder answer different needs:

| | A parameter of function type | A binder of function type |
|---|---|---|
| The function is chosen | At run time | While the code is prepared |
| The call for an ordinary function | Through the stored address | Directly by name |
| Copies of the code | One | One for each function |

**Null is a value, not a callee.** A typed function binder may be null. It can
be stored, passed, or compared. If preparation substitutes a known null value
for the callee of a retained call, the call is a compile-time error. There is
no function or slot to call; do not emit a null call or a run-time check.

```huc
fn maybe<F: fn() -> void>() -> void {
    if1 (F != null) { F(); }
}

fn gated<F: fn() -> void>(run: bool) -> void {
    if (run) { F(); }
}
```

`maybe<null>()` is valid: the arm containing the call is not prepared.
`gated<null>(false)` is an error: a runtime `if` retains both paths, so
preparation checks the call even here. This is substitution, not analysis of
runtime values. A callback parameter loaded at run time can still be null;
calling it is undefined behavior if the call executes
(HUC0 specification section 4.11.4). The same distinction holds for a virtual
slot.

#### 5.12.4 Compiler execution

- **A function's name supplies a value.** In a compiler call, a function name
  is an actual compiler value: it names a declaration, not runtime storage
  (section 1.7.1). A runtime local of a function type supplies an expression,
  like any runtime local.
- **The compiler calls through function values.** A non-null plain value
  identifies a function, not a machine address. A virtual value identifies its
  slot, not an override for a particular object.
- **A plain value keeps its own type.** After `ptr_as` to another function
  type, the type of the value differs from the type of its function. The
  compiler keeps both, and the printer needs both (section 5.12.6).
- **Comparison works.** Like HUC0, compare values of the same type by function
  identity or by virtual slot; either kind can be compared to null.
- **No address.** `ptr_as<usize>` on a function value is an error in compiler
  execution, like the address of any compile-time object (section 4).
- **A call through another type** follows the HUC0 rule
  (HUC0 specification section 4.11.12). When the two types differ only in
  pointers, the call runs, and each pointer still refers to its compile-time
  object. Using a pointer for an object of the wrong type is a diagnostic, as
  after any `ptr_as` (section 4.1).
- **A slot dispatches** on the compile-time object's dynamic type. A plain
  value formed from the same method name calls the selected body, regardless of
  that dynamic type. The evaluator keeps the two kinds distinct, including in
  specialization keys.
- **A function with no HUC body,** such as a C function, can be held, compared,
  and printed (section 5.12.6). It cannot be called in the compiler, under the
  existing rule.
- **A `callconv(c)` function with a HUC body** can be held in a
  `fn [callconv(c)]` value and called through it
  ([C integration during staging](c-integration-staging.md), section 5).
- **The undefined cases are diagnostics** (section 4.1): calling a null
  function value, and calling a function through a type that differs from its
  own type in more than pointers.

#### 5.12.5 Function values that enter the program

A compiler value that flows into runtime code needs an exact HUC0 form
(section 1.9). A function value prints as a function or method name, with a
cast when needed (section 5.12.6). Null is written as `null` in a value
position; using it directly as the callee is covered by section 5.12.3.

```huc
type Filter = fn(i32) -> i32;

fn pick_filter<>(fast: bool) -> Filter {
    if (fast) {
        return quick;
    }
    return careful;
}

let1 filter: Filter = @pick_filter(true);

fn run(value: i32) -> i32 {
    return filter(value);    // printed as a direct call to quick
}
```

- **The choice costs nothing at run time.** The printed program names the
  chosen function directly.
- **A function value that enters the program requests its function.** This is
  the step that needs the function in HUC0 (section 5.12.2). `pick_filter`
  above ran only in the compiler, so it is not printed.
- **The request can fail,** as any runtime request can. A function whose body
  needs the compiler cannot be printed (section 1.7). A value of a
  compiler-only function type cannot enter the program at all (section 5.12.1).
- **A table of functions** built in the compiler can initialize runtime data in
  the same way, one name for each element.

#### 5.12.6 Printing

- **A function type** prints in its HUC0 form, with concrete types.
- **A function value prints as the name of its function.** A specialization
  prints under its concrete name, and an overload prints under the name of the
  chosen function. A method value prints as `Type::method`, with the concrete
  type and the expected callback kind preserved. Null prints as `null`.
- **A cast is printed.** When the type of a plain value is not the type of the
  printed name, the printer writes `ptr_as<F>(name)`, where `F` is the type of
  the value. Without the cast, HUC0 would reject the value, because function
  types do not convert by themselves. Section 5.12.3 gives the rule for calling
  a cast binder. A cast exact implementation prints in the same way: in
  `ptr_as`, HUC0 reads a virtual method name as its implementation
  (HUC0 specification section 4.11.11). A slot is never cast.
- **Preserve the value even without a typed destination.** HUC0 reads a bare
  virtual method name by the place where it stands, and as a slot where nothing
  else decides (HUC0 specification section 4.11.6). So print the bare name of
  an exact implementation only into a destination of its own plain type.
  Anywhere else, print `as<F>(Type::method)` with the type of the value as `F`,
  as in `as<fn(Shape*) -> void>(Shape::describe)`. This is the checked form,
  and it converts nothing (HUC0 specification section 4.11.11). It is also a
  constant initializer of a global (HUC0 specification section 4.11.14). Do not
  emit a wrapper: its address would not be the selected implementation's
  address.
- **A structure with several inits: keep the type of every argument.** HUC0
  chooses the init again from the printed arguments
  ([Declarations and preparation](declarations-and-preparation.md), section
  3.5). So each argument must show HUC0 the type that HUC1 used for the choice.
  That is its type before any conversion to the parameter type. The printer
  applies this to every argument of such a construction. It does not look for
  the smallest set of typed spellings that would select the same init. The rule
  also holds inside an argument: every compiler value that is printed there
  keeps its type. With inits for `u8[1]` and `i32[1]`, and a compiler value `n`
  of type `u8`, `Sink([n])` prints as `Sink([7u8])`. `Sink([7])` would select
  the `i32[1]` init.

  | The argument | How it prints |
  |---|---|
  | An expression of runtime code that has a type, such as a variable | Unchanged |
  | A literal that the source wrote with no type | Unchanged. HUC0 matches it as HUC1 did |
  | A compiler value that is a number | With the suffix of its fixed-width type, such as `7u8`, `-128i8`, or `3u64` for a `usize` with 64-bit pointers. Use `bit_as` for a floating pattern that a literal cannot preserve (section 5.8.3) |
  | A compiler value of type `c8` | As a character literal with two hexadecimal digits, such as `'\x41'`. There is no suffix `c8`, and a bare 65 is an `i32` |
  | A function value whose type is the type of its name: an exact implementation, a slot, or an ordinary function | `as<F>(name)`, with the type of the value as `F` |
  | A plain function value whose type differs from the type of its name | `ptr_as<F>(name)`, as everywhere |
  | A null function value or a null data pointer | `as<T>(null)`, with its type as `T` (HUC0 specification section 4.11.11 and HUC0 specification section 4.10.6) |

  ```huc
  Sink(saved, 0i32);    // `saved` is a variable, so it has its type
  Sink(as<fn [virtual] (Shape*) -> void>(Shape::describe), 0i32);
  ```

  Without this, a bare `Shape::describe` is a tie between an init that takes a
  plain callback and one that takes a slot. A bare `7` is worse: between inits
  for `u8` and `i32`, HUC0 picks `i32` and reports nothing.
- **A structure with one init stays short.** Its parameter types fix each
  argument, so a value of exactly that type prints bare there, as in every
  other typed destination. Printed HUC0 is not written by hand, but people read
  it.
- **Keeping the init is not enough: keep the value too.** A compiler value
  prints bare only where the destination has its type. If the types differ, it
  keeps its suffix, in every destination and not only in an argument. An
  operand of an operator keeps its suffix as well. With `let1 byte: u8 = 0xab;`,
  `(byte << 4) >> 4` is 11 and prints as `(171u8 << 4) >> 4`. The bare numbers
  would give 171, even in a `u8` destination. Take an
  `f32` compiler value made from `0.1`, and one init that takes an `f64`. HUC1
  widens the `f32`, which gives `0.10000000149011612`. A printed `Only(0.1)`
  would let HUC0 read `0.1` as an `f64`, which is another number, and nothing
  would report it. `Only(0.1f32)` keeps the value and its conversion.
  Use a complete floating token, including a point or exponent for a
  decimal value, before appending a suffix. For example, the `f32` value
  of `16777217.0f32` may print as `16777216.0f32`. It widens to 16777216,
  while the unsuffixed `16777217.0` in an `f64` destination gives 16777217.
  `16777216f32` is an invalid token (HUC0 specification section 3.2).
- **A type that is written out must not change `~`.** Without a type, `~v` is
  `-v - 1` (HUC0 specification section 5.2.1). So
  `let n: auto = ~0 + (1 << 64);` is a `u64` that holds 18446744073709551615.
  Print that number after `let n: u64 =`. The old expression would not fit
  there, because `~0` in a `u64` is its largest value.
- **A runtime `take`** stays a `take` in its original result position. Do not
  introduce a temporary that moves extraction ahead of destination cleanup. An
  explicit temporary written by the user keeps its order.

#### 5.12.7 Names in another module's section

A function value can be printed outside the module that named it. Two ways lead
there: the value is a phase argument of another module's family, or it enters
code that is printed in another module's section.

- **A HUC function is safe.** Its name prints in full, so it means the same
  function in every section. Privacy does not get in the way: in a flattened
  program it is per file (HUC0 specification section 2.1).
- **A C function is looked up again.** It prints as its `c::` name, and HUC0
  looks that name up in the C context of the section where it stands. So the
  existing rule for `c::` names in another module's section applies
  ([C integration during staging](c-integration-staging.md), section 2 and 4).
  The name must mean the same function there, with the same link name and
  compatible types. Otherwise the use is a compile-time error.
- **A `static` C function** is never printed outside its own module.
- **The check is made where the value is printed,** not where it was named. A
  value that stays in its own module, or in the compiler, needs no check.

For example, a library module declares the family
`Owned<T: auto, Close: fn [callconv(c)] (T) -> i32>`, and its `drop` calls
`Close`. A program that includes `<stdio.h>` then writes:

```huc
let log: Owned<mut c::FILE*, c::fclose> = adopt(file);
```

The code of this `Owned` is printed in the library's section, and it calls
`c::fclose` there. If the library does not declare the same `fclose`, the
request is an error. A HUC function of your own always works, because its name
prints in full:

```huc
fn [callconv(c)] close_file(file: mut c::FILE*) -> i32 {
    return c::fclose(file);
}

let log: Owned<mut c::FILE*, close_file> = adopt(file);
```

#### 5.12.8 `fn [virtual]` types

The place where a virtual method name stands decides whether it gives an
implementation address or a slot (HUC0 specification section 4.11.6 and
HUC0 specification section 4.11.10).

- **Generic code.** A `[virtual]` function type may use binders, and deduction
  matches it part by part. A plain type and a `[virtual]` type never match each
  other. A pattern such as `fn [virtual] (A) -> R` matches `[virtual]` types
  only.
- **A generic receiver.** The type only
  [selects](declarations-and-preparation.md#21-what-each-stage-allows) the
  structure. A call through it, or a name such as `Window<i32>::read`,
  prepares it. Only then is it known whether the specialization is virtual.
  So two generic structures can refer to each other, and the `impl` below
  is not too late:

```huc
struct Window<T: auto>;
type Slot = fn [virtual] (Window<i32>*) -> i32; // Only selects Window<i32>.

struct Binding<T: auto> {
    let key: i32;
    let handler: fn [virtual] (Window<T>*) -> i32; // Only selects Window<T>.
}

struct [virtual] Window<T: auto> {
    let binding: Binding<T>; // Needs the complete Binding<T>.
    fn [virtual] read(&self) -> i32 { return 42; }
}

impl Window<T: auto> {
    fn press(&self) -> i32 { return self.binding.handler(&self); }
}

fn call(w: Window<i32>*, slot: Slot) -> i32 {
    return slot(w); // Prepares Window<i32>.
}
```

- **Inference without an expected kind.** If `Widget::on_key` names a unique
  virtual method, `let handler: auto = Widget::on_key;` infers its
  `fn [virtual]` type. Abstract methods and leaf overrides follow the same
  rule. A non-virtual method name gives a plain type. Overload selection still
  follows section 5.12.2.
- **As a phase argument.** A typed binder supplies its expected kind like a
  runtime parameter. A slot already held by an inferred local or an `auto`
  binder cannot subsequently bind to a plain parameter. Calling the selected
  value follows sections 5.12.3 and 5.12.4, including the null rules.
- **Entering the program.** Use the same name with the same expected kind in
  HUC0. A named call, an exact callback call, and a slot call must each keep
  their own dispatch behavior (section 5.12.6).
- **Type queries.** They answer as for a plain function type (section 5.12.1).

#### 5.12.9 Left for later

- **Families as phase values.** `map<sum_at>` passes a whole family, and the
  body applies it as `Body<V>(...)`. That is a larger design than passing one
  function.
- **Packs.** A function type over a pack of parameter types, and a pattern that
  matches any parameter count.
- **Deduction from the destination.** Whether
  `let convert_i32: fn(i32) -> i32 = convert;` may pick the specialization from
  the expected type.
- **Function literals.** A function written in place. Staging can already
  generate a named function; a short form needs its own design, and capturing
  variables depends on a function value that carries an object
  (HUC0 specification section 4.11.15).
- **C functions in another module's section.** The printer could declare a
  forwarder in the module that owns the C function, and print its full name
  elsewhere. A generated alias does this for a foreign type
  ([C integration during staging](c-integration-staging.md), section 4). It
  would also let a `static` C function be passed.
- **Reflection.** How the future `meta::` library describes a function type
  and a function value.

### 5.13 A permission that follows the argument

One rule of the runtime language stays as it is, and this section depends
on it: `mut` before a name belongs to the binding and is never part of a
type. Only a pointer type carries a permission, as in `mut T*`. So a
deduced `T` is always a plain type.

#### 5.13.1 The pieces

One line states the design: **`mut?` chooses, a name follows, and a `bool`
computes.** A permission flows from its source to its uses, never backward.

| Written | Where | Means |
|---|---|---|
| `mut? T*`, `&mut? self` | A parameter's own pointer, or the receiver | Chooses: the argument supplies the permission |
| `mut<name> T*` | The same function's parameters, result, and body | Follows: the permission of the parameter `name` |
| `mut<E> T*` | Any type | Computes: `mut<true> T*` is `mut T*`, and `mut<false> T*` is `T*` |
| `meta::is_writable(name)` | The same function | The permission of the parameter `name`, as a `bool` |

**`mut?` on a parameter's own pointer or on a borrowed receiver takes its
write permission from the argument.** The permission is fixed before the
function body is prepared. There is no test when the program runs, and
`mut?` says nothing about null.

```huc
fn find<T: auto>(begin: mut? T*, end: T*, value: T*) -> mut<begin> T* {
    let mut current: mut<begin> T* = begin;

    while (current != end && *current != *value) {
        current += 1;
    }

    return current;
}

let slot: mut Robot* = find(robots, robots + count, &wanted);
let seen: Robot* = find(fixed, fixed + count, &wanted);
```

The first call passes a writable pointer and gets one back. The second
passes a read-only pointer and gets a read-only one. Only `begin` decides
this, and the signature says so. A reader need not look at the other
arguments of a call.

`T` is `Robot` in both calls. The permission never enters `T`.

**No binder is written.** The function has no extra compile-time parameter.
Its name stays `find<Robot>`, in requests and in error messages. The
parameter types already show the permission.

**The spellings.** The two sides of a signature answer two questions. Where
does the permission come from? The `?` marks the source. Which permission
does the result get? `mut<begin>` names it.

- `mut<...>` always holds a value that the compiler knows: a parameter's
  permission or a `bool`. It uses an angle list because HUC uses one for
  every compile-time argument. It also parses without lookahead:
  `mut (T*)*` is already a type, so parentheses would be ambiguous.
- `mut?` is the only form that the caller decides, so it looks different.
  It is one token (section 5.1). It stands only in a parameter list, never
  inside an expression, so it cannot meet the `?:` operator.
- There is one spelling for each job, and no alias.

#### 5.13.2 Two versions of one function

A function with a `mut?` parameter stands for two functions: one where
that pointer is writable, and one where it is read-only. Each is a
**version**.

- **The function must be a generic family.** It has an angle list, which may
  be the empty `<>`: `fn data<>(&mut? self) -> mut<self> T*`. Callers
  still write `buffer.data()`. Without an angle list, `mut?` is an
  error with a hint to add `<>`.
- **So a version is prepared and printed only when it is requested**, as
  for every family (section 1.7). The `<>` makes this
  visible. An ordinary function is always prepared and printed, and that
  rule does not change.
- **The compiler records which version it is.** Each `mut?` parameter
  adds one hidden `bool` to the function's identity
  (section 1.11). It is not a binder: it is not in the
  angle list, and no request can name it.
- **The body is checked for each version**
  (section 1.5). A write through a `mut<name>` pointer
  is an error only in the read-only version.
- **The printed functions are ordinary.** Each has `mut T*` or `T*` in its
  types, and its own name.
- **The limits of a family apply, and nothing more.** Such a method cannot
  be virtual (section 5.11), and `export` is an error,
  because an exported function needs one C name. A `callconv(c)` family
  is allowed, as for any generic function. Its name can supply a C
  callback where the expected C function type selects one version
  (section 5.13.6).
- **No second overload may differ only in that permission.** The function
  already covers both.
- **A forward declaration and its definition must agree** on which
  parameters are `mut?` and on what each `mut<name>` refers to. They
  are compared by parameter position, so the names may differ.

#### 5.13.3 Which version a call picks

Only the `mut?` position decides:

| Argument at the `mut?` position | Version |
|---|---|
| A writable pointer, or a writable object for the receiver | Writable |
| A read-only pointer, or a fixed object for the receiver | Read-only |
| `null` with no type | Read-only |

- **Nothing else has a vote.** Other arguments and the destination of the
  result do not change the choice.
- **Then the call is checked as an ordinary call**, with every permission
  filled in. A value may drop a permission
  (HUC0 specification section 6.8). A runtime expression captured by a
  compiler call must match exactly
  (section 1.7.1).
- **An untyped `null` supplies no pointee type.** `T` must be known from
  another argument or from the request.

**Asking for the read-only version.** Storing the result in a read-only
pointer does not do it. The writable version still runs, and its body may
differ (section 5.13.7). The caller passes a read-only input:

```huc
let seen: Robot* = find(as<Robot*>(robots), robots + count, &wanted);
let view: i32* = as<Buffer<i32>*>(&buffer)->data();
```

#### 5.13.4 `mut<name>`

`mut<name>` is the permission of the parameter `name`. It is short for
`mut<meta::is_writable(name)>`, and the two spellings always behave the
same. It reads the permission; it never changes it.

- **The name** is a pointer parameter of the same function, or `self` for a
  borrowed receiver. That parameter's own permission is `mut?`, `mut`,
  or nothing. The literal forms count as fixed: `mut<true>` is `mut`, and
  `mut<false>` is nothing. No other computed permission may be named. So
  there are no chains and no cycles to resolve.
- **In the result type.** `-> mut<begin> T*`. A header may name a parameter
  only inside `mut<...>`.
- **In another parameter**, also inside another type.
- **In the body.** In a local's type, in a cast, or wherever a type may
  stand.

A parameter that follows must fit the permission that was chosen:

```huc
fn pick<>(&mut? self, other: mut<self> i32*) -> mut<self> i32* { ... }

fixed.pick(&writable_number);   // read-only version; the argument drops
writable.pick(&fixed_number);   // error: other must be writable here
```

The second call is rejected. `other` promises the permission of `self`, and
`&fixed_number` cannot give it. The caller who wants this call passes a
read-only receiver (section 5.13.3).

The same rule keeps a read-only pointer out of a writable slot:

```huc
fn store<>(slot: mut (mut<p> i32*)*, p: mut? i32*) -> void {
    *slot = p;
}

let fixed: i32 = 5;
let mut number: i32 = 0;
let mut held: mut i32* = &number;

store(&held, &fixed);       // error
```

`&fixed` picks the read-only version. Its `slot` is a `mut (i32*)*`, and
`&held` does not fit that type.

**A function over two inputs.** A function that needs the permission common
to two arguments gives each one `mut?` and computes the result:

```huc
fn either<T: auto>(first: mut? T*, second: mut? T*, use_first: bool)
        -> mut<meta::is_writable(first) && meta::is_writable(second)> T*
```

This costs up to four versions (section 5.13.10). Functions that follow one
input do not pay for it.

#### 5.13.5 Receivers

A borrowed receiver may be `&mut? self`. One method then replaces a
pair. Without it, a structure needs two methods with the same body:

```huc
fn data(&self) -> T* { ... }
fn data_mut(&mut self) -> mut T* { ... }
```

With `&mut? self` it has one. This method replaces both; an ordinary
`data` beside it would be an error, because an overload set and a family
cannot share a name:

```huc
struct SmallVector<T: auto> {
    ...

    fn data<>(&mut? self) -> mut<self> T* {
        if (self.using_heap()) {
            return self.heap_values.values;
        }

        return ptr_as<mut<self> T*>(&self.inline_values[0]);
    }
}
```

The two angle lists do different jobs:

- **`<T: auto>` on the structure** declares `T`. Every method may use it.
- **`<>` on `data`** declares no binder. It makes `data` a method family,
  so its versions are prepared on request (section 5.13.2).

The receiver has no rule of its own. A writable object counts as a writable
pointer, and a fixed object as a read-only one:

```huc
let mut scores: SmallVector<i32> = ...;
let limits: SmallVector<i32> = ...;

let a: mut i32* = scores.data();    // &mut self, returns mut i32*
let b: i32* = limits.data();        // &self, returns i32*
```

`T` is `i32` from the type of the object. The object's permission then
picks the version. HUC0 gets two ordinary methods, or one if only one is
requested.

Only a borrowed receiver takes `?`. An owned receiver, `self` or
`mut self`, has a binding `mut`, which is not part of a type.

#### 5.13.6 The name as a function value

Two steps stay separate:

1. **The angle list fixes the family's ordinary arguments.** A family name
   alone is not a value (section 5.12.2). So the name
   is written with its angle list, also when that list is empty: `data<>`.
2. **The expected function type picks the version.** The name is a value
   only where a function type is expected, as for an overloaded name.

```huc
let reader: fn(Buffer<i32>*) -> i32* = Buffer<i32>::data<>;
let writer: fn(mut Buffer<i32>*) -> mut i32* = Buffer<i32>::data<>;

let unknown: auto = Buffer<i32>::data<>;  // error: no expected function type
```

A direct call still reads `buffer.data()`.

The compiler does not try every version. It reads each `mut?`
permission from the matching parameter of the expected type, forms that one
signature, and checks that the two types are exactly equal.

There is no default. A direct call chooses its version from the receiver. A
stored value cannot do that, and the versions may behave differently. So no
single version stands for "the call". `as<F>(name)` with the wanted type
also selects one (HUC0 specification section 4.11.11).

#### 5.13.7 A test in the body

`meta::is_writable(name)` gives the permission of a pointer parameter or
a borrowed receiver, as a `bool`. It is known while the body is prepared, so
`if1` may use it:

```huc
fn clear_or_count<>(&mut? self) -> usize {
    if1 (meta::is_writable(self)) {
        self.reset();
    }

    return self.size;
}
```

It follows `meta::is_expr_param` (section 1.7.1): its
operand is a parameter's name, it reads no value, and it is resolved before
printing. For a parameter with a fixed permission, it is a constant. In a
header it may stand only inside `mut<...>`.

Code that wants two wholly different bodies can still write two overloads,
one for `T*` and one for `mut T*`. A writable argument already prefers the
`mut T*` overload, as an exact match
(section 5.7).

#### 5.13.8 `mut<E>` with a `bool`

`mut<E>` takes any compile-time `bool`. It is computed, never deduced, and
never solved backward. The main use is a structure over both permissions:

```huc
struct Slice<T: auto, W: bool> {
    let first: mut<W> T*;
    let count: usize;

    fn at(&self, index: usize) -> mut<W> T* {
        return self.first + index;
    }
}
```

Without it this takes two structures with the same methods. Here `W` is the
structure's own binder. A field has no argument to follow, so the
structure's name must say which permission it holds:
`Slice<i32, true>` or `Slice<i32, false>`.

A function that takes a `Slice<T, W>` deduces `W` as it deduces any family
argument (section 1.2). A `mut<W>` in a pointer
parameter deduces nothing; `mut?` is the form that chooses.

**When a permission is resolved.** Two moments are kept apart:

- **The `mut?` version is chosen before the body is prepared.** The
  header's `mut<name>` forms follow from that choice.
- **A computed permission is evaluated when the type that holds it is
  prepared.** For a local, that is when its declaration is reached. So the
  expression may use a `let1` declared above it, and compile-time effects
  keep their source order.

```huc
fn fill<>(target: mut? i32*) -> void {
    let1 wide: bool = meta::is_writable(target);
    let cursor: mut<wide> i32* = target;   // evaluated here, not earlier
    ...
}
```

#### 5.13.9 Where each form is allowed

| Form | Allowed | Not allowed |
|---|---|---|
| `mut?` | A parameter's own pointer or a borrowed receiver, in a function with an angle list | A result, a field, a global, a local, a function type, inside another type |
| `mut<name>` | The same function's parameter types, result type, and body | Anywhere outside that function |
| `mut<E>` | Any type, including a type passed as a phase argument | A specialization pattern in a declaration |

A specialization pattern has only two forms: `mut` or nothing. Code
that must match both kinds of pointer writes two specializations.
So selection still compares structure only
(section 1.3).

`mut?` in a result type is an error, because a result has no argument of
its own. The message says to name the input that the result follows, for
example `mut<self>`.

A local needs no `mut?`. Plain `auto` keeps the whole pointer type,
and `auto*` asks for a read-only pointer (section 5.2.1).

#### 5.13.10 The cost

- Each `mut?` parameter doubles the possible versions: two for one
  such parameter, four for two. Only requested versions are printed.
  Their bodies often produce the same machine code.
- A function that only reads should take `T*`. Then one function serves
  both kinds of caller. Nothing changes for code that does not
  write `mut?`.

#### 5.13.11 Printing

The printer writes `mut T*` or `T*`. The versions get distinct names, as
the targets of overloads do (section 5.7). The scheme for these names is
not fixed yet; it belongs with the names of overload targets. No
`mut<...>` and no `meta::is_writable` reaches HUC0.

#### 5.13.12 What is left out

| Left out | Why |
|---|---|
| A `bool` binder deduced from a pointer's permission, as in `fn f<W: bool>(p: mut<W> T*)` | It adds a parameter to every header, request, and error message; `mut?` gives the same result without one |
| `mut<...>` in a specialization pattern | Two specializations already do it, and selection stays structural |
| A plain `T*` parameter that follows the argument by default | Every reading function would get two versions without asking |
| Several arguments that choose one permission together | A reader could not tell from the signature which argument controls the result; `mut?` on each and a computed result says it openly |
| A default version for a function's name used as a value | No version stands for the call, and the versions may behave differently |

### 5.14 `type_of`

`type_of(expression)` is a type: the type of the expression. Asking for a
type initializes nothing. So it is the type that a local with `auto` would
get, but the operand need not be usable as an initializer.

```huc
let first: auto = make_item();
let mut second: type_of(first);          // same type, default-initialized

fn total<P: auto>(items: P, count: usize) -> f64 {
    let mut scratch: type_of(*items);    // the pointee, with no extra binder
    ...
}
```

- **The operand is not evaluated.** It makes no call, copy, or `take`, and
  prints no code.
- **Only its type is worked out.** Names are looked up, overloads are
  chosen, and binders are deduced. The rules for using the value are not
  applied. With `p: File*` and a `File` that cannot be copied,
  `type_of(*p)` is `File`, although `let x: auto = *p;` is an error.
- **A call needs only its declared result.** `type_of(make<T>())` selects
  the specialization and reads its result type. It prepares no body and
  requests no printed function, as for a function's name used as a value
  (section 5.12.2).
- **Compile-time parts of the operand run as they do anywhere.** A phase
  argument or an `@` in the operand is evaluated in the usual way, once.
  The type may depend on it: with `fn make<N: usize>() -> u8[N]`,
  `type_of(make<@next_count()>())` runs `next_count` once and never runs
  `make`. A change that `next_count` makes to compiler state comes from
  the written `@`, not from `type_of`.
- **It uses the operand's type, never its value.** So an expression built
  only from it is known to the compiler, also when the operand is a
  runtime local. In `@report(size_of<type_of(x)>())`, `report` receives a
  `usize` value, not a captured expression
  (section 1.7.1).
- **An operand of literals only gives its default type.** `type_of(1)` is
  `i32`, `type_of(1 << 31)` is `i64` and `type_of(1 << 63)` is `u64`. With a
  suffix the type is fixed: `type_of(3usize)` is `u64` with 64-bit pointers.
- **It is known during preparation.** A parameter's type is known then,
  even though its value is not (section 1.7). For an
  expression-bound parameter, it is the represented type
  (section 1.7.1).
- **It may stand in a body wherever a type may**, including a phase
  argument, as in `is_same<type_of(value), i32>()`.
- **It may not stand in a declaration's header or in a field or global.**
  This covers parameter types, result types, and binder types. The
  restriction is for the first version.
- **An operand with no type of its own is an error:** `null`, a family
  name, or an overloaded function name.
- **The result is a plain type.** A type never carries a binding's `mut`
  (section 5.13). For a writable
  local `count: i32`, `type_of(count)` is `i32`.

It takes an expression, so it uses parentheses. The layout and property
queries take a type in angle brackets (section 5.3).

The printer writes the type. `type_of` does not reach HUC0.

**Left for later.** `type_of` in a function's header. A later version may
allow a result type to name the parameters, as in
`fn first<P: auto>(items: P) -> type_of(*items)`. That replaces most uses of
an `auto` result. But the result type is then known only at each
specialization.

### 5.15 Declarations that HUC1 adds to a structure

HUC0 adds no `init` and no `copy` to a structure. A structure there has
exactly the functions that its text declares
(HUC0 specification section 4.6). HUC1 is written by hand, so it adds the
usual ones:

> When a structure of HUC1 source completes, HUC1 adds up to three
> declarations to it. From then on they are ordinary declarations, and
> only HUC0 rules apply to them.

| Declaration | Text | Rules |
|---|---|---|
| Fieldwise init with parameters | `fn [fieldwise] init(&mut self, a: A, b: B);` | Section 5.15.1 |
| Default init | `fn [fieldwise] init(&mut self);` | Section 5.15.1 |
| Fieldwise copy | `fn [fieldwise] copy(&self) -> T;` | Section 5.15.2 |

A **fieldwise init** is an `init` marked `[fieldwise]`. Each parameter
initializes the field of the same name
(HUC0 specification section 4.6). A **fieldwise copy** is a `copy`
declaration marked `[fieldwise]`. It copies the base part and then each
field (HUC0 specification section 6.6). Both are HUC0 declarations, so an
author may also write them.

```huc
struct Point {
    let x: i32;
    let y: i32;
}
let point: Point = Point(1, 2);  // the added init; there is no Point()

struct Options {
    let limit: i32 = 8;
    let mut used: i32;
}
let mut options: Options;        // the added default init: used = 0
let other: Options = Options(3); // the added init with one parameter
```

#### 5.15.1 The inits

HUC1 adds inits only to a structure that declares no `init` and no
Advanced `[noinit]` field:

- **A declared `init` stops both.** A fieldwise init that the author
  wrote is a declared `init` like any other.
- **An Advanced `[noinit]` field stops both.** An added init would leave
  that field unbuilt, and the next cleanup of the structure would destroy
  a value that is not there. So the structure writes its own `init`,
  which builds the field (HUC0 specification section 4.9.8). An array of
  an Advanced type counts as Advanced, however deeply it is nested, so a
  field of type `File[2][3]` counts too.

**The fieldwise init with parameters** is added when the structure has no
base. A field of a non-relocatable type does not stop it: a call builds
each argument in its field, so nothing is relocated
(HUC0 specification section 4.6).

Its text follows from the fields:

- one parameter for each named field that has no declaration initializer
  and no `[noinit]`, in declaration order;
- each parameter has the name and the type of its field;
- no parameter has `mut`, as in every fieldwise init;
- an unnamed padding field gets nothing.

**The default init** takes no arguments. So it is added only when it can
deal with every field by itself. Both of these must hold:

- every named field is of one of the three kinds in the table below;
- the base part, if any, can be default-initialized. An `init` of the
  base with no arguments is enough, also when the base is abstract:
  building the part makes no separate base value.

| A named field that | What the default init does with it |
|---|---|
| Has a declaration initializer | It uses that initializer |
| Is marked `[noinit]` | It leaves the field alone, because the field asks for no value. Such a field is Basic here: an Advanced one stops both inits |
| Is mutable and can be default-initialized where it stands | It default-initializes the field |

For a mutable enum field with no initializer, the last row applies
only if zero has a name. The same test applies through arrays. An
explicit initializer or `[noinit]` uses its own row.

Any other field stops the default init, because it needs a value from an
argument:

- a fixed field with no initializer;
- a mutable field whose type cannot be default-initialized;
- a mutable field that `pack` leaves under-aligned, when its default
  would run an `init`. The packed structure below shows it.

Its text is always `fn [fieldwise] init(&mut self);`.

- **The two may be one function.** When the first init would have no
  parameters, HUC1 adds it once.
- **A call selects by the number of its arguments.** The two added inits
  differ in that number (HUC0 specification section 7.5).
- **A structure with a base gets at most the default init.** `init` is
  not inherited, so `Circle(...)` uses only the inits of `Circle`
  (HUC0 specification section 4.10.9).
- **An abstract structure gets its inits by the same rules.** They are
  usable only in a base entry.
- **When a condition fails, that init is not added.** That is not an
  error, and the other init is still added when its own conditions hold.
  The structure can write an `init` of its own.
- **A field of a non-relocatable type gets its parameter.** For
  `struct Owner { let id: i32; let link: SelfLinked; }` HUC1 adds
  `fn [fieldwise] init(&mut self, id: i32, link: SelfLinked);`. So
  `Owner(1, SelfLinked(8))` builds the link in its field, in every place
  (HUC0 specification section 6.13). An existing value as the argument
  needs a relocation, and that is an error at the call.
- **Both added inits are fieldwise inits.** So a global of a Basic
  structure that is built through one of them is data, when its arguments
  and the fields that the init fills in by itself are constant
  (HUC0 specification section 2.2.2).

**A packed structure.** For the default init, the type of a field is not
always enough. `pack` can leave a field *under-aligned*: its place in the
structure is less aligned than its type asks for. HUC0 lets no `init` run
on such a field, because an `init` sees the address of what it builds
(HUC0 specification section 4.9.5). The default of a field of a structure
type is a call of that type's `init`. So HUC1 leaves the default init out
there. Otherwise the structure would hold an error that nobody wrote.

Alignment is a fact of the target. The example assumes a target where
`align_of<Inner>()` is larger than 1, as it is on most targets, and where
`align_of<Flags>()` is 1:

```huc
struct Inner {
    let mut n: i32;
}

struct Flags {
    let mut bits: u8;
}

struct [pack(1)] Record {
    let tag: u8 = 0;
    let mut inner: Inner;            // at offset 1: under-aligned
}

struct [pack(1)] Header {
    let tag: u8 = 0;
    let mut flags: Flags;            // at offset 1: aligned
}

let a: Record = Record(Inner(7));    // the added init with one parameter
let mut b: Record;                   // error: there is no Record()
let mut c: Header;                   // the added default init
```

- **`Inner` and `Flags` get both inits.** Nothing in them is packed.
- **`Record` gets `fn [fieldwise] init(&mut self, inner: Inner);`.**
  An argument for an under-aligned field is built at an aligned address
  first (HUC0 specification section 4.9.5). So `Inner(7)` is not built in
  the field. It is copied into the field as a Basic value, which HUC0
  allows.
- **`Record` gets no default init.** It would run `Inner()` on the field.
  So `is_default_initializable<Record>()` is `false`.
- **`Header` gets both inits.** Its field is not under-aligned, so
  `Flags()` may run there. Being packed does not stop an init. Running
  an `init` at an under-aligned address does.
- **The answer follows the target.** Where `align_of<Inner>()` is 1, the
  field of `Record` is not under-aligned either. `Record` then gets its
  default init too, and the query is `true`.
- **Only a default that runs an `init` counts.** That is the default of a
  field whose type is a HUC structure, or an array of them. A scalar or a
  pointer is zeroed with a plain store, which may be unaligned. So such a
  field does not stop the default init.
- **The author's own text is checked as in HUC0.** On the assumed
  target, a written `fn [fieldwise] init(&mut self);` in `Record` is an
  error. So is the field `let mut inner: Inner = Inner(7);` there. A
  declaration initializer is the author's text, and no init is left out
  because of it. The message names the field.

**An author may write a fieldwise init too.** The rules are those of
HUC0 (HUC0 specification section 4.6). The parameters need not be the
ones that HUC1 would pick. Each one names a field of the structure
itself, and they stand in the order of the fields. Each of these fields
is declared above the init, because a name is used only below its
declaration
([Declarations and Preparation](declarations-and-preparation.md),
section 3.1). This init takes `limit` and leaves `used` out:

```huc
struct Options {
    let limit: i32 = 8;
    let mut used: i32;

    fn [fieldwise] init(&mut self, limit: i32);
}
```

- **`Options(5)` sets `limit` to 5,** and `used` gets its default, zero.
- **`Options()` is an error.** A written fieldwise init is a declared
  init. So HUC1 adds neither of its two inits.
- **In a generic structure it is checked for each specialization,** when
  the types of its fields are known.

**An author who needs a global to be data writes a fieldwise init.** An
ordinary `init` gives a runtime initializer, also when it only stores its
parameters. An optimizer may still turn such a global into data. But only
a fieldwise init makes that sure, and only then may the global stand in a
build with no `main` (HUC0 specification section 2.2.2).

#### 5.15.2 The fieldwise copy

HUC1 adds `fn [fieldwise] copy(&self) -> T;` when all of these hold:

1. the structure is Advanced without counting this declaration;
2. it declares no `copy`, in either form;
3. it is not marked `[nocopy]`, and not explicitly marked `[norelocate]`;
4. it declares no `drop`;
5. every named field supports copying, and the base part, if any, can be
   copied in place. So the added declaration is valid
   (HUC0 specification section 6.6, HUC0 specification section 4.10.11).

| Condition | Why it is there |
|---|---|
| 1 | A `copy` declaration makes a structure Advanced. A Basic structure is copied by an ordinary binding already, and it stays Basic |
| 2 | The structure has its `copy` |
| 3 | `[nocopy]` forbids every `copy`. An explicitly `[norelocate]` structure depends on its own address, and copying its fields would copy that state |
| 4 | A `drop` usually releases something that the fields only name (section 5.15.3) |
| 5 | In HUC0, a fieldwise copy with a part that cannot be copied is an error |

- **An abstract structure follows the same list.** HUC1 adds the
  declaration to the abstract structure itself. There it only lets a
  derived structure copy the part (HUC0 specification section 4.10.11).
- **A structure that is non-relocatable only through a field may still
  get one.** The fieldwise copy copies that field in place
  (HUC0 specification section 6.13).
- **When a condition fails, nothing is added,** and that is not an error.
  The ordinary rules then decide. A Basic structure is still copied, and
  a `copy` that the structure declares is still used. Any other structure
  has no `copy`, so a `copy` expression on it is rejected. Attach
  [note-member-unavailable](../huc0/diagnostics.md#note-member-unavailable)
  to [err-copy-unavailable](../huc0/diagnostics.md#err-copy-unavailable)
  and identify which condition failed.
- **The author stays responsible for what the fields mean together.** A
  structure with a pointer into the buffer of another field can meet the
  five conditions. Its added `copy` would leave the pointer of the new
  object aimed at the original. Such a structure writes its own `copy`,
  or it is marked `[nocopy]`
  ([HUC0 value-semantics guide](../huc0/value-semantics.md), section 6.4).

#### 5.15.3 A structure with a `drop`

A written `drop` stops the added `copy`. That is condition 4. If cleanup
closes a handle or frees a buffer, copying the handle or the pointer is
not enough: both objects would release it. Nothing in the `drop` says how
to get a second one. So such a structure has no `copy` unless it declares
one, and the owner needs no `[nocopy]` for that.

Some `drop` methods are correct for a field-by-field copy: one that wipes
its own bytes, one that reports the end of each object, or an empty
virtual one. The author then declares the copy:

```huc
struct SecretKey {
    let mut bytes: u8[32];

    fn [fieldwise] copy(&self) -> SecretKey;

    fn drop(&mut self) -> void {
        wipe(&self.bytes[0], 32);
    }
}

let session: SecretKey = copy master;   // two keys; each is wiped once
```

The declaration is HUC0, and it carries HUC0's promise: after the fields
were copied, the two objects are independent, and this `drop` is correct
for each of them (HUC0 specification section 6.6).

- **Each structure decides for itself.** A derived structure with its own
  `drop` declares its own copy. A derived structure with no `drop` is
  judged by the five conditions again: the `drop` of its base does not
  count against it.
- **An abstract base with a virtual `drop`.** Such a base often writes an
  empty `drop`, only to make destruction dynamic. It declares
  `fn [fieldwise] copy(&self) -> Base;` beside it. HUC1 can then add the
  declaration to a derived structure, and that copy copies the base part
  in place.
- **The author can ask for more than HUC1 adds.** A written fieldwise
  copy is also valid in a structure whose fields are all Basic, and in an
  explicitly `[norelocate]` structure
  (HUC0 specification section 6.6). HUC1 adds it to neither by itself.
- **`[fieldwise]` on `drop` is an error,** like any attribute in a place
  where it does not apply.

A generic structure guards the declaration as it guards a written `copy`
(section 5.3):

```huc
struct Logged<T: auto> {
    let mut value: T;
    let log: mut Log*;

    if1 (is_copyable<T>()) {
        fn [fieldwise] copy(&self) -> Logged<T>;
    }

    fn drop(&mut self) -> void {
        self.log->note("destroyed");
    }
}
```

`Logged<i32>` can be copied, and `Logged<File>` cannot. Without the `if1`,
`Logged<File>` would be an error, because its field cannot be copied.

**One limit.** No query asks whether the part of an abstract base can be
copied in place. `is_copyable` is false for every abstract structure. So a
guard for such a base names the condition that the base itself used, such
as `is_copyable<T>()` for its field. A query for it is left for later
(section 5.11).

#### 5.15.4 When, and to which structures

- **When the structure completes.** The conditions need the types of the
  fields. In a packed structure the default init also needs the layout,
  which is a fact of the target, as `align_of<T>()` is (section 5.3).
  Each specialization of a generic structure is decided on its own.
- **Apply this rule to every prepared HUC1 structure**, including those
  inserted by generated text. Standalone HUC0 never adds declarations.
- **Afterward they are ordinary declarations.** A constructor call selects
  among the inits by HUC0 specification section 7.5. A global is tested by
  HUC0 specification section 2.2.2. The evaluator runs an added init or
  `copy` as it runs a written one. Nothing remembers that HUC1 added them.

#### 5.15.5 The queries

At completion, `is_copyable<T>()` and `is_default_initializable<T>()`
see the added declarations. Only the former allows an early answer
(section 5.3).

| Query | True for a structure when |
|---|---|
| `is_copyable<T>()` | It is not abstract, and it is Basic or has a `copy` declaration, written or added |
| `is_default_initializable<T>()` | It is not abstract, and it has an `init` with no arguments, written or added |

The second query asks for the `init`, and not for the fields. So it is
`false` for the packed `Record` of section 5.15.1 on a target where the
field of `Record` is under-aligned, although the type of each of its
fields can be default-initialized.

`is_basic<T>()` and `is_relocatable<T>()` do not depend on what HUC1 adds.
HUC1 adds a `copy` declaration only to a structure that is Advanced
already.

#### 5.15.6 Printing

The printer writes each added declaration explicitly in every structure
definition. HUC0 can therefore check the following example on its own.

```huc
struct Packet {
    let tag: i32;
    let payload: HeapText;
}

struct Options {
    let limit: i32 = 8;
    let mut used: i32;
}
```

The generated HUC0 includes the added declarations.

```huc
struct Packet {
    let tag: i32;
    let payload: HeapText;

    // generated
    fn [fieldwise] init(&mut self, tag: i32, payload: HeapText);
    fn [fieldwise] copy(&self) -> Packet;
}

struct Options {
    let limit: i32 = 8;
    let mut used: i32;

    // generated
    fn [fieldwise] init(&mut self, used: i32);
    fn [fieldwise] init(&mut self);
}
```

- **Where.** At the end of the structure body, as one group with no
  blank line inside. So every field stands above the added inits, as a
  fieldwise init needs. The order is: the fieldwise init with
  parameters, the default init, the fieldwise copy.
- **Keep every added declaration**, including unused ones. An ordinary
  method of a specialization appears only on runtime demand.
- **Spelling of an added init.** The attribute, the full signature, and
  a semicolon. The default init is `fn [fieldwise] init(&mut self);`.
- **Spelling of a written init.** Preserve the attribute and split
  ordinary definitions into declarations and `impl` bodies. The
  printer never adds `[fieldwise]` to a written init, also when that
  init only stores its parameters. So the printer compares no names.
- **A comment.** One line, `// generated`, stands before the group. It has
  no meaning for HUC0, like the comment before a printed specialization
  ([Declarations and Preparation](declarations-and-preparation.md),
  section 3.5). The test for a constant initializer reads the attribute
  of an `init`, and never this comment. A file with the comment removed
  is the same program.
- **A default stays beside its field.** A field with a declaration
  initializer gets no parameter, and its default is not repeated.
- **Layout.** An init that fits on one line prints on one line. A list
  that wraps has one parameter on each line
  ([formatting guide](../formatting.md)).
- **Type attributes and calls.** `[nocopy]` and `[norelocate]` stay on
  the definition. HUC0 chooses the init again for `Packet(7, text)`.
  Keep the selected init and preserve the argument types (section 5.12.6).
  An unused ordinary init of a generic structure need not be printed.

**Every printed structure contains fields and declarations only.**
Move even a one-line source method or static function into an `impl`.
Keep its forward in the structure, or in an `impl` once any late
signature types are visible. Preserve required attributes and put
constructor entries with the definition. A fieldwise init, a fieldwise
copy and an abstract method remain complete at their semicolons.
An ordinary inline body follows the structure and its dependencies.
Queued method bodies appear at the end of the requesting file's output
([Declarations and Preparation](declarations-and-preparation.md),
section 3.5).

This generic structure is used with three sets of arguments:

```huc
struct Entry<K: auto, V: auto> {
    let key: K;
    let value: V;
}
```

`Text` has a `copy` method. `File` has a `drop` and no `copy`. The program
uses `Entry<i32, f64>`, `Entry<i32, Text>`, and `Entry<i32, File>`:

```huc
// struct Entry<i32, f64>
struct __huc_entry_i32_f64 {
    let key: i32;
    let value: f64;

    // generated
    fn [fieldwise] init(&mut self, key: i32, value: f64);
}

// struct Entry<i32, Text>
struct __huc_entry_i32_text {
    let key: i32;
    let value: Text;

    // generated
    fn [fieldwise] init(&mut self, key: i32, value: Text);
    fn [fieldwise] copy(&self) -> __huc_entry_i32_text;
}

// struct Entry<i32, File>
struct __huc_entry_i32_file {
    let key: i32;
    let value: File;

    // generated
    fn [fieldwise] init(&mut self, key: i32, value: File);
}
```

| Specialization | What the added lines show |
|---|---|
| `Entry<i32, f64>` | No `copy` line. Both fields are Basic, so the type is Basic, and a binding copies it |
| `Entry<i32, Text>` | A `copy` line: `copy` works. No parameter has `mut`: the type of the field says that it is Advanced, and a call builds the argument in the field |
| `Entry<i32, File>` | No `copy` line. The type is Advanced, and it cannot be copied |

`Entry<i32, SelfLinked>` would get its init too, with `value: SelfLinked`,
and a `copy` line, because `SelfLinked` declares a `copy`
(HUC0 specification section 6.13).

## Appendix A: Consolidated example

```huc
module demo.main;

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
}

fn choose<T: auto, Greater: bool = true>(mut left: T, mut right: T) -> T {
    if1 (Greater) {
        if (left > right) {
            return left;
        }
        return right;
    } else {
        if (left < right) {
            return left;
        }
        return right;
    }
}

fn main() -> i32 {
    let mut first: Widget = Widget(7);
    inspect(&first);

    let mut second: Widget = first;
    let independent: Widget = copy second;

    let a: i32 = 3;
    let b: i32 = 5;
    io::println(choose<i32, true>(a, b));
    io::println(@choose<i32, false>(3, 5));

    consume(second);
    inspect(&independent);
    return 0;
}
```

At the end of `main`, `independent` is destroyed. The value from `second`
was destructively relocated into `consume` and destroyed there. `first` and
`second` are inactive and receive no cleanup.
