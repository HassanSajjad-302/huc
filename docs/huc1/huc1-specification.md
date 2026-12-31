# HUC1 Language Specification

HUC1 adds generics, compiler calls and code generation to
[HUC0](../huc0/README.md). This specification describes the
language design. The HUC1 compiler is planned.

The [grammar](huc1.ebnf), [declaration rules](declarations-and-preparation.md),
and [C staging rules](c-integration-staging.md) are normative companions.
The [compilation model](compilation-model.md) explains identities and compiler
state. Section 5 collects the HUC1-only additions to runtime syntax and checking.

## 1. Staging rules

### 1.1 Source levels and preparation

The HUC1 compiler resolves specializations and runs compile-time
code. Its output is one readable HUC0 file with module sections.
The HUC0 compiler checks that file with the same parser it uses
for handwritten code and lowers it to LLVM IR.

```text
HUC1 source
    |  select declarations, prepare bodies, run compiler calls
    v
HUC0 source
    |  check and lower
    v
LLVM IR -> object files -> executable
```

The number in a keyword describes where the construct is available.
It does not count compiler passes.

| Form | Examples | Meaning |
|---|---|---|
| Forms shared with HUC0 | `fn`, `struct`, `let`, `if` | Usable in the program and in compiler calls |
| Generic families | `fn f<T: auto>`, `struct S<T: auto>`, `let v<T: auto>` | Selection fixes the declaration. Preparation follows section 1.5 |
| Compiler storage and imports | `let1`, `import1` | Compiler bindings and dependencies, erased from HUC0 |
| Builders | `fn1`, `#`, `$` | Capture operands, construct fragments and insert code |
| Compiler interface | `meta::Args`, `meta::Block`, `meta::Name`, `meta::Code`, `meta::error` | Available in every HUC1 file without an import (section 2.1) |
| Standard library | `std::String`, `std::StringView` | Compiler-supplied module available through an import (section 5.1) |
| Compile-time control flow | `if1`, `for1`, `while1` | Select or repeat code during preparation |

**Selection** chooses a declaration. A use that needs a specialization
is a **request site**. Selecting a declaration may require only its
signature. [Section 1.5](#15-deferred-bodies) says when a body is needed.

**Preparation** resolves a body in source order before the call
arguments are bound. It selects `if1` arms, runs `@` expressions,
inserts code and checks the result. A call in `if (false)` can
still require a program body. An unselected `if1` arm requests nothing.

- The printer writes a **program body** as HUC0. The program supplies
  the parameter values when it runs.
- A **compiler body** belongs to one compiler call. The compiler
  prepares it privately and runs it with that call's arguments.

The same `fn` can supply both bodies. A `let` can live entirely
inside a compiler call. A `let1` provides storage during preparation.
See [three uses of one function](declarations-and-preparation.md#35-requests-preparation-and-printing).

An `@` expression asks for a compiler result. Only `#` calls a builder
(`fn1`). A builder can capture an operand, substitute it into a
fragment and return that fragment. Its caller can save the fragment
or insert it immediately (section 3).

**Printing** removes imports, numbered constructs, `@`, `#`, `$`
substitutions, name literals, unresolved binders and compiler handles.
Each generic use has a concrete HUC0 spelling. Built-in casts like
`as<T>` and `ptr_as<Target>` and layout queries take type operands.
These forms do not request a generic specialization.

### 1.2 Uniform generic families

A **family** has one primary declaration and can have partial and
full specialization declarations. The first angle list declares
**binders**. The second, when present, gives a **specialization
pattern**. A request supplies **angle arguments** explicitly,
by deduction or by default.

```huc
fn scale<T: auto, Factor: i32>(x: T) -> T { return x * Factor; }
let a: i32 = scale<i32, 3>(7);
```

Here `scale` is the family. Its binders are `T` and `Factor`.
The angle arguments are the type `i32` and the value `3`.
The parameter is `x`. The call argument is `7`.
`scale<i32, 3>` is a **specialization** even when the primary
supplies its body. A [version](#5132-two-versions-of-one-function)
records the permissions chosen for `mut?` parameters.

Structures, functions, builders and variables share the selection
rules. Functions declared with `fn` take values. Builders declared
with `fn1` [capture expressions](#171-values-and-captures).
A builder body is always deferred. Only for a builder, omitting
the angle header means `<>`. Thus `fn1 f()` and `fn1 f<>()`
declare the same primary.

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

Full specializations have an empty first list and a concrete pattern.
Only a family whose sole binder is a list admits the
[empty pattern](#specialization-patterns).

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

Write a binder as `Name: auto` or `Name: Type`, with a default where
permitted. A binder has no writable slot. Reject `mut` on its name.
`T: auto` binds a compiler entity whose kind is inferred from its uses; a binder
used in a type position must hold a type. A typed binder such as `Count: usize`
binds an [eligible value](#values-in-angle-brackets) of that type.
For a function type such as `Less: fn(T*, T*) -> bool`, the binder holds
a named function, a virtual slot or null (section 5.12.3).
A [list binder](#variadic-families) accepts zero or more entries.
Only primaries may give trailing defaults to the leading binders.

For `fn`, `struct` and `let`, an angle header after the name defers the
declaration. The first list always declares binders as `Name: Type`.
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

A call to `fn` or `fn1` takes at most one angle list. Omit it when
deduction and defaults supply all the binders. Thus `answer()` and
`answer<>()` select the same zero-binder primary. Report any binder
that remains undetermined.

**Deduce from the primary's parameter types.** Angle arguments fill
the leading binders from the left. Deduction and defaults supply
any missing leading binders. A [list binder](#deducing-a-list) takes
all remaining angle arguments together. When deducing its entries,
use the same matching rules as for a named `T: auto` or an
[unnamed `auto`](#521-auto-inside-the-type-of-a-let) in a `let`.

First collect deductions from operands with types of their own.
These include a [function value](#5122-naming-a-function-as-a-value)
whose expanded header leaves no permission to choose. Use the
known types to resolve literals, untyped `null` and names that need
an expected type, even when a later operand supplies the context.
Apply literal defaults only where context is still missing.
Keep the written order of compiler effects. Never run an explicit
`@` again to finish deduction.

In `fn`, a `mut Robot*` can supply a `T*` parameter and deduce
`T = Robot`. Deduction never adds permission. For `fn1`, use the
represented type of each capture and require an exact match
(section 1.7.1). Binding a whole pointer as `P` preserves its
permission. With `mut? T*` the argument selects the permission
and `T` names the pointee (section 5.13).

Zero-binder `struct S<>` and `let v<> { ... }` are also allowed. Type and variable
requests retain their angle list: `S<>`, construction `S<>()`, and `v<>`.
A generic structure or variable request supplies every required
leading binder. Select the structure specialization before checking any
`init` overloads. [Factories](#521-auto-inside-the-type-of-a-let)
can infer the arguments of a result type from their parameters.
Unlike a non-generic `fn` or `struct`, an unrequested zero-binder definition
stays opaque. `<>` is therefore useful even when there is no parameter to
deduce.

#### Values in angle brackets

A value argument must have a Basic type with no data pointer.
Apply this test recursively to the base, fields, array
elements and every member of a union, including members outside their
lifetimes. Count the table pointer of a virtual structure. A null data pointer
still has a pointer type. Reject the first ineligible part with [err-binder](diagnostics.md#err-binder).

Apply this test to a typed value binder and to an `auto` binder
that holds a value. A type argument can be `mut Item*`. A callback
can have pointer parameters. Its signature contributes no stored
data pointer.

No family admits `meta::Args`, `meta::Block`, `meta::Name` or
`meta::Code` as a type or value argument. Check resolved types,
including aliases, deduction, defaults and patterns.
A builder has no function value
and cannot itself be an angle argument. Ordinary builder arguments
follow [section 1.7.1](#171-values-and-captures).

| Ineligible value | Reason |
|---|---|
| `std::String` | Advanced owner |
| `std::StringView` | A data pointer in its `Slice<c8>` base |
| `meta::Block`, `meta::Name`, `meta::Code` | Reserved for [builders and compiler bindings](#builder-parameters-and-storage) |

A value binder holds a fixed compiler object. A later binder can use
an earlier one in its type, as in `<N: usize, Tag: c8[N]>`. Arrays and
structures have no direct runtime spelling. Select a printable part.

```huc
fn middle<Tag: c8[3]>() -> c8 {
    return @Tag[1];
}

let1 tag: c8[3] = ['a', '\x00', 'b'];
let1 zero: c8 = middle<tag>();
```

The call names the same specialization as
`middle<['a', '\x00', 'b']>()` under [section 1.11](#111-identity-recursion-and-determinism).

#### Variadic families

A final `Types: meta::Args` binder accepts zero or more angle
arguments. This works in a `fn`, `fn1`, `struct` or `let` family,
including a partial specialization. Only the last binder can be
a list. It has no default. The leading binders of a primary may
have trailing defaults.

Each entry acts like a separate `auto` binder. A list can mix
types and [eligible values](#values-in-angle-brackets). A family
itself cannot be an entry. `meta::Args` is only a binder marker.
Reject an alias of the marker or a use such as `Cell<meta::Args>`.
A list has no object, address or layout. Trying to store it or use
it as one value gives [err-list-use](diagnostics.md#err-list-use).

```huc
fn sum_constants<Values: meta::Args>() -> i32 {
    let mut total: i32 = 0;
    for1 (let1 mut i: usize = 0; i < Values.size(); i += 1) {
        total += Values[i];
    }
    return total;
}
```

`sum_constants<10, 20, 12>()` returns 42. `sum_constants<>()`
returns zero. If a type reaches the addition, report
[err-binder-kind](diagnostics.md#err-binder-kind) there.

A final parameter can expand into one parameter per entry. Write
`args: Types` to use the types directly or `args: Types*` to take
one [pointer per entry](#pointers-to-list-entries). Each entry
must be a type. Check the resulting parameter types and attributes
individually. Reject `args: meta::Args`. A list inside `Tuple<Types>`
or [`fn(Types) -> void`](#5121-function-types-in-generic-code)
expands inside the type. The enclosing parameter stays one parameter.

| Form | Meaning |
|---|---|
| `Types.size()` | Count as a `usize` known during preparation |
| `Types[i]` | The selected type or value |
| `args[i]` | The corresponding parameter. `type_of(args[i])` gives its expanded type. |
| `args_0` | A second [spelling](#51-source-keywords-and-imports) of `args[0]` |

Resolve the index once at each reached use during preparation.
The index must be an integer known then, in `0 <= i < Types.size()`.
A non-integer or out-of-range index gives [err-list-index](diagnostics.md#err-list-index).
Reading an unavailable parameter or local gives
[err-preparation-value](diagnostics.md#err-preparation-value).
Skip index checks in unselected `if1` arms and in `for1` or `while1`
bodies with no iterations.

On a list the first bracket pair selects an entry.
On an ordinary type, `T[4]` still denotes an array. A selected type
can stand where a type name can, including `Types[i](x)` and
`Types[i]::name`.

#### Pointers to list entries

Apply each written pointer level to every entry. For `Types`
holding `i32` and `bool` the parameter list expands as follows.

| Final parameter | Type of `args[0]` | Type of `args[1]` |
|---|---|---|
| `args: Types` | `i32` | `bool` |
| `args: Types*` | `i32*` | `bool*` |
| `args: mut Types*` | `mut i32*` | `mut bool*` |
| `args: mut? Types*` | `i32*` or `mut i32*` | `bool*` or `mut bool*` |

With `mut args: Types*` a function can replace each pointer.
Access through each remains read-only. With `args: mut Types*`
the function can write through each pointer. In either case
`Types[0]` is `i32`. Forwarding `args` passes the pointers.
Forwarding `Types` passes their pointee types.

The same expansion applies in angle arguments and function types.
`Tuple<Types*>` holds two pointers and `Tuple<Types>*` points to
one tuple. `fn(Types*) -> void` takes two pointers, or none for an
empty list. Follow the [pointer layering rules](../huc0/huc0-specification.md#44-pointer-layering)
at each entry. `mut Types**` gives `mut i32**` and `mut bool**`.
Adding a level preserves the permissions of an existing inner
pointer. Write `Types[i]*` for a pointer to one entry. Reject
`Types*[i]` and a pointer form applied to a value entry.

Only a [parameter of a function family or builder](#5139-where-each-form-is-allowed)
can use `mut? Types*`. Each argument chooses its own permission.
Use [`mut<args[i]>`](#5134-mutname) to follow one entry. For
the first pointer `mut<args[0]>` and `mut<args_0>` are equivalent.
Reject `mut<args>` because the list has no single permission.

#### Deducing a list

```huc
struct Signal<Types: meta::Args> {
    let mut slot: fn(Types) -> void;

    fn emit(&self, mut args: Types) -> void {
        if (self.slot) { self.slot(args); }
    }
}

fn notify<Types: meta::Args>(s: Signal<Types>*, mut args: Types) -> void {
    s->emit(args);
}
```

[Expand forwarded lists](#forwarding-arguments) first. A receiver
and a caller block supply no entries. When `notify` deduces a list
of length two, match its entries as in this header.

```huc
fn notify_two<A: auto, B: auto>(
    s: Signal<A, B>*,
    mut args_0: A,
    mut args_1: B,
) -> void;
```

**A list binder is either supplied completely or deduced completely.**
Apply this rule at calls to both `fn` and `fn1`.

1. Fill the primary's leading binders from the angle arguments.
   If any angle arguments remain, they fix the length and every
   entry of the list. Skip deduction for that list.
2. Otherwise, deduce the list from the primary's parameters.
   For an expanding parameter, each operand left after the leading
   parameters supplies one entry. A parameter such as `Signal<Types>*`
   or `fn(Types) -> void` can also determine the entire list. To
   deduce it there, the list must occur once and last in those arguments
   or parameter types. It takes the remainder. Check indexed,
   repeated and non-final uses once the list is known. Never search
   for a split.
3. Independent deductions must agree in length and type. Match
   `Types*` one pointer at a time, as for `T*`. Inside `Tuple<Types*>`
   or `fn(Types*) -> void` the nested types must match exactly.
   Collect deductions before resolving contextual operands.
   A later operand can give a literal, `null` or an overloaded name
   its type. Without context use the [default literal type](#521-auto-inside-the-type-of-a-let).
   A conflict, untyped `null` or unresolved overload gives
   [err-binder-deduction](diagnostics.md#err-binder-deduction).
   If no parameter supplies the list, write it in angles, including
   `<>` for an empty list.
4. Expand the header and check the concrete parameters. A supplied
   list with too few or too many entries for an expanding parameter
   gives [err-phase-arguments](diagnostics.md#err-phase-arguments).
   A declared or explicitly supplied type allows value conversions.
   A capture requires an exact match, including pointer permissions.
   Select the [specialization](#13-selection-and-printing) from the
   completed angle arguments. A pattern supplies no missing type
   and never causes deduction to run again.

```huc
fn tag<Tag: usize, Types: meta::Args>(header: c8*, args: Types) -> void;
```

| Call | `Types` |
|---|---|
| `tag<7, c8*, u32>("header", "n", 5)` | Supplied as `c8*, u32`. The literal takes type `u32`. |
| `tag<7>("header", "n", 5u32)` | Deduced as `c8*, u32`. Same specialization. |
| `tag<7>("header")` | Deduced as empty. Only `header` remains. |
| `tag<7, c8*, u32>("header", "n", 5, "\n")` | Error. The supplied list has two entries for three operands after `header`. |

An empty forwarded angle list contributes nothing. With `Types`
empty, `print_all<Types>(5)` means `print_all<>(5)`. For the
[`print_all` example](use-cases-and-examples.md#45-for1-over-a-list)
this deduces a single `i32`.

Suppose `s: Signal<i64>*` and `n: i32`.

| Call | Result |
|---|---|
| `s->emit(n)` | The method already takes `i64`. The value widens. |
| `notify(s, n)` | Error. `s` deduces `i64` and `n` deduces `i32`. |
| `notify(s, 5)` | The literal takes its `i64` context from `s`. |
| `notify<i64>(s, n)` | The written type permits widening. |
| `notify(s)` | Error. One operand is missing. |

For `fn read<Types: meta::Args>(args: Types*) -> void`, `read(&x)`
with `x: i32` selects `read<i32>` whether `x` is fixed or mutable.
A value parameter can drop write permission. A builder capture
must match exactly. `read<i32>(null)` supplies a pointee type.
`read(null)` lacks one.

For `fn1 f<Types: meta::Args>(args: Types)`, even a specialization
for `Item*` cannot give `#f(null)` a type. Write `#f<Item*>(null)`.

#### Specialization patterns

A pattern has one entry per leading binder of the primary, followed by
the patterns for any list. An entry can be a concrete type or value,
a binder or a type built from them. Selection compares only this
structure (section 1.3). It uses no constraints or substitution failure.

| Form | Example | Matches |
|---|---|---|
| Concrete type or value | `<><i32>`, `<T: auto><T*, 4>` | Exactly that type or value |
| Binder | `<T: auto, N: usize><T*, N>` | A type or eligible value |
| Pointer | `<T: auto><mut T*>` | A pointer with the same `mut`, binding its pointee |
| Family application | `<T: auto><Vector<T>>` | Any specialization of that family |
| Array type | `<T: auto, N: usize><T[N]>` | Matching an array, binding its element type and count |
| Repeated binder | `<T: auto><T, T>` | Only identical arguments in those positions |
| Family binder | `<C: auto, T: auto><C<T>>` | A request with one expanded entry. `C` receives the family. |

The forms combine, as in `<K: auto, V: auto><Map<K, V>*>`. `mut` must agree:
`T*` matches only read-only pointers and `mut T*` only writable ones. `T*` also
matches pointer chains, because `T` may itself be a pointer type. A binder used
in family position receives a family. Match its completed argument
list. For example, `Tuple<i32>` matches `C<T>` even when `Tuple`
takes any number of arguments.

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

For a variadic primary, match the leading binders first. Each pattern other
than a list binder then consumes one entry. A list binder such as `Rest` must
come last in its own list, including inside `Tuple<T, Rest>` or
[`fn(T, Rest) -> R`](#5121-function-types-in-generic-code). It binds the remaining entries, possibly none. Without it
the lengths must agree. The list binder in a pattern must be bare. Reject
`<Rest, T>`, `<Rest, Rest>`, `<Rest[0], Rest>`, `<Rest*>` and `<mut Rest*>`.

A nested list pattern also works for a primary without a list. For
`fn entries<T: auto>() -> usize`, the following specialization
binds the entries of the single type argument.

```huc
fn entries<Types: meta::Args><Tuple<Types>>() -> usize {
    return Types.size();
}
```

Only a primary whose sole binder is a list admits an empty second
angle list. For `struct Row<Key: auto, Fields: meta::Args>`,
`struct Row<><i32>` matches only `Row<i32>`. `Row<><>` omits the
key and gives [err-specialization-header](diagnostics.md#err-specialization-header).

For `struct Tuple<Types: meta::Args>` the following cases illustrate
[selection by strict subset](#13-selection-and-printing).

| Header | Matches |
|---|---|
| `struct Tuple<><>` | Only `Tuple<>` |
| `struct Tuple<T: auto><T, T>` | Exactly two identical entries |
| `struct Tuple<Rest: meta::Args><i32, Rest>` | Every list starting with `i32` |
| `struct Tuple<><i32, i32>` | The exact overlap of the previous two cases |

Without the last case the two partial specializations give
[err-specialization-overlap](diagnostics.md#err-specialization-overlap),
even if no call requests that type.

### 1.3 Selection and printing

A family has one primary in its scope. For `fn` choose either
an overload set or a generic family.
Use `fn convert<><i32>(value: i32) -> i32 { ... }` for a concrete
case of a family. A module can also declare one `fn1` family of the
same name. Select the group by spelling before deduction. Only
`fn1` can specialize a builder. Never retry the other group.

Complete the request from the primary. A `fn` or `fn1` specialization
matches that completed list. Its pattern can name entries individually
and use a final list binder for the rest. Keep the expanded parameter
types and forms in order, including a
builder's [caller block](#caller-blocks). The names can differ.
For `fn print_all<Types: meta::Args>(args: Types) -> void`,
`fn print_all<><c8*>(text: c8*) -> void` handles a single `c8*`.

For [`read`](#deducing-a-list), the pattern matches pointee types.
The parameters keep the pointer levels from the primary. For
example, `fn read<Rest: meta::Args><i32, Rest>(p: i32*, rest: Rest*) -> void`
matches an `i32*` followed by zero or more pointers.

The primary must precede its specializations, and a specialization must be
declared in the primary's namespace. It need not be in the same file, but it
must be in an **owning file**:

- the file that declares the family; or
- a file that declares a type in the pattern, if no binder comes before that
  type when the pattern is read from left to right.

The left-to-right reading includes the arguments of nested types, so the
file that declares `Point` may write `hash<Pair<Point, T>>` but not
`hash<Pair<T, Point>>`. Type, value, family and list binders all
count as placeholders, even if a list would match zero entries.
Built-in types belong to no file. An alias gives no ownership
because it names the same type (HUC0 specification section 4.8).
Another file specializes a family with `specialize canonical.module`
before the declaration. The family must be `pub` and its module
visible. Diagnose any other placement at the specialization.

When a file finishes, check each specialization it declared against the
other specializations of the same family in the files it imports, directly
or indirectly. If both can match one request and neither is more specific,
that is an error in this file, unless a specialization for exactly their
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

Structure families and builders belong at module scope. A generic
`fn` may also be a member. A generic `let` may also appear in a
function or nested block. It cannot be a field. There are no local
functions, local builders or nested type families.

Selection for a concrete request has three steps.

1. Match the expanded angle arguments against each structural
   pattern, including its length rules.
2. Bind pattern variables.
3. Choose the unique structurally most-specific matching candidate.

An exact full pattern outranks a partial pattern. A partial pattern that accepts
a strict subset of another candidate's structural matches outranks that
candidate. The primary is the fallback. Declaration order never resolves a tie.
A tie between equally specific or incomparable candidates is an error.
Candidate filtering and ordering use no user-written conditions and do not
inspect candidate bodies.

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
- **Functions.** A program call or retained function value needs the
  signature immediately and requests one program body (section 1.5).
  A compiler call prepares a compiler body immediately.
- **Builders.** Register the header, including the block requirement.
  Prepare the selected body only when running the builder. It has no
  program body.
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
Put non-generic bodies written in the structure immediately after the structure
and anything they require. Print queued bodies at the end of the requesting
file's output, in queue order, in the namespace of the function or type.
Concrete names and namespace sections preserve resolved targets. See
[Declarations and Preparation section 3.5](declarations-and-preparation.md#35-requests-preparation-and-printing) for late signature types, generated
output and source-header comments.

Print a specialization only if the program needs it.
A compiler call alone requests no program body. Non-generic
user functions are printed even if uncalled (section 1.7).

A generic family may be requested through `import`. The
concrete name is deterministic and includes the family's namespace.
The spelling of the generated identifier is an implementation detail.

Function families allow partial specialization. An error while
parsing or checking the selected body ends the request. The
compiler never retries a less specific candidate.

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
attributes, `mut` on the name, a type, or an initializer. A module-scope primary
may still be marked `pub` under section 5.1.

Outer attributes and `mut` on the name are rejected when the header is parsed,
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
3. and no other program declaration or statement.

There is no direct-declaration or implicit-name shorthand. For example, these
forms are rejected:

```huc
let mut counter<> { let mut counter: u64 = 0; } // mut belongs inside
let [align(64)] counter<> { let counter: u64 = 0; } // attributes belong inside
let counter<>: u64 = 0;                       // the block is required
let counter<> { let mut: u64 = 0; }           // the inner name is required
let counter { let counter: u64 = 0; }         // the generic header is required
```

Compiler-only setup, `let1`, and compile-time control flow are permitted in the
selection body because they disappear. A `#` insertion remains prohibited
within a generic `let` selection body. Parsing generated tokens does not relax
this separate restriction on variable families.

Different specializations of one family may choose different value types,
initializers, values versus raw-pointer forms, pointee permissions,
and slot mutability. The family name is not itself a runtime variable; only a concrete
request such as `counter<true>` denotes one.

A [self-link](#585-constant-initializers) in the selected inner
global names the storage of that concrete declaration. Once its
type is known, forming its address requests no new specialization.
The exception applies only to module-level runtime storage.

**Attributes.** Only the inner `let` carries attributes:

```huc
let counter<Alignment: usize> {
    let [align(Alignment)] mut counter: u64 = 0;
}
```

Preparing `counter<64>` puts `[align(64)]` on the printed HUC0 declaration.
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
first request from the program. Ignore the variable's own address in a valid
self-link. Report a direct cycle with
[err-variable-cycle](diagnostics.md#err-variable-cycle) and its chain.
Placement does not follow calls. The ordinary
[global order warning](../huc0/huc0-specification.md#222-globals)
applies to early reads through statically resolved calls.

### 1.5 Deferred bodies

Keep family bodies, all `fn1` bodies and compile-time control flow bodies as
deferred source spans. Register headers, signatures and patterns
without parsing the body. This includes full builder specializations.
The scanner also saves a caller block after `:` without parsing it.

A dedicated delimiter scanner locates the matching outer `}` while recognizing
only what is necessary to avoid false brace matches:

- nested braces;
- string and character literals;
- line comments;
- block comments.

The same scanner finds the closing `]` of a generic `fn` or `struct` header's
attribute list. Keep the following opaque until selected.

- Unchosen primary, partial and full family bodies
- Unrequested zero-binder bodies, including the methods and constructors
  inside an unrequested deferred type
- Unselected `if1` arms and any `else if1` clauses after the selected arm
- Bodies of zero-iteration `for1` and `while1` loops
- Header attribute lists deferred with unchosen function or structure
  family bodies (section 5.4)

No token, parse, name, type, ownership, or staging error may originate
inside such a skipped body. A skipped body is explicitly not required to be
valid HUC. The delimiter scanner may report only that it cannot locate the
outer closing delimiter. Once a body is selected, the HUC1 compiler lexes,
parses, resolves, and checks it normally in its inherited context.

Scan braced fragments and module actions to their matching brace by the
same delimiter rules. When preparing the enclosing code, resolve their
substitutions even in a branch skipped during execution. A skipped compile-time
body remains opaque. An `if1` written *inside* a fragment will run only after
insertion. It cannot hide a bad substitution during construction
([section 3.2](#32-code-values-and--insertion)).

Each executed compile-time loop iteration prepares its selected body and
performs its compiler calls and insertions in order, even if the tokens repeat.

**Preparing the program.** The first request for a program body fixes
the selected function's signature, including `callconv`. A forward
suffices. The definition must match. Prepare its attributes once,
at that request if the definition is visible and otherwise with the body.

Queue generic functions and methods, including full specializations and
empty `<>` families, and every requested method of a generic structure.
When runtime code first needs a generic structure's definition, queue
its `copy`, `drop` and virtual bodies even if uncalled. Reuse a type first
prepared by a compiler query without repeating its compile-time items.
Selection alone queues nothing. Other methods of a generic structure
need a retained use. Count implicit calls, function values that enter the
program, and calls in field defaults and fieldwise inits.

At the end of the requesting file, prepare each queued program body once
under [the queue rules](declarations-and-preparation.md#35-requests-preparation-and-printing).
Run its compile-time operations and process its insertions then. A call
to `bytes<Item>()` returning `usize` can precede the definition of `Item`
when only the queued body uses `size_of<Item>()`. The type name must
already be visible.

In user source, prepare non-generic functions and non-generic
`impl` definitions where written. The supplied library follows section 2.1.
Check the field defaults of every structure, generic or not, as soon as
its layout is known (see
[Declarations and Preparation](declarations-and-preparation.md),
section 2.1). Then prepare the non-generic methods of a non-generic
structure in source order if defined there. Defaults and methods see every
member of the structure. Headers and initialization targets keep declaration
order. Check that a field named before `=` in an `init` defined in the
structure or by a fieldwise parameter precedes that `init` in the selected
source. Its entry expressions and block see the complete structure.

**Preparing a compiler call.** The definition and required type facts
must be available at the call. Prepare the compiler body and then run
it with the call's arguments (section 4.2).
A method defined in the structure is available for execution once the structure
completes. An `@bytes<Item>()` call before `Item` completes therefore fails.

Resolve jumps once the prepared body is complete (section 5.8.2).

### 1.6 Compile-time control flow and insertion contexts

`if1`, `for1`, and `while1` execute while HUC1 prepares code. They are legal at all
of these scopes:

| Scope at the compile-time construct | Legal output |
|---|---|
| Module | Module-scope declarations |
| Structure or other type body | Members valid in that type body |
| Impl body | Method and static function definitions, plus [permitted forwards](declarations-and-preparation.md#41-method-declarations-in-the-structure) |
| Function body | Runtime statements and block-scope declarations |
| Nested runtime block | Runtime statements and declarations valid in that block |

The selected output is inserted at the compile-time construct's source position
and must be legal in that exact insertion context. A function statement
selected at module scope, or a module declaration selected inside a block, is
an error when the selected body is parsed. Compile-time control flow does not
implicitly move output one scope outward.

A compile-time construct makes no runtime block. So a declaration that an `if1`
selects has the scope of the runtime block around the construct. This
matters for a result local: the scope rule of
HUC0 specification section 7.8 is checked on the prepared body, after the
insertion (section 5.8).

A selected module/type body may interleave program declarations or members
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

An `if1` condition requires a compiler `bool`. An `else if1` continues
the chain as an `if1` nested in the `else` body. Check its condition only
if all earlier conditions were false. Prepare only the selected body.
A final `else` is optional.

```huc
fn1 counter<Bits: usize>(name: meta::Name) {
    if1 (Bits == 32) {
        return meta::local { let mut $name: u32 = 0; };
    } else if1 (Bits == 64) {
        return meta::local { let mut $name: u64 = 0; };
    } else {
        @meta::error("a counter needs 32 or 64 bits");
    }
}
```

`#counter<64>(.hits);` declares `let mut hits: u64 = 0;`.

A `for1` uses `for1 (initialization; condition; updates)`. Initialization
runs once. Test the condition before each iteration. Execute updates
from left to right after each completed iteration. All three clauses
use compiler-only values.

- Initialization is one `let1` declaration, one expression, or nothing.
- The condition is a compiler `bool`; omitting it means `true`.
- Updates are a comma-separated expression list, possibly empty, with the
  same optional trailing comma and per-expression boundaries as `for`.

A header `let1` is local to that loop, visible in its condition, updates, and
selected body, but not afterward. It is initialized once per execution of the
compile-time loop. A `let1` declared before the loop may still
be used instead. The header scope creates no runtime block and does not change
where selected output is inserted. An ordinary compiler-only `for` inside a
selected module/type body uses a plain `let` header binding, as other ordinary
compiler loops do; it does not create a module declaration or field.

A `while1` reevaluates a compiler `bool`. Both compile-time loops prepare and
insert their body once per iteration and are bounded by the evaluator's
resource limits. A loop with zero iterations leaves its body opaque.

For example:

```huc
for1 (let1 mut index: usize = 0; index < 3; index += 1) {
    io::println(index);
}
```

The index and loop control disappear during preparation. The output contains
three calls with the arguments `0`, `1`, and `2`, not a runtime loop.

A label can prefix an ordinary statement. To label generated statements
as a group, write `label work: { #make_work(); }`. In braced code,
`label work: $body` labels the substituted statement block. Reject a label
directly on `let1`, a deferred declaration, a compile-time control flow item, an
`@` item or an insertion. Ordinary `goto` can neither skip nor repeat
preparation. A `for1` or `while1` supplies no enclosing loop for an
ordinary `break` or `continue`, named or unnamed. Resolve these exits
in the [prepared body](#582-labels-after-preparation).

There are no `if2`, `for2`, or `while2` keywords. In a function executing in
the compiler, or an `@` or `#` operand, `if`, `for`, and
`while` already execute in the compiler environment. The same holds
for `switch` and `goto` in a function executed by the compiler.

### 1.7 Program calls and compiler calls

A `fn` can serve both the program and the compiler.
Angle arguments are available during preparation. Function parameters receive
their values when the body runs.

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

Here a program call requests a concrete specialization.

```huc
let selected: i32 = choose<i32, true>(runtime_left, runtime_right);
```

The angle arguments select `choose<i32, true>`. Prepare its program
body once. Resolve `if1` during preparation and retain the `if`
for the program.

Use `@` to have the compiler run the call during preparation.

```huc
let folded: i32 = @choose<i32, false>(3, 5);
```

For the second call, prepare the compiler body with `Greater = false`.
Run it with `left = 3` and `right = 5`. The call becomes 3.
A function name used as a value follows the same selection and
demand rules (section 5.12.2). Reject a retained call through a
known null function value (section 5.12.3).

**Preparation precedes argument binding.** During preparation
resolve `if1`, `for1`, `while1`, `@` and insertions in order. Each
occurrence can use angle arguments, `let1` storage, constants and
compiler queries. A parameter or `let` local of the body
has a type at that point. Its value becomes available when the
body runs. Trying to read it early gives
[err-preparation-value](diagnostics.md#err-preparation-value).

A compiler body may use the compiler library directly. Values that
enter the program need a HUC0 representation (section 1.9). Reject
a compiler-only dependency left in the program. A failed compiler
call never falls back to program execution.

Preparing a body and printing HUC0 are separate steps.

- A deferred `fn` used only in compiler calls needs no program body.
  Local insertions belong to each compiler body. Only preparation of
  the program can publish [module declarations](#module-actions).
- A later program call still requests the definition and its ordered
  module output. Place the printed definition under section 1.3.
- `if` branches in a program body still request the functions
  they call. An unselected `if1` arm requests nothing.
- A `fn` in user source without an angle header has a program body even
  if uncalled. The supplied library has its own demand rule (section 2.1).

### 1.7.1 Values and captures

**The declaration determines how an argument is passed.** A call to
`fn` supplies values, whether the compiler or the program runs it.
A call to `fn1` captures each expression argument as a whole,
including its type. The three [special forms](#builder-parameters-and-storage)
have their own rules. Neither function accepts `let1` parameters.

```huc
fn1 save<T: auto>(name: meta::Name, value: T) {
    return meta::local { let $name: $T = $value; };
}

fn1 forward<T: auto>(name: meta::Name, value: T) {
    return #save(name, value);
}

fn twice_next(n: i32) -> i32 {
    #forward(.next, n + 1);
    return next * 2;
}
```

The insertion supplies `let next: i32 = (n + 1);`. Only the program
reads `n`. A literal or a call with no runtime inputs is also a
capture. A builder cannot read it as a value even when the compiler
already knows the answer.

#### Forwarding arguments

An [argument list](#variadic-families) in `fn` gives one value
parameter per entry. `mut args: Types` makes each binding mutable.
In `fn1` each entry is a capture, including a literal or
a call with no program inputs. Reject `mut` on the name of a capture.
Keep `meta::Block`, `meta::Name` and `meta::Code` in the
[special builder positions](#builder-parameters-and-storage).

**Expand before selection.** A list name used as a whole argument
contributes its entries in order. Expand each occurrence before
checking arity, deducing binders or ranking overloads. With two
entries, `f(1, args, 2)` means `f(1, args[0], args[1], 2)`. With
none it means `f(1, 2)`. Constructors and calls through function
values can receive a list. A forwarded entry already has a type.
If `Small` takes a `u8`, `Small(5)` works. An entry deduced from
`5` is already `i32`. Pass `5u8` to the forwarding function.

A list can supply both leading and variadic arguments.

```huc
fn join<Types: meta::Args>(separator: c8*, parts: Types) -> void;
```

| Call | With `"a"` and `"b"` in `args` | With an empty `args` |
|---|---|---|
| `join(", ", args)` | `join(", ", "a", "b")` | `join(", ")` |
| `join(args)` | `join("a", "b")` | Error. The separator is missing. |
| `join(args, ", ")` | `join("a", "b", ", ")` | `join(", ")` |

In `join(args)` the first entry supplies the separator. Similarly,
`c::printf(args)` can supply the format and all remaining arguments.
Apply the [C call rules](../huc0/c-integration.md#51-direct-calls)
to the expanded call.

**Forwarding in angles** works the same way. With `Types` holding
`i32` and `u8`, `is_same<Types>()` compares the two types. For
`Row<Key: auto, Fields: meta::Args>`, `Row<Types>` means
`Row<i32, u8>`. An empty list leaves `Key` missing. Given
`fn process<Entries: meta::Args>()` and a list holding `i32`
and `3usize`, `process<bool, Types, Types>()` receives `bool`, `i32`,
`3usize`, `i32` and `3usize`. Reuse each binding without reevaluating it.

Passing a value list twice reuses the same parameters. Normal
copying, transfer and cleanup apply [per entry](#58-runtime-checks-and-compiler-execution).
A builder forwarding its captures to another builder keeps each
original typed operand. Inserting a builder call while preparing
a `fn` captures the parameters as `(args_0)`, `(args_1)` and so on.
A capture cannot supply a value to `fn` while the builder runs.
Generate the call using [substitutions](#substitutions).

#### Capturing an argument

Process operands from left to right. Use [unevaluated lookup](#514-type_of)
to determine each type. A known parameter type supplies context
for literals, `null` and overloaded names. Deduce from the represented
type and require an exact match, including pointer permissions.
A `mut T*` cannot implicitly lose write permission to fit `T*`.
Use [`mut? T*`](#5133-which-version-a-call-picks) to accept either.
A capture has no object slot or cleanup. Reject `mut x: T` on a
capture. To insert a `void` or `never` call, use a statement fragment.

Keep angle arguments and explicit `@` results. Leave the rest of the
expression, including calls, indexing, field access and dereferences,
for the receiving body. Capture does not copy, relocate, construct
or destroy the represented object. Only a call retained in the
program requests a printed definition.

| Argument to `fn1 trace(x: i32)` | When `tick` runs |
|---|---|
| `#trace(tick());` or `#trace(n + tick());` | At each executed use of `$x` |
| `#trace(@tick());` or `#trace(n + @tick());` | Once during preparation, before capture completes |

If `tick` reads runtime storage, forcing it gives
[err-eval-runtime](diagnostics.md#err-eval-runtime). A program body
needs a HUC0 expression. A compiler body can refer to its own
locals, such as a builder's vector of strings, when the expression runs.

- While preparing a body, keep the declarations of its ordinary
  parameters and locals. The body supplies their values when it runs.
  A runtime global likewise keeps its declaration, even when initialized
  by a constant.
- When the compiler runs that body, a nested builder call fixes the
  current value of an existing `let` binding. Forwarding an incoming
  capture preserves the original operand.
- In both cases fix existing compiler values at capture. With
  `let1 mut step: u32 = 4;` and a program input `n: u32`, `n + step`
  keeps `(n + 4u32)` even if `step` changes before insertion.

Require a [HUC0 spelling of the same type](#19-the--evaluation-island-operator)
for every fixed value. Numbers, booleans, `c8`, enums, printable
functions, typed nulls and complete string literals qualify. Reject
`&step`, compiler aggregates and pointers into compiler objects.
Never borrow storage or invoke a user copy to take a snapshot.
For an unprintable input, report [err-materialize](diagnostics.md#err-materialize)
on that input, even when the result of the expression is printable.

```huc
import std;

fn1 save_length(name: meta::Name) {
    let word: std::String = name.str();
    let count: usize = word.size();
    return #save(name, count);
}

#save_length(.item);

let1 text: std::StringView = std::StringView("hello", 3);
#save(.count, @text.size());

let1 decl: meta::Code = meta::local { #save(.prefix, $text); };
#decl;
```

On a 64-bit target the compiler inserts these declarations as HUC1.

```huc
let item: usize = (4u64);
let count: usize = (3u64);
let prefix: c8* = ("hel");
```

The [HUC0 printer](#grouping-in-printed-huc0) drops the redundant
parentheses around all three initializers.

`save_length` fixes its local `count` before returning. In the next
call `@` computes the length once. Without it `text.size()` would
need the compiler view itself. That has no HUC0 spelling. The same
operand on a program variable of type `std::StringView` works.
Constructing `decl` quotes the three bytes. Insertion passes the
resulting literal to `#save`.

#### Using and forwarding captures

During builder execution, `type_of(x)` gives the represented type.
Substitute `$x`, inspect `meta::expr(x)` or forward `x` unchanged,
optionally parenthesized, to another builder. A receiving `y: U`
deduces the same type. Reject reading fields, invoking methods,
taking an address, assigning, comparing, storing or returning the
capture as a value. Passing it to `fn` also needs a value. Report
[err-expr-value](diagnostics.md#err-expr-value). Choose between
two builder calls rather than forwarding `flag ? x : y`. Generate
`$x + 1` in the fragment instead of forwarding `x + 1`.

In `forward` above, `return #save(name, value);` runs the nested call
when both arguments are bound. A standalone `#save(name, value);`
would insert while preparing `forward`, before `name` is available.
Inspection of an incoming capture by `meta::expr` likewise requires
execution. A fresh capture can use a local of the body being prepared,
as in an insertion that loops over `names.view()` in a builder.

`meta::expr(x)` accepts one captured expression parameter of the executing
builder, optionally parenthesized. An entry such as `args[i]`
qualifies. A local, special form, whole list, value parameter or
arbitrary expression gives
[err-expr-text](diagnostics.md#err-expr-text). This intrinsic
cannot be overloaded or used as a function value.

The result is a `std::StringView` of the parenthesized expression. The
view remains valid through translation. Its bytes need not preserve
comments or spaces. Repeating the query never executes the expression.
Render calls to `source_file()` and `source_line()` with the argument's
written position. Keep `staged_file()` and `staged_line()` as calls.
Use canonical module names and the assigned concrete spelling of a
resolved specialization where applicable. Requesting a description
alone never forces emission.

Substituting `$x` supplies the parenthesized operand. Substituting
its description supplies one quoted literal. A view cannot be parsed
back into code.

**Keep captured declarations stable.** Preserve resolved declarations,
types, permissions, selected specializations and source positions.
If a local is out of scope or hidden at insertion, report
[err-capture-scope](diagnostics.md#err-capture-scope) with the
original declaration, any hiding declaration and the insertion.
An inserted helper cannot silently redirect `$x` to another object.
Plain generated names, name substitutions and the caller's block
use [lookup at insertion](#names-and-lookup).

To invoke a method on the represented object write `$x.text()` in
the fragment. The builder cannot call `x.text()` on the capture.
Use a fresh generated local when the operand should run once.
Prefer a `__` prefix plus a supplied name, as in the
[loop example](use-cases-and-examples.md#74-a-generated-loop-around-an-original-block).

A capture owns no represented object. Each inserted occurrence follows
ordinary execution, permissions and cleanup. Inserting the expression
twice can repeat a side effect. An enclosing binding can own a temporary
Advanced container for the duration of the caller's block. There is no
implicit lifetime extension.

These rules do not change ordinary runtime calls: a materializable `let1`
scalar can still supply a runtime value parameter. They do not add general
struct-value materialization or allow a pointer into compiler storage to escape.

### 1.8 Unified functions, types, and compiler storage

A function can name module-level `let1` values and those in its own body,
not enclosing structure/impl block values or module-level compile-time loop
counters. Those block values die at their closing brace; methods and field
defaults cannot capture them. A late private preparation that places a module
`let1` does not add it to the module snapshot used by later method preparation.
See the normative [impl scope rules](declarations-and-preparation.md#43-initial-scope).

Design status: the restrictions on capturing enclosing block `let1` values
and later naming a `let1` created only in a discarded private view are
provisional, pending a separate capture/lifetime design. These cases remain
errors under the current rules; this is not a permanent exclusion of such
capabilities.

Use `fn` for a computation that returns a value. Use `fn1` to
build code. A plain `let` holds a program local or a compiler local
according to which body runs. A `let1` supplies storage during
preparation. Fields and value parameters keep their usual spelling.

A deferred `fn` or `struct` can be used just by the compiler. An
empty angle header suffices to defer it. There is no `struct1`.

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

The scalar fields of `BuildOptions<>` also permit program storage.
A non-generic user declaration requests a program
definition immediately. A compiler-only operation is legal in such
a definition when preparation removes it. No compiler-only value or
operation may remain in the program's signatures, storage or executable
code. See [builder parameters and storage](#builder-parameters-and-storage)
for the stricter limits on `meta::Block`, `meta::Name` and `meta::Code`.

Both `fn1` and `fn` can keep a fragment in a `let1`.
A `let` of type `meta::Code` needs a compiler body. Only
a builder can take a fragment parameter or return a fragment.

#### Compiler storage

A `let1` is typed compiler storage with a scope. A module-level declaration
has one identity per translation unit, but its value belongs to the current
module's **compiler state**. Imports merge values into that state as described
in section 1.8.1. A function-local `let1` belongs to one preparation or compiler
call; different calls, specializations, and compile-time loop iterations get
their own.

Compiler assignments, compile-time control flow, `@` operands, deferred helpers
and builders can update a visible `let1 mut`. This includes compiler
work performed to construct a fragment.
A non-generic function evaluated under section 4.1 cannot name `let1 mut`
storage directly. They may change compiler objects through pointers they
receive, including a borrowed receiver. Mutation permissions and access checks do not change.

An assignment, pointer write, or method call changes only the active compiler
state. It never changes a dependency's saved state or a sibling module's state.
This applies equally to numbers, structures, pointers, and allocated objects.
There is no separate configuration declaration or scalar-only restriction.

A read during preparation is fixed into that prepared body. An executing
compiler call reads current values in its current compiler state. Compiler
calls inherit that state, including calls to imported functions: lexical name
lookup still uses the callee's source, but calling it does not switch storage
to its module. Thus an imported helper can update the caller's version of an
imported `let1 mut`, or an object passed by pointer. Repeated calls execute
again.

When preparing the program, use the selected definition's source
module. Use its working state if still being processed, otherwise
a private view of its completed state. Use the same rule for
canonical type layouts and other shared declarations,
even if requested during evaluation. A late preparation cannot modify the
completed source module. This prevents importer values from changing the
meaning of one shared program definition or type. Existing program definitions
remain once-only; use explicit angle arguments for distinct versions.

Each late program definition gets a fresh working view of the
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

For a compiler call, prepare and run the body in the requester's current
compiler state. A compiler body can therefore see different `let1` values from
the program body. Subsequent changes leave embedded constants intact.

Declaring a `let1` twice in one scope is a redefinition error, including across
namespace sections. Importing the same declaration through different branches
does not redeclare it. Use ordinary assignment to change a mutable value.

A function-local `let1` lives until preparation of the program body
finishes or until the compiler call returns. Module-level state is
saved when its source finishes and remains available until translation ends.
Section 1.8.1 defines merging and cleanup of those saved states. Ordinary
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

#### Reads of objects missing from the current compiler state

A generic prepared in a library's state may evaluate a specialization written
in the file of a caller-defined type. That specialization can name its own
file's compiler objects even though they are absent from the library's state.
Resolve such reads as follows:

1. Use the current compiler state's entry if one exists. An inactive,
   uninitialized, or deallocated entry is still an entry; never bypass it with
   a fallback.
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
also absent from the current compiler state. Entries in the current compiler
state always take priority. Mark fallback entries read-only even if their types
permit mutation. Direct writes, writes through aliases or methods, relocation
out, construction, destruction, and deallocation of such entries are
diagnostics. Explicit copying is allowed when the type supports it and its
`copy` method does not modify fallback storage.

Fallback entries are not owned by the working state: do not forward them as
import-merge entries or destroy them during that state's teardown. Retain the
provider-state reference for borrowed pointers and record it as a dependency
for diagnostics and future package artifacts. No function-local or expired
allocation is made live by fallback.

#### Objects and pointers

Compiler pointers identify logical objects and positions within them. Resolve
a pointer through the current compiler state, with the read-only missing-object
fallback above, not through a host address. Two aliases of one object resolve
to the same version within that state.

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
The dependency's version remains intact. Save empty slots and deallocated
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
normally in the current compiler state. A saved dependency state is never
changed by those operations. Function-local objects cannot outlive their
ordinary scopes.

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

Generated code uses the current compiler state at insertion. An insertion
request keeps that context when output waits for a forward anchor. The fragment
itself carries no module state. Building code and inserting it remain separate
operations.

Specialization identity and mangling do not acquire an implicit state
argument. Prepare the program in its source module's state as described above.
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

```huc
fn twice<>(n: i32) -> i32 { return 2 * n; }
let answer: i32 = @twice(21);
```

The compiler evaluates the call and prints `let answer: i32 = 42;`.

The operand of `@` runs in the compiler. So do `if1`, `for1` and
`while1` clauses, `let1` initializers, compiler assignments and the
computation of a fragment for insertion. Ordinary calls in these
contexts need no extra `@`. A builder call always needs `#`.
An explicit `@` inside an ordinary builder argument fixes that part
of the [captured expression](#capturing-an-argument).

Code that executes in a compiler call is compiler code too, so a function used
that way calls the compiler library directly. In any function body, however,
`@` keeps its preparation meaning: it marks a value computed once while the
body is prepared, which cannot read the body's parameters or `let` locals
(section 1.7).

An evaluation island cannot read a runtime-only value. A capture
describes an expression without reading its value.
A result flowing into the program must have an exact HUC0
representation, such as a scalar, boolean, floating value, or string literal
accepted at that location. A floating value whose bits cannot survive
a literal prints with [`bit_as`](#583-bit-reinterpretation-and-field-offsets).
A closed enum value prints as a qualified enumerator (section 5.8.1).
A function value prints as the name
of its function or method, with a cast when needed, or as `null`
(sections 5.12.5 and 5.12.6). A complete literal reached through an
unchanged `c8*` retains all its bytes. Use [substitution](#substitutions)
to quote a compiler string or view. No `meta::Name`, `meta::Code`,
pointer into compiler storage or containing object can enter HUC0.
Read a printable part of an aggregate explicitly with `@`.

A standalone compiler expression item has this form:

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
compile-time bodies there. It runs in the compiler, changes only the current
compiler state (section 1.8.1), and is then erased. Its target must be compiler
storage: a `let1 mut`, or a place reached from compiler storage through fields
or pointers, such as `a::pair.x` or `*a::p`. Both sides are compiler code, so
calls in them need no `@`. Compound assignment such as `count += 1;` is
allowed. The item cannot be marked `pub`, and it cannot assign a runtime `let`
global; runtime code changes those at run time. Directly at module or type-body
scope, a bare expression that is not an assignment still needs `@`. Inside a
selected module or type compile-time body, other compiler-only expression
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
not compiler storage, so `x = 1;` in the body above is an error. A non-generic
structure is prepared when encountered, in its module's working state, so its
assignments act like module-level ones at that point. A generic structure runs
them once per prepared specialization. A specialization prepared after its
module finished uses a fresh private view of the completed state, and its
writes are discarded (section 1.8). A counter in a generic body therefore
cannot count specializations requested from other modules.

The standalone items `#meta::module { … }` and
`#meta::module_before { … }` publish declarations while preparing
the program (section 3.2). An ordinary `@` expression only computes
a value or performs a compiler operation. Insertions inside a compiler
call belong to its compiler body.

Compiler intrinsics use the active preparation directly. In
particular, [`meta::for_program()`](#what-is-being-prepared)
can select an `if1` arm before preparing its contents.

`@this` is reserved for a future contextual-reflection proposal. Bootstrap
HUC1 diagnoses it rather than treating the receiver as compiler metadata.

A `fn` family call kept in the program requests a program body.
Applying `@` selects the same family and specialization rules but requires
compiler execution. A bare call reached while code executes in the compiler
also executes there; lack of `@` alone does not create a runtime-emission
request.

### 1.10 Imports and HUC0 output

Each HUC1 source file imports only HUC1 modules (section 5.1). Use `pub import`
to re-export a module.

```huc
import app.data;
import1 app.schema;
pub import app.shapes;
```

`import` processes the imported source in the same translation unit under
section 5.1. It exposes the module's `pub` declarations of every kind:
program declarations, generic families, and compiler-only declarations such
as `let1`, each under its usual staging rules. Importing a
compiler-only value does not make it usable as runtime storage.
`import1 app.schema;` exposes the public names of `app.schema`
for compiler use only. It creates no runtime dependency. `pub import` also
re-exports the imported module (section 5.1). Import cycles are rejected
with the complete cycle path.

Every file has the [built-in `meta` binding](#21-bootstrap-boundary).
It adds no import edge or state to merge. The compiler also supplies
`std`. Import it for access to its names. `import1 std;` permits
compiler use only. Use `import std;` or a re-export for program declarations.
Emit only the dependencies actually needed by retained code. All imports
disappear from HUC0.

The printer uses these rules to write HUC0.

- retain ordinary syntax after selection, with method declarations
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
- generic family declarations, compile-time control flow, compiler-only
  declarations, `fn1`, `import1`, `@`, builder calls and insertion syntax
  disappear;
- a forced materializable result becomes HUC0 syntax;
- the declarations that HUC1 added to a structure are printed in that
  structure, as fieldwise inits and a fieldwise copy (section 5.15.6);
- each `source_file()` and `source_line()` call becomes a literal, in every
  HUC1 file of the translation unit. Each
  `staged_file()` and `staged_line()` call is printed unchanged (section 5.10);
- print generated program code at the insertion points specified in
  section 3. Never print a compiler body.

The emitted translation unit is the contract between rounds. The
HUC0 compiler must accept it without a compatibility mode and reject
any remaining numbered construct.

#### Grouping in printed HUC0

**Omit redundant parentheses and braces.** Apply this rule to the
checked program after preparation, including code from insertions.
Keep a pair when HUC0 requires it or its removal would change
grouping or behavior.

**Parentheses.** Follow [HUC0 precedence and associativity](../huc0/huc0-specification.md#5-expressions-and-execution-order).
Print `a + b * c` and `f(x)`. Keep `(a + b) * c`, `a - (b - c)`
and `(*p).field`. Preserve type grouping and the extent of `old`.
Write `f(old x)` for one argument but `pick((old a), (old b))` for two.
Separate tokens where needed, as in `- -x`. Never reassociate operators
to save parentheses.

**Braces.** Keep required bodies and labeled blocks, including
`label done: {}` and the `else` of a `switch`. After an `if`, use
`else if` when the only statement in the `else` block is an unlabeled
`if`. Print `if (ready) { work(); }` for `if ((ready)) { { work(); } }`.

Keep the block declaring a [result local](#58-runtime-checks-and-compiler-execution).
For other blocks that stand alone as unlabeled statements, work
from the inside out. Consider the declarations directly inside a
block after simplifying its children. In each parent, first omit the
blocks with no locals or labels, including empty ones. Then decide
about the last statement. Printing again gives the same text.

- With no locals or labels, omit the braces.
- With locals, the block must be last in its parent and its locals
  must introduce no duplicate names there. Parameters count as names
  in the function's outermost block.
- With labels, the block must also be the only statement in its
  parent. A label is visible even before its declaration.

Omit the braces when all applicable conditions hold. Preserve
bindings, jump targets and the order and timing of cleanup on every exit.

A [capture](#using-and-forwarding-captures) still supplies a grouped
operand at insertion. A [caller block](#caller-blocks) still introduces
a scope. Printing leaves the results of `meta::expr` and `code.render()`
unchanged. Preserve literal contents and embedded C text.

### 1.11 Identity, recursion, and determinism

A concrete family specialization has the following identity.

- The primary family's stable declaration identity and definition hash
- Canonical explicit, defaulted and deduced angle arguments,
  including each list's length and ordered entries. Use the same
  type and value identities for forwarded and written entries
- One hidden `bool` per `mut?` parameter after expansion, including
  one per entry of `args: mut? Types*`, in parameter order (section 5.13.2)
- The target ABI and enabled language features
- Hashes of imported or reflected declarations used in selection or
  preparation

After conversion to the binder type, compare the resolved type and
the following parts of each [eligible value](#values-in-angle-brackets).
Use the same rule for defaults, patterns and repeated binders. No
user comparison runs.

| Type | Specialization identity |
|---|---|
| Boolean, integer or `c8` | The value |
| Closed enum | Representation value within the nominal enum |
| Float | Exact bits in the target format |
| Function | Concrete declaration and function kind, or null |
| Array or structure | Elements in order, or the base followed by fields in declaration order |
| Native union | Empty state, or live member identity and value |

Compare stored parts recursively. Ignore padding. Reject any required
unwritten part or value without a key. Two names for the same value
of one enum agree. Equal representations in distinct enums do not.

A C union has no tracked live member and hence no value key, even
as a field. A C type argument keeps its canonical identity. Check
the required C completeness views on reuse, outside the key.

An alias adds no identity. This includes `usize` and `isize`, which name
fixed-width types of the target (HUC0 specification section 4). With 64-bit
pointers `Vector<usize>` and `Vector<u64>` are one specialization, whichever
is requested first. For a generic variable `value<T: auto>`, `value<usize>`
and `value<u64>` are then one variable. With 32-bit pointers they are two. Two
overloads or full specializations that differ only in such names conflict on
the target where the names agree.

A floating angle argument contributes its type and exact target bits.
For example, `bit_as<u32>` can distinguish `0.0f32` from `-0.0f32`
and distinguish two NaN payloads. A specialization must preserve
those distinctions.

A function key includes the selected specialization and any hidden
permission arguments. An exact implementation and a virtual slot differ
(section 5.12.3). For an external C function use its link name and
compatible C type. A `static` C function matches only the same declaration
in its own module under the [C identity rules](../huc0/c-integration.md#33-static-functions-and-globals).

Operand types before conversion, ordinary argument values and captured
expressions belong to one call. Equivalent requests in one program
produce one concrete specialization. For example, `notify<i64>(s, n)`
with `s: Signal<i64>*` selects the same function for `n: i32` and
`n: i64`. The parameter receives an `i64` in both cases.

The HUC1 compiler processes one translation unit in deterministic source and
first-import order. Queue each concrete program body once in the file
whose code led to the request, even when a library asks on its behalf.
Follow first-request order. Break simultaneous requests by declaration
order in the structure. Append nested requests to the back. Drain the
queue before final file checks and saving the module's state. The
output depends on the full set of specializations needed by the program,
including requests from importing sources. A caller-defined type is a valid
angle argument; the family need not import the caller. Substitution carries
canonical type identity, while names in the body still resolve in the source
context of the selected definition (section 1.3), not the requester's. Prepare
a program specialization in the defining module's state (section 1.8). Late
specializations and `impl` blocks can still make request and import order
observable (section 3.2).

Record the checked program body, generation origins and ordered
module output of every program definition once per translation unit.
Repeated uses reuse that definition. Different specializations,
insertions and compile-time loop iterations remain distinct. Only identical
generated declarations can be [shared](#33-code-owned-by-functions).

Every builder call runs again. A caller can explicitly keep the
returned fragment in a `let1`. Each insertion still processes the
fragment at its own site. A compiler call never uses up a later
request for a program body or its module output. Running the program
does not repeat any of this work. The choice of body, compiler state
and dependency fingerprints add no inputs to name mangling.

An identical runtime function specialization requested while it is already being
constructed denotes a recursive reference to the in-progress function. Compiler
calls instead execute with the normal recursion/resource limits: an in-progress
evaluation is not a computed result. An
infinitely recursive concrete type layout is an error. An error in a
program definition ends the translation. Each compiler call resolves its
compiler body using its saved lexical lookup environment and currently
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
compile-time diagnostic with the compiler call stack. Deterministic source
order, candidate ordering, serialization, and generated naming are required.

## 2. Compiler environment and future reflection

### 2.1 Bootstrap boundary

The compiler provides type and declaration identities for specialization,
the evaluator, builders and intrinsics in section 3, and compiler storage
and allocation (section 4.3). Reflection and structural editing remain
separate proposals.

Every HUC1 file starts with `meta` bound to the built-in compiler
interface, before the first import. Use `meta::` directly, including in
[inserted HUC1 source](#32-code-values-and--insertion). The same names
are available while preparing a program or a compiler call. For example,
the compiler checks `T` while preparing this function.

```huc
fn require_basic<T: auto>() -> void {
    if1 (!is_basic<T>()) {
        @meta::error("expected a Basic type");
    }
}
```

Register the built-in forms and intrinsic signatures first. Complete
`std::Slice<c8>`, `std::StringView` and `std::String` in dependency
order. The declarations of `Name.str`, `Code.render` and `meta::expr`
refer to those types without making `meta` depend on a user import.
Prepare library bodies on demand. Tools check the versioned
[compiler interface](../../lib/meta.huc1) and [library source](../../lib/std.huc1)
and display them for Go to Definition. Project files cannot replace
either module.

Write `meta::Code` directly. Import `std` to write `std::String` or
`std::StringView`. An inferred `let text: auto = meta::expr(value);`
needs no import. The compiler keeps `std`'s C declarations, macros and
header guards private. A user file gains no C import edge. Emit the
library's needed program definitions and record the private C inputs
needed for independent lowering (section 5.1).

| Bootstrap interface | Rules |
|---|---|
| `meta::Args` | [Trailing list binder](#variadic-families) |
| `meta::Block`, `meta::Name`, `meta::Code` | [Builder parameters and storage](#builder-parameters-and-storage) |
| `meta::local { … }`, `#meta::local { … }` | [Construction and insertion](#32-code-values-and--insertion) |
| `#meta::module { … }`, `#meta::module_before { … }` | [Module actions](#module-actions) |
| `meta::expr` | [Captured operands](#using-and-forwarding-captures) |
| `meta::is_writable` | [Pointer permissions](#5137-a-test-in-the-body) |
| `meta::for_program` | [What is being prepared](#what-is-being-prepared) |
| `meta::error` | [Compile-time errors](#36-explicit-compile-time-errors) |
| `meta::allocate`, `meta::deallocate` | [Compile-time allocation](#43-compile-time-allocation) |

### 2.2 Future reflection model

The [bootstrap interface](#21-bootstrap-boundary) exposes no symbol
table or declaration handles. A future API can use the compiler's
indices to identify declarations within one translation. The choice
of indices and queries remains open.

Record the facts read by each query as dependencies. A returned
list keeps its order and membership while code is generated. A fresh
query may see new declarations. Only materialized specializations
can be enumerated. A family can describe infinitely many others.

### 2.3 Reserved contextual `@this`

Reserve `@this` for contextual reflection. Reject it during bootstrap.
In a method, `self` still denotes the receiver. The type and operations
of a future scope handle remain open.

## 3. Code generation and insertion

### 3.1 Program bodies and compiler bodies

Before a function can run, the compiler prepares its body. It resolves
angle arguments, selects `if1` arms, performs `@` evaluations and
`#` insertions and checks the result. Ordinary arguments supply values
only when that body runs.

| Body | Who runs it | Local insertions | Module actions |
|---|---|---|---|
| Program body | The program, after HUC0 translation | Become part of that body | Publish at the stated anchor |
| Compiler body | The compiler, with this call's arguments | Become part of this private body | Error |

The same `fn` can have both. For example, `@twice(3) + twice(4)`
with `fn twice<>(n: i32) -> i32 { return 2 * n; }` uses a compiler
body to produce 6 and requests a program body for the other call.
A compiler call alone never requests a printed definition. Every
non-generic user `fn` still has a program body, including one used only
by the compiler (section 1.5).

A builder has only a compiler body. It can return code for either kind
of body. When a fragment is inserted, the surrounding code determines
how it is prepared. An insertion in a called function always belongs
to that function. It cannot insert into its caller.

#### What is being prepared

`meta::for_program()` is true while preparing the program and false
while preparing or executing a compiler call. The query reads the
current preparation directly. It does not ask whether the printer is
running. Specialization selection is independent of this answer.

For example, `if1` can select a helper only for the program.

```huc
fn1 square_decl() {
    return meta::local { fn square(x: i32) -> i32 { return x * x; } };
}

fn area<Scale: i32>(side: i32) -> i32 {
    if1 (meta::for_program()) {
        let1 helper: meta::Code = #square_decl();
        #meta::module_before { $helper }
        return Scale * square(side);
    } else {
        return Scale * side * side;
    }
}
```

The program body of `area<2>` calls `square`. The compiler body for
`@area<2>(3)` computes 18 directly. Only the selected arm is parsed.
The programmer is responsible for consistency between the two bodies.

Each structure specialization has a single [shared layout](#56-attribute-evaluation-order).
Prepare it for the program even if a compiler call needs it first.
Its fields belong to the type. Later uses do not replay its module
actions.

### 3.2 Code values and `#` insertion

Declare a builder with `fn1` at module scope and call it with `#`.
A builder name is one identifier. Only a visible module path or
import alias can qualify a call, as in `#std::check(ok)`. Reject
calls through types, objects and pointers. Builders have no receiver
or virtual dispatch. Reject `fn1` in a structure or `impl`, including
specializations. Both scopes can contain insertions.

A builder has no written result type. Neither the builder nor its
parameters take attributes. Every returning path must supply a
`meta::Code` fragment. Reject fallthrough. Register the header and
defer the body even for a full specialization or a builder without
binders. Builders have no function values and cannot be callbacks
or angle arguments.

The primary may have a forward declaration with the same header,
as for a [function family](declarations-and-preparation.md#33-function-and-family-forward-declarations).
Reject a written result, receiver or invalid specialization header
with [err-builder-header](diagnostics.md#err-builder-header).

#### Builder parameters and storage

A parameter `x: T` captures the entire expression (section 1.7.1).
Only a builder signature can use these three special forms.

| Form | Allowed positions | Substitution |
|---|---|---|
| `meta::Block` | First parameter only | `$body` supplies the caller's braced block |
| `meta::Name` | Parameter or fixed local described [below](#names-and-lookup) | `$name` supplies an identifier |
| `meta::Code` | Parameter, implicit result, compiler local declared with `let` or `let1` binding | `$part` splices a fragment |

Compute a `meta::Code` argument when the builder call runs. In
`#scope(#std::check(ok));` the inner call first produces the fragment
that `scope` wraps. Only a fragment requiring no block can be passed.

A block, name or capture cannot be copied, addressed, bound with `mut`
or used as an ordinary value. A mutable fragment binding permits
replacement. No special form can occur in a `fn` signature, function
type, field, array, pointer, container or specialization argument.
Resolve aliases and check deduction, defaults and patterns. Report
[err-builder-storage](diagnostics.md#err-builder-storage).
For `identity<T: auto>(x: T)`, both `identity<meta::Code>(part)`
and `identity(part)` fail for a fragment.

#### Construction and insertion

Use `meta::local { … }` to construct an immutable `meta::Code` from
the tokens inside the braces. The braces delimit the fragment.
A second pair supplies an ordinary block. A fragment may be empty
or leave a parenthesis, bracket or statement unfinished. Its braces
must balance.

```huc
let mut code: meta::Code = meta::local {};
code = meta::local { $code $first };
code = meta::local { $code $second };
```

Three steps determine what gets checked and when.

1. **Prepare the enclosing body.** Resolve each `$` binding and check
   its kind, even in a branch skipped during execution. An unselected
   compile-time body stays opaque (section 1.5).
2. **Construct the fragment.** Read the substitutions as the braces
   execute. The outer construction substitutes names even inside
   nested braced code. Keep the tokens, bindings, origins and block
   requirement of a splice. Copy string bytes now. A read after a
   handover is an error.
3. **Insert the result.** Read the insertion syntax before executing
   the builder. Save a supplied block and prepare it only at a reached
   substitution. Parse and check the completed items in the receiving
   scope before continuing. A new local is then visible.

A generated `if1` executes at step 3. Both arms participate in step 2.
With a negative `n` the ending of `item$n` below fails at construction.
Put the guard around the construction to skip it.

```huc
let code: meta::Code = meta::local { if1 ($n >= 0) { let item$n: i32 = 0; } };
```

**Position decides insertion.** A `#` at the start of a statement,
module item, member or attribute entry inserts during preparation.
Elsewhere `#f(x)` calls the builder in a compiler expression and
keeps the fragment. Every nested builder call needs its own `#`.

| Form | Meaning |
|---|---|
| `f(x)` or `@f(x)` | Call `fn` with values. The prefix forces compiler execution during preparation. |
| `let part: auto = #f(x);` | Call the builder when this compiler initializer runs. |
| `return #f(x);` | Return the resulting fragment. |
| `#f(x);` or `#part;` | Insert a builder result or a saved fragment here. |
| `#f(x): { work(); }` or `#part: {}` | Attach a block at insertion. |
| `#(flag ? #a() : #b()): {}` | Insert the selected fragment with an empty caller block. |
| `#meta::local { … }` | Insert in the current scope. |
| `#meta::module_before { … }` or `#meta::module { … }` | Publish module items [before or after the anchor](#module-actions). |

A builder call ends at its closing `)`. In a compiler expression
`let text: auto = #row(1).render();` calls `render` on the result.
At statement start `#row(1).render();` fails because insertion needs
`;` or `:` there. A direct `#meta::local { … }` ends at `}` unless
followed by `:`. The module actions end at `}` and take no semicolon.
For attributes see [section 5.5](#55-generated-attributes).

In `#f(@g())` the `@` forces `g`. In a compiler initializer `@#f(4)`
forces the builder during preparation. A bare `#part` is not an
expression. Reject discarded fragments such as `(#f(4));`, `@#f(4);`,
`part;` and a discarded builder call in a `for` update. An assignment
can keep the result. A builder call cannot stand for a program
expression such as the right operand in `total += #sum_of(xs);`.

Use [err-builder-call](diagnostics.md#err-builder-call) for the wrong
call form. If only a builder exists, point to the missing `#`.
Use [err-insertion-type](diagnostics.md#err-insertion-type) when an
insertion operand fails to supply a fragment.

Perform each insertion once per occurrence during preparation. A
program loop gets the same inserted body on every run. A compile-time loop
prepares a fresh copy on each iteration.

A **generation site** is the position of the `#` or module action.
An **insertion point** is where the resulting items belong. Keep each
token's **origin** and the builder's call chain for diagnostics. A
**module insertion anchor** is the top-level declaration or module
item whose completion releases queued code. If `app` requests a
specialization from `library`, the generated declarations stand in
the output of `app` and keep their `library` namespace.

#### Caller blocks

A builder can declare at most one `meta::Block`. It must come first
and takes no `mut` or default. It contributes nothing to the argument
count, deduction or specialization key. Every specialization keeps
the same requirement. Omit the block from the parentheses.

```huc
fn1 when(body: meta::Block, enabled: bool) {
    return meta::local { if ($enabled) $body };
}

fn run(ok: bool) -> void {
    let1 part: auto = #when(ok);
    #part: { first(); }
    #part: { second(); }
}
```

**Require `: { … }` exactly when the inserted fragment needs a block.**
Check a direct call against its header before running the builder.
An expression call cannot take a block. Its result remembers the
requirement even if empty. A saved fragment can be inserted many times
with different blocks. Point to the producing call for a missing block.
Reject `#when(ok);`, `#when(ok) { work(); }` and `#std::check(ok): {}`.
After `#std::check(ok);` a braced statement is independent.

Use the block parameter only as a placeholder in `meta::local`. Each
reached `$body` supplies a fresh statement block, with its braces,
scope, positions and import aliases. Repeated uses repeat its compile-time
work. Zero uses leave the supplied block unparsed. A skipped `if1`
arm contributes no copy. `if` prepares both arms.
`return`, `break` and `continue` act in the receiving code. Reject a
placeholder in an expression, a type body or a function body position.
Compile-time control flow requires its own braces, as in
`if1 ($Enabled) { $body }`.

```huc
fn1 repeat<Count: usize>(body: meta::Block) {
    return meta::local {
        for1 (let1 mut __i: usize = 0; __i < $Count; __i += 1) {
            if1 (__i == 0) { $body } else { separator(); $body }
        }
    };
}
```

`#repeat<4>(): { write_item(); }` prepares four calls and three
separators. `#repeat<0>()` still needs a block.

**A block cannot pass to another function.** A fragment needs a block
if its producing header declares one, it contains a block placeholder
or it splices a fragment needing one. Copies and assignments preserve
the requirement of the new value. A builder must declare `meta::Block`
to return such a fragment. No `meta::Code` parameter accepts it,
even after repeated splices. Reject `#scope(#when(ok));` even for
this simple wrapper.

```huc
fn1 scope(part: meta::Code) {
    return meta::local {{ $part }};
}

fn1 invalid(body: meta::Block) {
    let part: auto = meta::local { $body };
    let wrapped: auto = meta::local {{ $part }};
    return #scope(wrapped); // Error. The fragment still needs a block.
}
```

`return wrapped;` works here because the header declares a block.
A wrapper can also return a builder call that requires one, with
the caller supplying the block at the final insertion.
`#scope(#std::check(ok));` passes a fragment needing no block.

Do not construct, inspect, store, pass or take the address of the
caller block. Reject a block reference in a nested code literal,
another insertion's argument or attached block, or either module
action. Check again after splicing. Module actions and attribute
entries cannot receive caller blocks or fragments requiring them.
See [err-block-parameter](diagnostics.md#err-block-parameter),
[err-block-attachment](diagnostics.md#err-block-attachment) and
[err-block-substitution](diagnostics.md#err-block-substitution).

Nested insertions can each take their own block. For example, a
builder can insert `when` with a fixed block and use its own caller
block separately.

```huc
fn1 maybe_work(body: meta::Block, enabled: bool) {
    return meta::local {
        #when($enabled): { work(); }
        $body
    };
}
```

In `#maybe_work(ready): { finish(); }`, `ready` controls `work()`.
The following block runs `finish()` in either case. Passing `$body`
to `when`, including inside its attached block, would be an error.

A caller can also nest the two insertions directly.

```huc
fn1 locked(body: meta::Block, mutex: mut Mutex*) {
    return meta::local {{
        let __guard: LockGuard = LockGuard($mutex);
        $body
    }};
}

fn send_all(mutex: mut Mutex*) -> void {
    #locked(mutex): {
        #repeat<3>(): { send(); }
    }
}
```

The extra braces keep all three calls and both separators under one
guard. Leaving the outer block drops the guard, including on a return.

#### Substitutions

`$item` names a compiler variable, builder parameter or generic binder.
In a builder, an expression parameter supplies the captured expression.
A standalone insertion during preparation cannot read the incoming
arguments of that body. Use an angle argument or `let1` there
([err-preparation-value](diagnostics.md#err-preparation-value)).

| Binding | Tokens contributed |
|---|---|
| Captured parameter, including a string or view | The expression in parentheses |
| `meta::Block` | A fresh caller block at each reached substitution |
| `meta::Name` | The identifier without the dot |
| `meta::Code` | The tokens with their bindings, origins and block requirement |
| `std::String` or `std::StringView` value | One quoted literal containing the bytes |
| A `c8*` to the start of a literal, including `source_file()` | The full literal, even past embedded zeros |
| Type or family | The resolved binding, as in `$C<$T>` |
| Number | An exact typed spelling |
| Another [printable value](#19-the--evaluation-island-operator) | Its typed spelling, including qualified enumerators and functions |

An unchanged literal binding retains the literal's byte count.
A typed null can print as `as<T>(null)`. Reject other data pointers.
Never rescan a substitution as builder input. A `$` in a comment or
literal is data. Elsewhere it must introduce a substitution in braced
code. Scan the whole identifier. `$item_i` names `item_i`.

**List entries.** For a list binding, resolve the first bracket pair
during preparation. Write `$args[i]` with the compiler expression `i`
inside the brackets. Each `for1` iteration fixes its own index.
A `for` counter is unavailable then and gives
[err-preparation-value](diagnostics.md#err-preparation-value).
At construction, `$Types[i]` substitutes the bound type or printable
value. `$args[i]` substitutes that parameter under the table above.
In `$args[i][j]` the receiving code indexes the result with `j`.
When `table` is a single binding, `$table[i]` still substitutes only `table`.

**Whole lists.** Construct the substitutions for all entries and
keep them together as one bound item through splices. At insertion,
`$args` can supply a whole call argument and `$Types` a whole angle
argument or parameter type in `fn($Types) -> void`. For
`Tuple<$Types*>` apply the pointer to each substituted type.
Parse the surrounding list first, then [expand in place](#forwarding-arguments).
An empty list leaves no spare comma. Keep each entry's type, bindings
and source positions. Reject `1 + $args` even for one entry.

```huc
fn1 collect<Types: meta::Args>(name: meta::Name, args: Types) {
    return meta::local { let $name: Tuple<$Types> = Tuple<$Types>($args); };
}
```

With the [tuple example](examples/variadics.huc1) visible at
insertion, `#collect(.pair, n, ok);` for `n: i32` and `ok: bool`
constructs `Tuple<i32, bool>` from `(n)` and `(ok)`. Each inserted
use of a capture may execute the operand again.

A fragment boundary separates tokens, even across an empty fragment.
Given `let1 start: meta::Code = meta::local { return 1 };`,
`#meta::local { $start 2; }` fails at `2`, and
`#meta::local { $start + 2; }` returns `1 + 2`. Splicing a fragment
never joins identifiers or operators across boundaries.

Within one fragment, a `$` immediately after an identifier continues
that identifier. Append a name or the decimal digits of a nonnegative
integer. A substituted name can supply the prefix. Given `.hits` and
zero, `__i_$item` gives `__i_hits` and `$item$i` gives `hits0`. Reject
a negative ending at construction. Reject a float, type, code fragment
or captured expression as an ending during preparation.

A fragment has no destination type. Use [typed spellings](#5126-printing)
even when a later destination would imply the type.

| Value | Substitution |
|---|---|
| `0xFF` held in a `u64` | `255u64` |
| Lowest `i8` | `-128i8`, also in a matching `case` or enumerator |
| Three held in a `usize` | `3u64` on a 64-bit target, `3u32` on a 32-bit target |
| The `c8` byte 65 | `'\x41'` |
| Finite float | Decimal literal preserving all target bits, including `-0.0f32` |
| Infinity or NaN | [`bit_as`](#583-bit-reinterpretation-and-field-offsets) with the exact target bits |

Treat `isize` like `usize` at its signed target width. Keep a minus
as its own token. Apply the [signed range check](../huc0/huc0-specification.md#521-contextual-numeric-literals)
to the pair. An authored `3usize` keeps its spelling.

#### Names and lookup

A literal such as `.item` supplies one `meta::Name` argument. It
performs no lookup and declares nothing. Reject `_` and `._`. Member
selection and `offset_of<T>(.item)` keep their ordinary grammar.
A name can supply a label, field, variable, function or type. A C
field may be called `old`. A local declaration still rejects it.

Pass a name literal or forward an incoming name unchanged. On an
incoming name, `name.str()` makes a fresh `std::String` without
the dot. A string or view cannot bind a name parameter.

```huc
import std;

fn1 numbered<Number: u32>(base: meta::Name) {
    let mut word: std::String = base.str();
    word.append_number(Number);
    let name: meta::Name = meta::Name(word.view());
    return meta::local { let $name: c8* = $word; };
}

#numbered<42>(.item); // let item42: c8* = "item42";
```

Allow `meta::Name(view)` only to initialize an explicitly typed
immutable `let` in an executing builder. Require exactly
`std::StringView`. Evaluate it once and validate the entire byte
range as one [identifier](../huc0/huc0-specification.md#3-lexical-structure)
without a leading dot. Never trim bytes or stop at a zero. Reject
invalid input even for an unused local. Keep the construction
site for [err-builder-name](diagnostics.md#err-builder-name).

Copy the spelling before a temporary owner dies. For example,
`meta::Name(base.str().view())` copies during the full expression.
Keeping the view until the next statement would leave it dangling.
Clearing `word` before the return leaves `$name` as `item42` and
changes `$word` to `""`. The local permits only substitution.
Reject `name.str()`, forwarding the local and passing `meta::Name(view)`
directly to another builder. Generating `#make(.$name);` supplies a
fresh literal at each insertion.

If the builder needs to read a number, supply an eligible angle
argument, as in `#numbered<42>(.item)`. An ordinary `i: u32` local
of a running builder is unavailable when preparing `#numbered<i>`.
The builder can instead generate the call with
`code = meta::local { $code #numbered<$i>(.item); };`.

A substituted type, family, enum value or function carries its binding,
including a private identity. Preserve the function type and distinguish
an exact implementation from a virtual slot. Keep the
[completeness context](declarations-and-preparation.md#definition-and-completeness-contexts)
of each supplied C type. For HUC types use the facts at preparation.
Keep the [foreign name checks](#5127-names-in-another-modules-section)
when printing a C function.

Resolve plain generated names, name substitutions and the caller
block at insertion. In `meta::local { return self.count; }`, `self`
belongs to the method receiving the code. A capture retains its
[original declarations](#using-and-forwarding-captures).
The compiler never renames a helper to avoid a collision. A duplicate
in one scope follows ordinary declaration rules.

A module site takes complete declarations, a type takes members, an
`impl` takes its permitted items, and a block takes local declarations
and statements. A generated module path uses the full name of a visible
module, such as `app::shapes::Point`. Written aliases remain available
in the caller's own block. Ordinary cross-file lookup requires `pub`.
A returned fragment belongs to its caller's `#`. A site in a deferred
definition belongs to that definition's file, even if another file
requested the specialization. An inserted declaration is private unless
it says `pub`.

#### Strings, names and rendering

The compiler supplies `std::String` for owned mutable bytes and
`std::StringView` for read-only borrows. Use them in program bodies
and compiler bodies. A compiler local declared with `let` suffices for quoting
bytes. On a captured view, `$x` still inserts the view expression.

```huc
import std;

let1 text: std::StringView = std::StringView("hello", 3);
#meta::local { let prefix: c8* = $text; } // let prefix: c8* = "hel";
```

Substitution quotes the entire byte sequence once. Escape quotes,
backslashes, control bytes and invalid UTF-8 bytes with the
[HUC0 literal rules](../huc0/huc0-specification.md#32-literals).
A hex escape consumes exactly two digits. A dollar sign stays literal.
Adjacent literals concatenate, so `"unknown " $text` yields
`"unknown hel"` for the view above. A compiler view contributes
a literal convertible to `c8*`. Pass its length too when reconstructing
a counted view.
For the three bytes `61 00 62`, use
`std::StringView("a\x00b", 3u64)` on a 64-bit target. The pointer-only
constructor stops at the first zero. A captured view expression retains
its own type.

The only public operation of `meta::Code` is `render()`. Each call
returns a new `std::String`, even for incomplete code. Separate logical
tokens with one ASCII space, without leading or trailing space. Discard
comments and source spacing. Preserve literal contents and adjacency
that forms an operator such as `>>`. Two `>` tokens joined across
fragments stay separate. A caller block placeholder renders as
its spelling, for example `$body`, without the caller's statements.
Likewise a whole list renders as `$args` or `$Types` with its
written name, even when empty.
With `x = -1i32`, `meta::local { a-$x }` renders as `"a - - 1i32"`.
Rendering loses binding information. Text cannot construct a fragment.

#### Module actions

`#meta::module { … }` and `#meta::module_before { … }` are standalone
insertion items. Both require complete module items. Neither takes
a semicolon, a caller block or a fragment needing a block.
Only preparation of the program may publish declarations. A reached
module action in a compiler body gives
[err-module-action](diagnostics.md#err-module-action).

A builder can return a fragment containing either action. Constructing,
saving or rendering the fragment publishes nothing. Perform the action
only when preparation reaches it in the inserted code. The insertion
determines the file and namespace. Splice saved declarations with
`#meta::module { $code }`. A specialization written in another file's
namespace cannot add ordinary declarations there.

```huc
fn1 count_calls(name: meta::Name) {
    return meta::local {
        #meta::module_before { let mut __calls_$name: u64 = 0; }
        __calls_$name += 1;
        #meta::module {
            fn calls_$name() -> u64 { return __calls_$name; }
        }
    };
}

fn work() -> void { #count_calls(.work); }
```

The outer construction substitutes `$name` in both actions. Place
`__calls_work` before `work`, keep the increment in `work` and publish
`calls_work` afterward. Two calls to `work` make `calls_work()`
return 2. When a declaration needs the completed type, publish it
afterward.

```huc
struct Packet {
    let value: u32;
    #meta::module { let packet_bytes: usize = size_of<Packet>(); }
}
```

`module` publishes in order after its anchor. `module_before`
processes output after the site's computation and makes it visible from that
point. Place its declarations before the anchor. Processing placed code
must generate no further module code while that processing is active.
A body queued by it may generate module code later.

A module action uses the function, structure or `impl` being prepared as
the anchor. A method body written in the structure has an implicit `impl`
immediately after the structure or, for a queued method, at the end of the
requesting file. A queued function is its own anchor. A structure is the anchor
for the compile-time items in its body and in its generic `impl` blocks, which
run with it. An item that only requests a specialization never becomes its
anchor. Earlier items see neither the generated declarations nor the body's
changes to `let1` storage. Module-scope actions anchor at their own item.
Preserve the generating file, namespace and ownership.

Late ordinary names remain private to the preparation that generated them.
Late specializations and `impl` blocks apply prospectively, subject to the
existing late-specialization and late-generic-impl errors. Import/request
order can therefore affect generation and overload choices; earlier resolved
calls never change. The complete timing, visibility, late-state, and printing
rules are in [Declarations and Preparation §3.4](declarations-and-preparation.md#34-generated-code).

Pending output cannot satisfy a reference above that boundary. Write a
forward declaration or use `module_before` when the current declaration
needs its helper.

### 3.3 Code owned by functions

A builder returns a fragment. A standalone call inserts the
fragment into the surrounding body.

```huc
fn1 counter_decl() {
    return meta::local { let mut generated_counter: i32 = 0; };
}

fn main() -> i32 {
    #counter_decl();
    generated_counter += 1;
    return generated_counter;
}
```

The declaration enters `main` at the `#`. In a compiler expression
the call returns the fragment for later use. Combine fragments
through substitution as in `meta::local { $counter $limit }`.
The builder can come from another file.

A function can insert code into its own body. Each preparation
processes the insertion.

```huc
fn answer<>() -> i32 {
    #meta::local { let result: i32 = 42; }
    return result;
}

fn use_answer() -> i32 {
    let folded: i32 = @answer(); // The compiler body has its own result.
    let live: i32 = answer();   // Program definition contains its own result.
    return folded + live;
}
```

The compiler body of `answer` needs its own `result` to compute 42.
The program body also needs `result`. Neither inserts that local into
`use_answer`.

To publish a function and its label together, generate them in one
fragment.

```huc
import std;

fn1 make_helper(name: meta::Name) {
    let spelling: std::String = name.str();
    return meta::local {
        fn $name() -> i32 { return 42; }
        fn helper_label() -> c8* { return $spelling; }
    };
}

#make_helper(.answer);
```

The insertion supplies `answer` and `helper_label`. The latter
returns the literal `"answer"`. The string itself is destroyed
when the builder returns.

Each preparation runs its own `@` expressions and insertions. A
builder that reads mutable compiler storage can therefore return
different code on successive calls. Prepare a program definition
and publish its ordered module output once per translation unit.
A compiler call never replaces that work. Separate insertions,
compile-time loop iterations and specializations keep their own effects.

Share a generated module declaration only when the canonical namespace,
lexical naming context, tokens and bindings at corresponding positions
all agree. Ignore whitespace and comments. Two fragments can both
render as `"return read ( ) ;"` and refer to different functions. A
bound reference also differs from a spelling left for lookup. Keep
all origins on a shared declaration. Report any conflicting duplicate
with both origins.

**A generated `let1` is never shared.** Its initializer runs in the compiler
and may change compiler state, so sharing would hide whether it ran once or
twice. A second generated module-level `let1` with the same name is a
duplicate-declaration error, also when its tokens are identical:

```huc
let1 ticket_decl: meta::Code = meta::local { let1 ticket: i32 = next_ticket(); };
#meta::module { $ticket_decl }
#meta::module { $ticket_decl } // Error because both actions declare ticket.
```

`next_ticket` runs once, for the first declaration. The error names both
origins. A program that wants one such binding declares it once in its
source, and the generated code names it.

Sharing must not change a reported position either. A `source_file()` or
`source_line()` value that is read through a shared declaration must be the
same for all its origins (section 5.10).

### 3.4 Parsing, diagnostics, and source locations

Parse inserted tokens as HUC1 in the receiving context, including
families, `impl`, `specialize`, compile-time control flow, `let1`, `@` and `#`.
Preserve token boundaries and bindings. Substitute each reached
caller block before checking its names, labels and loop exits.
No insertion can add an import, a foreign module section or a C block.
Process items in order.
Deferred bodies stay deferred. Resource limits apply to recursive
generation.

Ordinary names require prior declarations. Resolve labels over the
complete prepared block, including labels inserted after their first
use (section 5.8.2). A compiler call also needs a checked body;
pending module output cannot satisfy it. Reject conflicting late insertions
instead of replaying earlier preparation. The printer records resolved call
targets and emits distinct names for overloads, so changed printed positions
cannot trigger different overload choices. HUC0 repeats overload selection only
for constructors. Only an unused init can be missing there, so the choice stays
the same ([Printing](declarations-and-preparation.md#printing)).

HUC0 independently parses and validates the final emitted program. HUC1 and
HUC0 should share syntax and semantic-checking rules, not trust an unchecked
private object format. The printable HUC0 boundary remains unchanged.

Keep the original buffers immutable. Record an origin for each token,
including tokens contributed by another fragment, a capture or an
attached block. A syntax node can cover several spans. Keep the lexical
context, namespace and import chain separate from physical positions.
Map printed HUC0 ranges back to all relevant origins.

A generated `source_file()` or `source_line()` reports its generation
site (section 5.10). For an error in a caller's block, point into that
block. For a generated error, point at the offending token in the
braces. Include the insertion or action, the module anchor if applicable,
the builder and specialization chains, and the output location when
available. For a block error include its parameter and point to
the attachment or the substitution that failed.

Use the same origins for warnings. The [diagnostic reference](diagnostics.md)
gives the messages and examples. Attach the
[note-insertion](diagnostics.md#note-insertion) and
[note-specialization](diagnostics.md#note-specialization) locations
when available. Keep errors in a selected body distinct from unchecked
operations reached only during execution (section 5.8). For a queued body,
trace the first request for each body from the failing operation outward.
A mandatory method's trace leads to the first program use that requires the
structure's definition. For a compiler call show the actual failing invocation,
even when earlier calls succeeded.

### 3.5 Limits of code generation

Build code with `meta::local`. The bootstrap has no public parser for
computed strings, structural editing API, automatic name generation
or general operator overloading. Neither strings nor fragments
implement `+`. For messages use `append` and `append_number`. For code
substitute fragments. Generated loops follow HUC0 specification
section 7.3.

### 3.6 Explicit compile-time errors

`meta::error(message)` accepts one compiler-known string literal or
`std::StringView`. Report a different kind or count with
[err-text-argument](diagnostics.md#err-text-argument). The operation
returns `never`. When reached, report the supplied bytes as
[err-user](diagnostics.md#err-user) and fail the translation. It has
no program definition.

A helper running in the compiler can build a message from a value.

```huc
import std;

fn bad_width<>(bits: usize) -> never {
    let mut message: std::String = std::String("unsupported width ");
    message.append_number(bits);
    meta::error(message.view());
}
```

An `if1` can reject an invalid request during preparation.

```huc
fn bounded_count<Count: usize>() -> usize {
    if1 (Count > 64) {
        @meta::error("bounded_count requires Count <= 64");
    }
    return Count;
}
```

This check runs when the compiler prepares either kind of body.
An unselected `if1` arm or an unrequested deferred body does not execute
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
        if1 (meta::for_program()) {
            panic("negative count");
        } else {
            meta::error("negative count");
        }
    }
    return n;
}
```

The [`meta::for_program()` query](#what-is-being-prepared) selects the
operation while preparing the body. The `if` decides whether
it runs. Thus `@checked_count(7)` yields 7 and `@checked_count(-1)`
reports `negative count` with [err-user](diagnostics.md#err-user).
Writing `@meta::error` here would run the check during preparation,
before the `if` could guard it.

#### Two checks with explicit timing

The [standard library](../../lib/std.huc1) defines `fn check<>` on a
boolean value and `fn1 check` on a captured boolean expression. The `fn` calls
`meta::error` on failure. The builder inserts a test with its spelling and
source position. The test evaluates the condition once if reached.

| In a program body | Result |
|---|---|
| `#std::check(false);` | Fail when the program reaches the test. |
| `@std::check(false);` | Fail during preparation, even in `if (false)`. A skipped `if1` arm has no effect. |
| `#std::check(n > 0);` | Insert a test of the program variable `n`. |
| `@std::check(n > 0);` | Error if `n` is a program variable. |
| `#std::check(@test());` | Compute `test()` now and test the result in the program. |

A bare `std::check` runs on actual values during compiler execution.
Reject it in a program body with [err-phase-escape](diagnostics.md#err-phase-escape).
If a module-level `let1 mut count: i32` starts at zero, the following
statements in a running builder check different values.

```huc
count += 1;
std::check(count == 1);  // Reads 1 when the builder runs.
#std::check(count == 1); // Kept 0 during preparation. Fails when reached.
```

## 4. Compile-time execution model

The language specifies observable results, not a particular evaluator. A
conforming implementation may interpret typed HUC IR, compile it to a sandboxed
VM, or use another equivalent technique.

Code that runs in the compiler follows HUC semantics for the selected
target. Ordinary value operations compute the same results as in the
program or fail with an error. A function can deliberately choose
different behavior by reading compiler state or testing `meta::for_program()`.
The compiler does not prove the two branches equivalent. Any `fn` with an
available HUC body can run in a compiler call. Check operations along the
path actually executed (section 4.1).

Compile-time values have HUC value semantics. Raw addresses into the compiler
process are not materializable and must not be used as stable declaration or
type identities.

A compiler call can use compiler locals, call compiler APIs directly
and assign `let1 mut` storage (section 1.8). A builder returns a
fragment. Functions can compute its inputs. Respect the
[storage restrictions](#builder-parameters-and-storage) in either
kind of body.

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
- undefined behavior, which is an error (section 4.1).

These limits apply to deferred and ordinary code alike; an unsupported
operation cannot be hidden inside a deferred wrapper. Explicit compiler APIs
have only their separately specified capabilities. Future tracked compiler APIs
may read declared inputs, such as files, but do not make arbitrary runtime APIs
evaluable.

### 4.1 Running functions in the compiler

A `fn` takes values. The compiler needs its HUC definition
and all its argument values. A program variable cannot supply an
argument to `@f(n)`. Report [err-eval-runtime](diagnostics.md#err-eval-runtime)
if evaluation needs runtime storage. Use a builder for an unevaluated
operand (section 1.7.1).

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
error with the evaluation call stack, never host undefined behavior:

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
  bytes, but a value that holds a HUC structure that was not built is an error
  in each whole-value operation: the ordinary copy of a Basic value, a `copy`
  expression, and a relocation (HUC0 specification section 4.9.8);
- destroying an empty Advanced slot. Construction may replace a value
  without cleanup, but leaked resources still follow section 4.3;
- relocating an enclosing object that carries a live `[norelocate]` payload;
- `drop` on an Advanced place whose lifetime ended or that is missing a
  required part. Restoring an ordinary field permits cleanup. Rebuilding only a
  virtual base does not restore the derived object (section 5.11, HUC0
  specification section 7.6).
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
at return. A capture has no value to hand over (section 1.7.1).
Returning a marked relocatable local ends it before the remaining cleanups.
At handover the evaluator preserves unwritten scalar data, but
reports a missing HUC
subobject, or a live non-relocatable object in an Advanced owner's byte array.
It reports access through a pointer derived from the value before handover. A
pointer to a separate allocation can still be used while that allocation lives.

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

A non-generic function cannot name `let1 mut` storage directly. It may still
change compile-time objects through pointers it receives, including a borrowed
receiver (section 1.8). Actual `u8` and `c8` objects, such as string literal
bytes or `Vector<u8>` elements, are accessed like any other values. Viewing an
object of another type as bytes through `u8*` or `c8*` is deferred; it needs a
byte-level model of target representation. Constructing and accessing typed
payloads inside byte-array storage is supported: the evaluator tracks target
offsets, live payloads, and written bytes without exposing another type's raw
representation. Check the remaining space and target alignment at each executed
`init_at`, Advanced `drop_at`, scalar load and scalar store. A dynamic offset
can fail even when no static [warn-byte-slot](../huc0/diagnostics.md#warn-byte-slot) was possible.

Eligibility is checked along the executed path, following the call chain into
ordinary and concrete generic callees. An unsupported operation in a branch
skipped during execution does not prevent evaluation. That branch must still be
valid HUC and undergo normal parsing and type checking; it does not receive the
opaque-body exemption of an unselected `if1`. Reaching an unsupported operation
or exceeding an evaluator resource limit is an error with the call stack. There
is no fallback to a runtime call.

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

The evaluator runs a checked compiler body. Local insertions belong
to that body. They are parsed and checked before execution. A reached
module action is an error. For work that belongs only in the program,
put `if1 (meta::for_program())` around the action and the code that
uses its declarations.

### 4.2 Repeated compiler calls

Each compiler call behaves as if the compiler freshly prepared the
body and then ran it with the call's arguments. Repeated calls
with identical arguments still run, including their preparation-time
operations, permitted changes to compiler state, and `meta::error` checks.
This applies to non-generic functions, deferred helpers and builders.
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

Every non-generic user `fn` still needs a program definition. A deferred
function used only by the compiler needs none. A later program call
requires its own preparation and module output (section 1.7).

### 4.3 Compile-time allocation

Two compiler operations allocate memory while code runs in the compiler:

```huc
meta::allocate<T>(count)          // mut T* to count empty slots
meta::deallocate<T>(slots, count) // releases them
```

`allocate` returns a pointer to `count` suitably aligned empty slots for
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

Both operations exist only in compiler execution. The library allocator
uses `meta::for_program()` so the same container works in both bodies.

```huc
extern "C" {
    #include <stdlib.h>
}

fn allocate_slots<T: auto>(count: usize) -> mut T* {
    if1 (meta::for_program()) {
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
operand, a compile-time clause, or a `let1` initializer, every live allocation
must be reachable from `let1` storage. An unreachable allocation is reported as
a leak. At the end of the translation unit, after module-level `let1` values
are destroyed, no allocation may remain.

Pointers into compiler allocations never become runtime values. Use
a [string substitution](#strings-names-and-rendering) to copy bytes
into the program. A compiler-only use adds no runtime allocation.

**Ownership of names, code and strings.** A name parameter exposes
only its spelling and `str()`. A constructed local owns a validated
copy for substitution. The spelling returned by `meta::expr` is a
read-only view valid until translation ends. Reject writes even through
an alias or cast ([err-eval-access](diagnostics.md#err-eval-access)).
A copy of a fragment retains its bindings, origins and requirement for
a block. Replacing a mutable binding never changes an earlier copy.
There is no implicit initializer. An implementation can share immutable
storage provided it snapshots substitutions and reports failures at
the specified point.

`std::String` is an Advanced owner. A `std::StringView` borrows bytes
and is usable only while its owner keeps those bytes alive. The string
returned by `render()` follows the same cleanup and
[err-eval-leak](diagnostics.md#err-eval-leak) checks as any other owner.
Release translation storage on success, failure and cancellation.

## 5. Staging additions to the runtime language

The [HUC0 specification](../huc0/huc0-specification.md) defines runtime semantics.
This section defines syntax and preparation rules that HUC1 adds, including
features that must disappear before HUC0 is printed.

### 5.1 Source, keywords, and imports

HUC1 imports HUC1 modules. HUC0 imports HUC0. Resolve the compiler's
`std` directly. For a user module such as `app.io`, the three forms
`import`, `import1` and `pub import` search all configured
roots for `app/io.huc1`. A HUC0 file in an earlier root does not hide
a HUC1 module. Resolve equivalent paths to one provider.

| Available sources | Result |
|---|---|
| Neither file | [err-module-not-found](../huc0/diagnostics.md#err-module-not-found) |
| Only `app/io.huc0` | [err-huc0-import](diagnostics.md#err-huc0-import) with both paths |
| One `app/io.huc1` with or without a HUC0 file | Use the HUC1 file |
| Distinct HUC1 providers | [err-module-identity](../huc0/diagnostics.md#err-module-identity) |

Moving a module to HUC1 requires HUC1 versions of its imports.
`#` introduces a builder call or insertion (section 3.2). A `$`
introduces a substitution in braced code. A name literal starts
with a dot followed by a name, including a keyword.

The HUC0 keywords `union`, `enum`, `switch`, `case`, `label` and
`goto` are reserved in HUC1 too. `default` remains an identifier. Use `enum_as`
with the same type and value operands as in HUC0 specification section 5.5.
The [intrinsics](../huc0/huc0-specification.md#34-core-intrinsic-names)
`bit_as`, `size_of`, `align_of` and `offset_of` take a type in
angle brackets. The type may depend on the current specialization.

**Entry names.** For a parameter list named `args`, including
`args: Types*`, reserve unqualified names starting with `args_` and a digit for
the [parameters of the list](#variadic-families), even for an empty list. Use the declared
parameter name, an underscore and a zero-based decimal index without leading
zeros. With `pieces: Types` the eleventh entry is `pieces_10`. Leading
parameters do not affect the index. Reject `args_00`, `args_1abc` and
out-of-range indices. A reserved name never falls back to a module variable.
`args_count`, `Types_0` and the field in `record.args_0` stay free.

Check each header with its own names. Check a local or generated
declaration only when preparation reaches it. A conflicting
declaration gives [err-reserved-name](../huc0/diagnostics.md#err-reserved-name).
Print each header with its own expanded names. In a builder
`$args_0` and `$args[0]` substitute the same capture.

The root and imports form one translation unit. Each source is processed once,
with its own lexical environment and isolated compiler state. An import merges
the dependency's completed state into the importer; later values win without
changing a dependency or sibling's saved state (section 1.8.1).

HUC1 keeps strict namespace ownership even for its root: a `module` section may
reopen only the file's own namespace. Another module's specialization or its
`impl` uses `specialize module.name` (section 1.3). HUC0's more permissive
root-file rule does not change this source check.

`import` gives runtime and compiler-only access. `import1` gives
compiler-only access without a runtime dependency. There is no `pub import1`.
All forms share one file-wide duplicate-import check. Families and `let1` follow
ordinary `pub` visibility. A specialization has no `pub` of its own. A private
caller-defined type may be passed to a generic: the generic uses the supplied
type identity, not permission to spell its name.

**Compiler-supplied modules.** Reserve `meta` and `std` as top-level
names and module roots in HUC1. Both remain identifiers. Local names
can coexist with the module qualifiers. Every file already has
`meta::`. Write an import for `std`. Neither name authorizes a search
of project paths. Standalone HUC0 reserves neither root.

| HUC1 source | Result |
|---|---|
| User module `meta`, `std`, `meta.tools` or `std.io` | [err-reserved-name](../huc0/diagnostics.md#err-reserved-name) |
| Top-level `struct meta` or `struct std` | [err-reserved-name](../huc0/diagnostics.md#err-reserved-name) |
| Local `args_0` in a function with `args: Types` | [err-reserved-name](../huc0/diagnostics.md#err-reserved-name) |
| Any import of `meta`, with or without an alias | [err-builtin-import](diagnostics.md#err-builtin-import) |
| `import app.meta;`, `import app.std;` or `import app.tools as std;` | [err-import-alias](../huc0/diagnostics.md#err-import-alias) |
| `import app.meta as tools;` | The user module is available as `tools::` |
| `import std;` or `pub import std;` | The supplied library is visible, with re-export in the latter case |
| `import1 std;` | Its public names are available only in compiler code |

Apply the alias rule to all import forms. An alias of `_` binds no name.
An unavailable child such as `import std.io;` has no supplied provider
and gives [err-module-not-found](../huc0/diagnostics.md#err-module-not-found).

With `import std as s;`, write `#s::check(test);`. Its output can name
the canonical `std::check_failed`. A retained call needs `import`. Importing
`std` gives user C no access to the library's C declarations, macros or header
guards. See [C integration](c-integration-staging.md#4-printing-and-independent-lowering).

`fn1`, `if1`, `for1`, `while1`, `let1` and `import1` are indivisible
keywords. Use `fn` for value calls, `fn1` for code builders, `struct`
for structures, `union` for native unions and `enum` for closed enums.
An angle header, including an empty `<>`, declares a family. A
builder always denotes a family. Reject `fn0`, `fn2`, `struct1`,
`struct2`, `let2`, `if2` and `import2` in those grammatical positions
with [err-phase-keyword](diagnostics.md#err-phase-keyword).
There is no `var`. The word `in` remains an identifier. Use a
three-part header for `for1` and `for`.

`mut?` is one token, like `let1` (section 5.13). No whitespace may stand
inside it: `mut ? T*` is an error, and the message says to write `mut?`.
After `::`, `.`, or `->`, a keyword is read as a name, so the word there is
the name `mut` and no `mut?` token is formed: `c::mut?1:0` means
`c::mut ? 1 : 0`. `type_of` is a reserved name, like `size_of`
(section 5.14).

Binder, pattern, and request lists allow one trailing comma, as call argument
lists do. An empty list has no comma. `@` has unary precedence; family requests
have postfix precedence. Neither language has `++` or `--`; use compound
assignment. Both use leading-zero octal: `0100` is 64 and `089` is invalid.

The printer keeps program code and materializes compiler values
by writing their HUC0 spellings.
Generated tokens are parsed and checked where inserted. Printed HUC0 is
checked independently before LLVM lowering. Arbitrary compile-time programs
are not promised to terminate.

### 5.2 Inference, arrays, and concrete output

A local, a `let1` or a global may use `: auto` if it has an initializer. It
deduces one type, not a reference or expression category. `auto` may also
stand for a part of the type (section 5.2.1). Fields, runtime parameters and
results need explicit types; binders have their own rules. An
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
with `#` to choose an option. Builder declarations, `let1`, `import1`, `if1`,
`for1` and `while1` take no attribute lists. A generic `let` has
attributes and `mut` on the name only on its inner declaration.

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

**Construction of a generic structure.** Write the structure's
angle arguments, as in `Tuple<i32, bool>(42, true)`. HUC1 has no
implicit or user-written deduction guides. The compiler needs the
type before it can prepare the fields and [add the fieldwise
init](#5151-the-inits). For `Tuple` even the field count depends
on the arguments. Looking at the inits first would be circular.

Use a [generic factory](use-cases-and-examples.md#451-factory-functions)
to infer a result type from operands. Its parameter types determine
the binders and its result type names the structure. In
`let pair: auto = pack(42, true);` deduction selects `pack<i32, bool>`.
The local takes the declared result type `Tuple<i32, bool>`.

**Other limits.** A local's type cannot introduce a named binder.
Use [`type_of`](#514-type_of) to name a part afterward. A value
type has no `mut` on a name to strip during deduction.

### 5.3 Layout and property queries

Each query takes one object type. Only `offset_of` takes a field path.
None takes a value argument, can be overloaded or serves as a function
value. See section 5.14 for `type_of`. Reject `void`, `never` and recursive
layout by value. Layout queries require a complete runtime type. A property
query inspects an object type and does not request a family specialization.

| Query | Result |
|---|---|
| `size_of<T>()` | Target representation size, as `usize` |
| `align_of<T>()` | Target alignment, as `usize` |
| `offset_of<T>(.field)` | Byte offset of a field from the start of `T`, as `usize` (section 5.8.3) |
| `is_basic<T>()` | Whether the type is Basic; arrays follow their elements |
| `is_relocatable<T>()` | False exactly for non-relocatable types, including propagation |
| `is_copyable<T>()` | Whether `copy` is supported |
| `is_default_initializable<T>()` | Whether default initialization is supported |

A function type, plain or `[virtual]`, is Basic, relocatable, and copyable,
and it can be default-initialized, to null (section 5.12.1).

A fragment is an immutable compiler value. For `meta::Code` the
three properties `is_basic`, `is_copyable` and `is_relocatable` are
true and `is_default_initializable` is false. Its special storage
rules still apply. Neither `meta::Name` nor `meta::Block` is an
object type for these queries. All three lack a runtime layout.
Report [err-type-query](diagnostics.md#err-type-query) at an invalid
query.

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
with a default `init`. A derived object can still build the part of an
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
with a default `init`, written or added, and arrays whose elements
support it. `[noinit]` on a binding does not change the answer for the
binding's type. A `[noinit]` field can change the answer for the structure
that declares it, because it changes which inits HUC1 adds
(section 5.15.1). Whether HUC1 adds a `copy` is decided for each selected
structure specialization body, and it is not used as a specialization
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
specialization has no written `copy`, and HUC1 adds none: its field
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

- **Errors are per specialization.** `Aligned<f32, 3>` is an error because
  3 is not a power of two. `Aligned<f64, 2>` is an error because 2 is below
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
  `mut` on the name. Attributes belong only to the inner `let` and are
  deferred with the selection body. They are checked when that declaration
  is reached (section 1.4).

### 5.5 Generated attributes

An attribute list entry can insert a builder result, a saved
fragment, `#meta::local { … }` or a parenthesized expression yielding
a fragment. End the entry before `,` or `]`. Delimiters inside the
operand, as in `#make<T, U>()`, do not end it. Generated and written
entries can be mixed.

```huc
module gpu_attrs;

pub fn1 kernel<Gpu: bool>() {
    if (Gpu) {
        return meta::local { callconv(gpu_kernel), launch_bounds(256) };
    }
    return meta::local {};   // no attributes on the CPU
}
```

```huc
module app;
import1 gpu_attrs;

fn [#gpu_attrs::kernel<Gpu>()] saxpy<Gpu: bool>(...) -> void { ... }
```

`saxpy<true>` is prepared with `[callconv(gpu_kernel), launch_bounds(256)]`.
`saxpy<false>` is prepared with no attributes and appears in HUC0 as
`fn saxpy(...)`.

- **Result.** Require zero or more comma-separated attributes. Reject
  a semicolon, a caller block, a module action or a fragment requiring
  a block. See [err-generated-attributes](diagnostics.md#err-generated-attributes).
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
retained program definition: a runtime function or a `let` global. For a
non-generic declaration, this uses the declaring module's state. For a
specialization, prepare the header attributes at the point specified in
sections 1.5 and 5.4. Use the defining module's working state or the fresh
private view of a late preparation. It never uses the state of the importer
that requested it. A generic type's layout therefore depends only on its
definition and its angle arguments.

**Compiler calls.** Prepare each compiler body in the requester's current
compiler state. Run its function and statement attribute expressions and
builders afresh, including any changes to compiler state. Check these
attributes without changing what the call computes. Structure layout comes from
the shared type. Local declaration attributes `[noinit]` and `[result]` retain
their meaning.

**`[fieldwise]` belongs to the type.** The declaration of an `init` or of
a `copy` in the prepared structure fixes the mark for that specialization,
also when a `#` entry generates it. A fieldwise init or copy is complete
there, and it has no later definition. Running one in a compiler call
evaluates its attributes again, but that never changes what the function
does, or what `is_copyable` and `is_default_initializable` report
(section 5.15).

### 5.7 Non-generic overloads

HUC1 selects a non-generic overload by the number and types
of the arguments other than the receiver. The printer gives
each function or method its own name. HUC0 repeats selection
only for constructors, using the `init` declarations in the
printed structure. Rank matches in this order.

1. exact type matches;
2. built-in lossless numeric promotions;
3. pointer conversions: dropping `mut`, and converting up to a base
   (HUC0 specification section 4.10.6). Fewer steps up are better. For the
   same structure, keeping `mut` is better than dropping it.

[Expand known lists](#forwarding-arguments) before comparing
argument counts or conversions. Select a structure specialization
before looking up its members. A method or constructor can use the
structure's list. Expand it before checking for duplicate signatures
and ranking overloads. Each entry has the same rank as an individually
written parameter. Constructors and virtual methods cannot declare
their own lists.

For an empty list, `init(&mut self)` and `init(&mut self, args: Types)`
coincide. Guard the first with `if1 (Types.size() != 0)` to keep the
second for every length.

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
differ only in receiver form. Rank the non-receiver parameters first,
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

Each expanded value parameter has its own lifetime. In
`mut args: Types`, `args[0]` and `args_0` name the same direct
parameter. Moving it cancels its cleanup. In `mut items: Item[2]`,
`items[0]` names an array element. Moving it leaves cleanup due.
After moving `args[0]` a second move through `args_0` gives
[err-inactive-root](../huc0/diagnostics.md#err-inactive-root) and
[note-moved](../huc0/diagnostics.md#note-moved). The other entries
keep their states. A capture has no such slot. Check the expressions
where they are inserted. Direct fieldwise construction can
initialize a [non-relocatable](../huc0/huc0-specification.md#613-non-relocatable-types)
field in place. A non-relocatable value parameter already occupies its
own place and cannot be transferred to that field.

**Guards and warnings.** Apply HUC0 specification section 5.1 to each
prepared full expression after compile-time control flow and insertion, before
folding runtime conditions. An `old` marker inside a call in the right
operand of `&&` or `||` or in either value arm of `?:` is an error
([err-guarded-old](../huc0/diagnostics.md#err-guarded-old)).
An `if1` selects statements. The discarded branch contributes no
marker, and each selected statement keeps its own full expressions.

Apply the [shared warnings](diagnostics.md#shared-diagnostics) to the
resolved program, including inserted operations. Check the actual
receiver kind, bindings, layout and storage of each specialization.
A capture alone creates no local slot whose address could
escape. Check global initialization order after the program is complete.

Suppose `Holder<T>` has a mutable `item: T`. The statement
`holder->item = flag ? wrap(old holder->item) : make<T>();` is an
error for every `T`. An `if` separates the assignments. In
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
through the fixed binding `holder` would attempt a second destruction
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
- **The scope rule is checked after compile-time constructs are resolved**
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

An executing compiler function uses `if`, `switch`, `goto`,
`for` and `while`. A `for` uses plain `let` in its header. That
storage belongs to the compiler call, not the runtime program. `for1` instead
uses `let1` and prepares a deferred body once per iteration.

Function-local `let1 mut` bindings with scoped cleanup and their direct
fields admit `drop` and `.[active]`. Module-level `let1` bindings and
captures do not. Only Basic `[noinit]` locals change state on a flag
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

The enum keeps its type in overload selection, type queries and angle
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
definition still has a program body.

After substitution, check the exact representation type of `enum_as`.
`enum_as<Kind>(2u8)` yields `Kind::number`. If a binder supplies `3u8`,
diagnose `enum_as<Kind>(3u8)` at the request, even in an untaken `if`. For a
computed input, diagnose an unnamed value when required [constant evaluation](#585-constant-initializers)
or compiler execution reaches the conversion. Leave a runtime-dependent
conversion explicit in the printed program.

Print a materialized value with the original qualified enumerator name.
The value of `Kind::word` prints as `Kind::name`. In the declaration,
retain `word = Kind::name`. Printing `word = 1` would cause a duplicate
when HUC0 checks the output. Preserve the order of all enumerators.

#### 5.8.2 Labels after preparation

After compile-time control flow and insertion, collect all labels in every block
of the prepared function or method. Reject duplicate names within a
block and shadowing of any enclosing label before resolving jumps.
Apply the [HUC0 jump rules](../huc0/huc0-specification.md#732-labels-and-goto)
to the resulting declarations, including inserted `[noinit]` bindings.
A discarded `if1` branch contributes no labels or jumps. Check both arms
of an `if`, even when its condition is constant.

```huc
fn twice() -> void {
    for1 (let1 mut i: usize = 0; i < 2; i += 1) {
        #meta::local {{ goto done; label done: {} }}
    }
}
```

The inner braces in the fragment make two sibling scopes. Neither
`for1` nor `#` supplies a runtime scope. Removing those braces puts two
declarations of `done` in one block. Adding `label done: {}` after the
`for1` instead makes each inner declaration shadow the outer one.
Report both source locations and the insertion origins, including
the iteration that produced each conflict.

Each reached `$body` contributes an ordinary block. Its labels can
conflict with labels in the wrapper or another copy. Use distinct
names for overlapping label scopes. Keep every scope that separates
labels and preserve the `label` spelling in [printed HUC0](#grouping-in-printed-huc0).

Check tracked state to convergence over every incoming edge before
diagnosing uses. During compiler execution a backward jump repeats
ordinary operations and cleanup under the evaluation limits of
section 4. It never re-executes an insertion or a compile-time loop.

**Named loop exits.** Resolve the name after `break` or `continue`
in the prepared function using the
[ordinary loop rules](../huc0/huc0-specification.md#733-labeled-loop-exits).
The label must directly prefix an enclosing `for` or `while`.
An inserted exit may name an enclosing loop in the surrounding source.
An exit in the caller's block may name a loop supplied by the
wrapper. An erased compile-time loop provides no target.
Compiler-only statements at module or type scope have no labels and
keep their unnamed exits.

```huc
fn scan(stop_at: i32) -> i32 {
    let mut visits: i32 = 0;
    let mut completed: i32 = 0;
    label rows: for (let mut r: i32 = 0; r < 2; r += 1) {
        for (let mut c: i32 = 0; c < 2; c += 1) {
            for1 (let1 mut i: usize = 0; i < 2; i += 1) {
                #meta::local {
                    visits += 1;
                    if (visits == stop_at) { break rows; }
                }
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

The compile-time loop disappears before label lookup. It leaves two tests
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
is an error even on a branch skipped during execution. When execution reaches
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

The ordinary initializer keeps the field path so the HUC0 compiler can check it
against `Packet`. Counts and integer attributes need their values during
preparation and print as literals (section 5.2). If a layout change affects
those values, regenerate the output. A result computed in `let1` or by `@` and
then used in runtime code follows the
[ordinary printing rules for compiler values](#5126-printing).

Resolve `T` and the entire field path when preparing the query.
In the [`Frame` example](../huc0/huc0-specification.md#674-target-layout-queries)
both `offset_of<Frame>(.count)` calls are valid. The body of `position` in the
structure sees every field of the completed `Frame`, so it could also read
`self.count`. Print that body in an `impl`. Moving the global above `Frame`
would fail for both `let` and `let1`. A C record must be complete in the
[supplied C context](c-integration-staging.md#1-inputs-and-staging).

#### 5.8.4 Native unions

Apply the [runtime rules](../huc0/huc0-specification.md#412-native-unions)
after substitution and insertion. A union type can be an angle argument. A
union value follows the [key rules](#values-in-angle-brackets). There is no union family form. To vary its
members, build the declaration with `meta::local` and publish it with a
[module action](#module-actions). Add no methods, implicit tag or member checks to the emitted
union. A library can generate an enclosing structure with a tag and checked
accessors. Apply the [ordinary structure rules](#515-declarations-that-huc1-adds-to-a-structure) to that wrapper.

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
| Read a member outside its lifetime or store through an unbuilt HUC structure or array of structures | [err-eval-inactive](diagnostics.md#err-eval-inactive) |
| Read an unwritten part of a live member | [err-eval-unwritten](diagnostics.md#err-eval-unwritten) |
| Destroy a member outside its lifetime | [err-eval-empty-drop](diagnostics.md#err-eval-empty-drop) |
| Transfer an owner with a live non-relocatable payload | [err-eval-payload](diagnostics.md#err-eval-payload) |
| Leave a compiler allocation unreleased at the top-level evaluation boundary | [err-eval-leak](diagnostics.md#err-eval-leak) |

The [materialization limits](#19-the--evaluation-island-operator)
on compiler-only aggregates still apply.

#### 5.8.5 Constant initializers

Check each selected runtime global against the
[HUC0 constant rules](../huc0/huc0-specification.md#223-constant-initializers)
after substitution and insertion. Preserve operand types. An angle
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
`build` also lowers that file under the HUC0 rules. The output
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
  a literal, including a `let1` initializer, an `if1` condition, an `@`
  operand, an attribute argument or a binder default. `source_file()` returns a
  `c8*` to the start of a complete string literal (section 3.2).
  Like `size_of`, these core names are written without a qualifier.
- **Every file.** A `source_*` call in `library/text.huc1` keeps its
  file and line even after flattening or moving a body to an `impl`.
- **Generic and deferred bodies.** A call in a generic body reports its place
  in the definition, so every specialization gets the same value. A
  specialization that another file wrote reports that file (section 1.3). A
  binder default is part of the definition: it reports the line of the
  default, not the call site.
- **Printing.** Before printing, HUC1 replaces each call that remains in
  runtime code by a literal: a string literal for the file, and a `u32`
  literal such as `12u32` for the line. It does the same for the `is_*`
  queries (section 5.3). Lowering the staged file cannot change the value.

```huc
let1 this_file: c8* = source_file(); // "app/main.huc1"
let1 this_line: u32 = source_line(); // the line of this declaration
```

The literals are part of the checked HUC0 form, so they are part of a copy's
hash ([compilation model](compilation-model.md), section 13.7). File names
hold no machine paths, so builds in different folders still match.

#### Positions in generated text

A `source_file()` or `source_line()` call on a generated token reports
the site of the insertion or module action. If that site was generated,
follow its own origin chain to a written position (section 3.4).

- **Caller block.** Each substitution of `$body` retains the block's
  own positions, including through nested insertions.
- **Captured expression.** A substituted argument retains its written
  positions, also when forwarded through a list or an indexed
  substitution. `meta::expr` renders its position calls as the corresponding
  literals (section 1.7.1).
- **Builder code.** A call executed by the builder reports its own
  position. The builder can insert that value explicitly with
  `let line: u32 = source_line(); return meta::local { report($line); };`.

A check can therefore report the user of the builder.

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

fn1 check(condition: bool) {
    return meta::local {
        if (!$condition) { fail(source_file(), source_line()); }
    };
}

fn run(count: i32) -> void {
    #check(count > 0); // reports this line
}
```

The two position calls report the `#` in `run`, on line 20 of
`app/main.huc1`. The staged function contains the literals.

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

- **When to compare.** Section 3.3 compares tokens and bindings.
  Two identical `source_line()` tokens can still describe different
  locations. Compare the results when normal preparation resolves a
  call that depends on where the declaration was inserted. It makes no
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
prints the calls unchanged. Only the HUC0 compiler supplies the values, and
nothing runs at run time.

- **A constant in HUC0.** HUC1 accepts `let line: u32 = staged_line();` and
  `let file: c8* = staged_file();` as fixed runtime globals. Each initializer
  is a constant in HUC0, although HUC1 cannot compute it.
- **Not a compiler value.** Compiler code cannot read a staged position.
  Evaluation that reaches a staged call is an error with the call stack, as
  for a foreign call (section 4). This includes `let1` initializers,
  compile-time conditions, `@` operands, expressions that select fragments,
  angle arguments, defaults, attributes and array counts. In
  `@f(staged_line())` the value parameter needs the value.
- **Reaching, not containing.** A staged call that evaluation does not reach
  is not an error, as for any other operation (section 4.1). So
  `let1 quiet: bool = false && (staged_line() != 0u32);` gives `false`: `&&`
  stops at its first operand.
- **A builder captures the operand.** `#builder(staged_line());` and
  `#builder(count + staged_line());` keep the call in the expression
  and in `meta::expr`. Its represented type is `u32` for `staged_line()`
  and `c8*` for `staged_file()`. Even `#builder(where_staged());`
  captures the whole call when the function returns a staged position.
  Explicit `@staged_line()` or `@where_staged()` would require its
  value in the compiler and fail.
- **The spelling is kept.** Capture, forwarding, reinsertion, and printing
  keep both staged calls as written. If a builder inserts
  `count + staged_line()` on two lines of the output, each occurrence gets
  its own line. With `count + source_line()`, both copies carry the same
  literal.
- **Method bodies.** A `staged_line()` in a method defined in the structure
  reports its actual line inside the printed `impl`.
- **A coordinate, not an identity.** The line depends on how the printer lays
  out the staged file. It is the same for one compiler version and one input,
  and a program should assume nothing more. For a staged root module
  `app.main`, `staged_file()` gives `"app/main.huc0"`.

A function that is both emitted and evaluated guards the call:

```huc
fn trace_line() -> u32 {
    if1 (meta::for_program()) {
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
  reports the line of the definition. A default that reports the call site is
  not provided: each call site would request its own specialization.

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
  ends. Generated members never decide the table pointer: the structure's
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
adds three things: function types in generic code, a function as an angle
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

- **A known list supplies zero or more parameter types.** With
  `Types` holding `u8` and `bool`, `fn(Types, i32) -> void` is
  `fn(u8, bool, i32) -> void`. With no entries it is `fn(i32) -> void`.
  [`fn(Types*) -> void`](#pointers-to-list-entries) takes one pointer
  per entry.
  Forwarded and written types have the same identity. A function type
  has fixed arity after expansion and keeps no list boundary.
- **A trailing list pattern matches the remaining parameters.**
  With `Rest: meta::Args`, `fn(T, Rest) -> R` matches a nonempty
  parameter list and `fn(Rest) -> R` includes the empty one.
  The kind, calling convention and result still match as above.
  Without a list the count must agree exactly.
- **A local may be inferred.** `let operation: auto = twice;` gives the local
  the function's type.
- **The type queries.** A function type is Basic, relocatable, and copyable,
  and it can be default-initialized, to null (section 5.3).
- **Builders have no function type.** A function value can name an
  `fn`. It cannot name a `fn1` or carry a builder parameter or result
  of type `meta::Block`, `meta::Name` or `meta::Code`. The binder
  marker `meta::Args` is never a parameter or result type.

#### 5.12.2 Naming a function as a value

- **A specialization is a function, so its name is a value.** `convert<i32>`
  names one function. The request must fix every binder, with explicit
  arguments or defaults. No call arguments exist to deduce from.
  For a variadic family supply the entire list. For example,
  `print_all<>(5)` deduces `i32` at a call, while `print_all<>`
  as a value already has type `fn() -> void`. A builder has no
  function value.
- **A family name alone is not a value.** `convert` names many functions.
- **Naming is not printing.** HUC1 already keeps three steps apart for calls
  (section 1.7). Function values follow the same steps:

| Use of a specialization | What it needs |
|---|---|
| Its name, as a value | The specialization is selected and its type is fixed. No body is prepared. |
| A call in the compiler, by name or through a value | Its compiler body |
| A value or a call that stays in runtime code | The function, printed in HUC0 (section 5.12.5) |

- **A specialization used only by the compiler stays out of HUC0.**
  Compiler code may store it in a function value, pass it, call it and
  return a plain number. Its body may use compiler-only operations.
- **A non-generic user function** is printed even if uncalled (section 1.7).
  A function supplied by `std` is printed only when the program needs it
  (section 2.1).
- **An overloaded name needs a typed destination.** HUC1 allows non-generic
  overloads (section 5.7). Such a name is a value only where a function type is
  expected. The overload with exactly that type is chosen. With no expected
  type, or with no exact match, the use is an error.
- **Count `mut?` positions after expansion.** Include the receiver.
  With none, the name has its own type and can supply it to an
  enclosing call. Otherwise the expected function type must select
  the [version](#5136-the-name-as-a-function-value).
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

#### 5.12.3 A function as an angle argument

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
  call to `by_age` by name. No function value exists at run time. For a free
  function such as `by_age`, the call is direct and can be inlined.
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
  identity, like any other angle argument (section 1.11).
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
| The call for a free function | Through the stored address | Directly by name |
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

- **A function's name supplies a value.** It identifies a declaration
  available to the compiler (section 1.7.1). A program local holding a
  function value can occur in a captured operand. The compiler cannot
  read that local for a value call.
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
  object. Using a pointer for an object of the wrong type is an error, as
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
- **The request can fail.** Reject a program body that still requires
  a compiler-only operation after preparation (section 1.7).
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
  | A function value whose type is the type of its name: an exact implementation, a slot, or a free function | `as<F>(name)`, with the type of the value as `F` |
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
there: the value is an angle argument of another module's family, or it enters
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
- **As an angle argument.** A typed binder supplies its expected kind like a
  runtime parameter. A slot already held by an inferred local or an `auto`
  binder cannot subsequently bind to a plain parameter. Calling the selected
  value follows sections 5.12.3 and 5.12.4, including the null rules.
- **Entering the program.** Use the same name with the same expected kind in
  HUC0. A named call, an exact callback call, and a slot call must each keep
  their own dispatch behavior (section 5.12.6).
- **Type queries.** They answer as for a plain function type (section 5.12.1).

#### 5.12.9 Left for later

- **Families as angle arguments.** `map<sum_at>` passes a whole family, and the
  body applies it as `Body<V>(...)`. That is a larger design than passing one
  function.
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
| `mut<name> T*`, `mut<args[i]> T*` | The same function's parameters, result and body | Follows the permission of the named parameter or selected entry |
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

**The angle list stays the same.**
Its name stays `find<Robot>`, in requests and in error messages. The
parameter types already show the permission.

**The spellings.** The two sides of a signature answer two questions. Where
does the permission come from? The `?` marks the source. Which permission
does the result get? `mut<begin>` names it.

- `mut<...>` always holds a value that the compiler knows: a parameter's
  permission or a `bool`. It uses an angle list because HUC uses one for
  every angle argument. It also parses without lookahead:
  `mut (T*)*` is already a type, so parentheses would be ambiguous.
- `mut?` is the only form that the caller decides, so it looks different.
  It is one token (section 5.1). It stands only in a parameter list, never
  inside an expression, so it cannot meet the `?:` operator.

#### 5.13.2 Two versions of one function

A function with one `mut?` parameter has two **versions**.
One takes a writable pointer and the other a read-only pointer.
Count parameters after [list expansion](#pointers-to-list-entries).
Each `mut?` position makes an independent choice.

- **The declaration must be a family.** For `fn`, use an angle header.
  It may be empty, as in `fn data<>(&mut? self) -> mut<self> T*`.
  Callers still write `buffer.data()`. Without the header, report an
  error and show `<>`. A builder always denotes a family.
- **Prepare only requested versions.** Print only those that have
  program bodies (section 1.7).
- **The compiler records which version it is.** Each `mut?` parameter
  adds one hidden `bool` to the function's identity
  (section 1.11). It is not a binder: it is not in the
  angle list, and no request can name it.
- **The body is checked for each version**
  (section 1.5). A write through a `mut<name>` pointer
  is an error only in the read-only version.
- **The printer writes concrete permissions.** Each has `mut T*` or `T*` in its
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
  For a list, compare the position of the expanding parameter
  and the index. Treat `args_0` as `args[0]`. Compare a dependent
  index like any other header expression, using the corresponding
  binders. This comparison requires no list length or evaluation.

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
  (HUC0 specification section 6.8). An operand captured by a builder
  must match exactly (section 1.7.1).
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
- **In a variadic list**, `mut<args[i]>` follows the selected
  parameter and is short for `mut<meta::is_writable(args[i])>`.
  Resolve the [index](#variadic-families) once when reached.
  Apply the same source checks as for the expanded name. A query
  reads no argument and runs no capture. Reject `mut<args>`.
  If `flags` is a compiler array of booleans, `mut<flags[i]>`
  still [computes a permission](#5138-mute-with-a-bool).
- **In the result type.** `-> mut<begin> T*`. A header may name a parameter
  only inside `mut<...>`.
- **In another parameter**, also inside another type.
- **In the body.** In a local's type, in a cast, or wherever a type may
  stand.

```huc
fn pick<I: usize, Types: meta::Args>(args: mut? Types*) -> mut<args[I]> Types[I]* {
    return args[I];
}
```

With a mutable `count: i32` and a fixed `ready: bool`,
`pick<0>(&count, &ready)` returns `mut i32*`. The same arguments
to `pick<1>` give `bool*`. The written argument fills `I` in
each call. Both deduce `Types` as `i32, bool`.

A parameter that follows must fit the permission that was chosen.
A method can make a second parameter follow its receiver.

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
`mut self`, has `mut` on the name. It is absent from the type.

#### 5.13.6 The name as a function value

1. **Complete the angle request.** A family name alone is not a
   [function value](#5122-naming-a-function-as-a-value). Write the
   angle list even when empty. An expected function type never
   supplies angle arguments.
2. **Expand the header.** Count the remaining `mut?` positions,
   including a borrowed receiver. With none, there is one version
   and its type is known. Otherwise an expected function type must
   choose the permissions. In either case a supplied function type
   must match the entire signature exactly.

```huc
fn scan<Types: meta::Args>(args: mut? Types*) -> void {}
fn scan_after<Types: meta::Args>(p: mut? i32*, args: mut? Types*) -> void {}
```

| Use | Result |
|---|---|
| `let f: auto = scan<>;` | `fn() -> void`. The empty list leaves no choice. |
| `let f: auto = scan<i32>;` | Error. The permission of `args_0` is unknown. |
| `let f: fn(mut i32*, bool*) -> void = scan<i32, bool>;` | Writable, then read-only. |
| `let f: auto = scan_after<>;` | Error. The leading `p` still chooses a permission. |
| `let f: fn(i32*) -> void = scan<>;` | Error. The empty list gives zero parameters. |

In a direct call `scan<>(&x)`, an `x: i32` gives the list one entry.
As a value, `scan<>` always has an empty list. In another family,
`let f: fn(Types*) -> void = scan<Types>;` selects read-only access
for every length.

A `mut?` receiver needs a choice even when its method takes no
other parameters.

```huc
let reader: fn(Buffer<i32>*) -> i32* = Buffer<i32>::data<>;
let writer: fn(mut Buffer<i32>*) -> mut i32* = Buffer<i32>::data<>;

let unknown: auto = Buffer<i32>::data<>;  // error: no expected function type
```

A direct call still reads `buffer.data()`.

The compiler does not try every version. It reads each `mut?`
permission from the matching parameter of the expected type, forms that one
signature, and checks that the two types are exactly equal.

No version is the default. A direct call chooses from its arguments
and receiver. For a function value, `as<F>(name)` with the wanted type
also selects a version (HUC0 specification section 4.11.11).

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

The operand of `meta::is_writable` is the name of a parameter or
borrowed receiver. Both `args[i]` and the corresponding entry name
qualify. The query reads the permission without reading a
value. It also accepts a pointer capture in `fn1`. The answer is fixed
during preparation. In a header use the query only inside `mut<...>`.
In a builder, `$args[i]` inserts the captured operand. To insert the
permission, bind `let1 w: bool = meta::is_writable(args[i]);` in
the builder and use `mut<$w>` in the fragment.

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
| `mut?` | A pointer parameter in a generic `fn` or builder, or a borrowed `fn` receiver in a family | A result, a field, a global, a local, a function type, inside another type |
| `mut<name>`, `mut<args[i]>` | The same function's parameter types, result type, and body | Anywhere outside that function |
| `mut<E>` | Any type, including a type passed as an angle argument | A specialization pattern in a declaration |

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

- Each `mut?` parameter doubles the possible versions. A list
  of `n` such parameters allows `2^n` combinations, including one
  for an empty list. Only versions needed by the program are
  printed. Their bodies often produce the same machine code.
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
- **Compile-time parts of the operand run as they do anywhere.** An angle
  argument or an `@` in the operand is evaluated in the usual way, once.
  The type may depend on it: with `fn make<N: usize>() -> u8[N]`,
  `type_of(make<@next_count()>())` runs `next_count` once and never runs
  `make`. A change that `next_count` makes to compiler state comes from
  the written `@`, not from `type_of`.
- **It uses the operand's type, never its value.** So an expression built
  only from it is known to the compiler, also when the operand is a
  runtime local. In `@report(size_of<type_of(x)>())`, `report` receives a
  `usize` value (section 1.7.1).
- **An operand of literals only gives its default type.** `type_of(1)` is
  `i32`, `type_of(1 << 31)` is `i64` and `type_of(1 << 63)` is `u64`. With a
  suffix the type is fixed: `type_of(3usize)` is `u64` with 64-bit pointers.
- **It is known during preparation.** A parameter's type is known then,
  even though its value is unavailable (section 1.7). For a capture,
  the answer is the represented type (section 1.7.1). A name or block
  parameter has no represented type.
- **It may stand in a body wherever a type may**, including an angle
  argument, as in `is_same<type_of(value), i32>()`.
- **It may not stand in a declaration's header or in a field or global.**
  This covers parameter types, result types, and binder types. The
  restriction is for the first version.
- **The operand needs its own type.** Reject `null`, a family name,
  an overloaded function name and a whole list. `type_of(args[i])`
  gives the expanded parameter type, including for a capture.
  For `args: mut Types*` this is `mut Types[i]*`.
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
- **Apply this rule to prepared HUC1 structures**, including those
  inserted by builders. The built-in forms `meta::Args`, `meta::Block`,
  `meta::Name` and `meta::Code` receive no implicit declarations.
  Standalone HUC0 never adds declarations.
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
- **Keep every added declaration**, including unused ones. Print other methods
  of a specialization when required under [section 1.5](#15-deferred-bodies).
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
  An unused non-fieldwise init of a generic structure need not be printed.

**Every printed structure contains fields and declarations only.**
Move even a one-line source method or static function into an `impl`.
Keep its forward in the structure, or in an `impl` once any late
signature types are visible. Preserve required attributes and put
constructor entries with the definition. A fieldwise init, a fieldwise
copy and an abstract method remain complete at their semicolons.
Print non-generic method bodies after the structure and its dependencies.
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

import app.io as io;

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
