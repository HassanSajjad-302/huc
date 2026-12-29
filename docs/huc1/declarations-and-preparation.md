# Declarations and Preparation

This normative companion to the [HUC1 specification](huc1-specification.md)
defines completion, declaration order, receivers, implementation blocks
and placement in generated HUC0. The standalone runtime rules appear in
[HUC0 specification sections 2 and 4.6](../huc0/huc0-specification.md#22-declaration-order).

## 1. Summary

- **Completion.** Check uses that need layout when preparing the code
  that uses it. Early copyability and relocatability answers must agree
  with the completed type (section 2).
- **Bodies.** In program mode, check ordinary inline methods just after
  their structure. Queue required bodies of generic functions, generic
  methods and methods of generic structures for the end of the requesting file.
  Compiler execution needs the body at the call (section 3.5).
- **Declare before use.** Ordinary names require prior declarations.
  Labels are visible throughout their prepared block. A generic body
  sees only the outside names declared above it. Resolve dependent members
  at preparation and preserve supplied C views.
  Forward declarations of structures, functions, methods, and generic
  families let code use something defined later. Printed specializations
  follow the placement rules below. Printed HUC0 keeps every call target
  that HUC1 resolved (section 3).
- **Generated code.** `#` inserts only local code. Module code is
  generated directly. `meta::module` and
  `meta::module_before` are actions that add it after or before the
  current item. They are allowed only in program mode, and an error in
  evaluation mode, so a builder returns text for its caller to pass to
  them. Generated text may contain any HUC1 code that would be valid
  written there, including generic families and compile-time constructs
  (section 3.4).
- **`impl` blocks.** Source methods may be inline or in an `impl`, also
  for generic structures. The structure declares `init`, `copy`, `drop`,
  virtual methods and overrides. The printer puts every method body
  in an `impl` (section 3.5). Like a structure, an `impl` is read in order and may use
  `if1`, `let1`, `@`, and `#`. An `impl` may itself be selected by `if1` or
  generated as module code (section 4).
- **Receivers and deduction.** As in Rust, a method declares its receiver
  as `&self`, `&mut self`, `self`, or `mut self`, and reaches members only
  through it, as in `self.limit`. `this` and the trailing `mut` are
  removed. A function in a structure without a receiver is a static
  function, called through its type, as in `Counter::make(10)`
  (section 4.5). Deduction may drop `mut` from a pointer argument but
  never adds it (section 3.1). A borrowed receiver may also be
  `&mut? self`, which takes its permission from the object
  (HUC1 specification section 5.13).
- **Call depth.** Compile-time execution allows at most 512 active calls.
  The error shows the inner and outer call frames, skipping the middle
  (section 6).
- **`specialize`.** A file specializes another module's family by writing
  `specialize` and that module's name before the one declaration, instead
  of switching namespace sections. A `module` line then names only the
  file's own module. Generated module code may use `specialize` too
  (section 7).

Section 5 works through recursive containers.

## 2. Incomplete and complete types

Structures and [native unions](huc1-specification.md#584-native-unions)
have one identity from their first declaration. Apply the
[HUC0 completion rules](../huc0/huc0-specification.md#462-incomplete-and-complete-types)
after phase selection and insertion. Each inline field, array element
and base needs a complete type. Section 5 explains the limited case of
preparing a generic structure to answer a property query.

### 2.1 What each stage allows

A generic structure such as `Arena<Node>` has three stages.

| Stage | When | What it establishes |
|---|---|---|
| Selected | First use of the name with arguments | The primary, partial or full specialization |
| Prepared | First use that needs the definition | Fields, compile-time items, method headers and applicable `impl` blocks |
| Complete | After the closing brace and completion of everything held by value | Layout and final type properties. Check early answers here |

A pointer, alias, function type, function declaration or type argument
needs only the name. For example, a `Ptr<Link<1>>` holding a `Link<1>*`
selects `Link<1>` without preparing its fields. A
[`fn [virtual]` type](huc1-specification.md#5128-fn-virtual-types) only
selects its receiver too. Using `::` for member lookup or asking a
property of the structure needs its definition. A query on a pointer
concerns the pointer itself.

At the point a body is prepared, the types of its by-value parameters
and result must be complete and not abstract. The same applies at a call.
A function type or forward may name an abstract structure by value.
Field access, virtual calls, construction, copying, relocation,
assignment, destruction, indexing, dereference and pointer arithmetic
require complete object types. A structure that contains itself inline,
including through an array, has no finite layout and is an error.

**Field defaults.** Check the
[defaults](../huc0/huc0-specification.md#46-structures) of a
structure as soon as its layout is known, in field order and before
anything else that waits for the structure. An `@` in a default runs then.
A default sees its own structure as complete. For everything else, the
structure is complete only after all its defaults are checked. So a
default cannot need

- an `init` of its own structure that the compiler runs, as in
  `@Button(1)`;
- a structure that holds this one by value or derives from it;
- the size of a structure whose own defaults need the size of this one.

```huc
struct Window<T: auto>;

struct Binding<T: auto> {
    let handler: fn [virtual] (Window<T>*) -> i32 = Window<T>::read; // Error.
}

struct [virtual] Window<T: auto> {
    let binding: Binding<T>; // Window<T> completes after Binding<T>.
    fn [virtual] read(&self) -> i32 { return 42; }
}
```

The error is the same whichever structure is requested first, also for a
use under `@`. Report
[err-incomplete-type](../huc0/diagnostics.md#err-incomplete-type) with a
[note-dependency](diagnostics.md#note-dependency) for each step. An entry
of an `init` has no such limit, because the `init` body comes later.

### 2.2 Early property answers

Until its closing brace a native structure counts as copyable and
relocatable. `[nocopy]` makes the first answer false and `[norelocate]`
makes the second false. Neither answer depends on members seen so far.
Both answers are true for a native union, which takes neither attribute.
The answers concern the union itself. A live Advanced member still leaves
a [copy of the union](../huc0/huc0-specification.md#412-native-unions) empty.

Record what `is_copyable` and `is_relocatable` returned and where the
query occurred. A queried type must complete. Check each answer against
the actual property at completion, including the declarations HUC1 adds
(HUC1 specification section 5.15). A mismatch gives
[err-early-answer](diagnostics.md#err-early-answer). Show the query and
the cause, including a field path, base or `drop`. Suggest an attribute
on the definition and all its forwards only where legal. An abstract
structure with a fieldwise copy cannot take `[nocopy]`.

`is_basic`, `is_default_initializable`, `size_of`, `align_of` and
`offset_of` require completion at the query. Resolve the whole field path
there. Keep layout queries in ordinary expressions in printed HUC0.
A field default and an inline method can measure their own structure,
because both are checked after its closing brace. Foreign types follow
[C staging](c-integration-staging.md#1-inputs-and-staging).

### 2.3 Future reflection

Reflection will be available through `meta::`, but its API is not
decided (HUC1 specification section 2.2). A reflection query returns a snapshot, and
iterating over it is not affected by declarations made during the
iteration. For example, declaring fields based on a structure's field list
does not change the list being iterated. Fetching the list again returns the
current members. A snapshot of an incomplete type can describe only what is
known so far. Facts that need a complete type remain errors (section 2.2).

## 3. Declaration order

### 3.1 Declare before use

Ordinary names require a declaration before use (HUC0 specification section 2.2).
This includes types, functions, globals and members. Within an enum,
only a qualified reference to an earlier member can supply an alias or
the starting value for an offset. To use a function, structure or union
defined later, declare it first (sections 3.2 and 3.3, and
section 4.1 for methods), or move its definition up.

An ordinary global can name its own storage to form a
[self-link](huc1-specification.md#585-constant-initializers), including
one whose index runs at startup.
For a selected generic global, bind the self-link to that concrete
object as soon as its type is known. An inferred type cannot depend
on reading the object being initialized. This exception gives no
access to later declarations, including those inserted later.

Labels follow [block-wide lookup](huc1-specification.md#582-labels-after-preparation)
after selection and insertion. A later label may resolve an earlier
`goto`. It cannot make a jump over a binding legal. Check the bindings
of the prepared body, including generated declarations.

```huc
fn report() -> i32 {
    return compute(); // Error: compute is declared later.
}

fn compute() -> i32 {
    return 42;
}
```

The error should suggest a forward declaration. Runtime and compile-time
code use the same declaration order.

- **Members.** An inline method and a field default see all members of
  their structure, including later fields and methods. Headers see
  earlier declarations. The field before `=` in an inline `init` entry
  and the field named by a `[fieldwise]` parameter must precede the
  constructor in the selected source. The entry expression sees the
  complete structure. Check this before moving any body into an `impl`.
  A member introduced by an `impl` is visible from its first declaration
  (section 4.4). A bare name never finds a member (section 4.5).
- **Generic bodies.** Capture outside names, imports and ordinary
  overloads where the selected definition was written. Bind parameters
  and locals in order. A request supplies the arguments and selects the
  specialization among the candidates then available. Each nested
  request is made when preparation reaches it. Code inserted with `#`
  obeys these rules too. Compiler state follows section 3.5.
- **Local generic variables.** Their runtime declarations stay where the
  family is declared (section 3.5). So, besides their generic parameters
  and their own declarations, such as a `let1`, their bodies see only the
  names visible there. They are still prepared at their point of call, so
  they read compiler state, such as an earlier `let1 mut`, as it is then.
- **Deduction and `mut`.** Deduction may drop `mut` from a pointer
  argument where an ordinary call could (HUC1 specification section 5.7). It never adds
  `mut`. So for `fn fingerprint<T: auto>(value: T*)`, a call with a
  `mut Robot*` deduces `T = Robot`, and `value` is read-only in the body.
  A generic that writes declares `value: mut T*`, and then a read-only pointer
  is rejected. A generic that must keep the caller's permission binds the
  whole pointer type, as in
  `fn first<P: auto>(items: P) -> P`. This applies only to value
  arguments. A captured expression in a compiler call still needs an exact
  match (HUC1 specification section 1.7.1), so no conversion wraps it.
- **Type facts.** Check each operation when its containing code is
  prepared (section 2.2).
- **Compile-time calls.** A compile-time call needs the callee's
  definition, not just a forward declaration (section 3.3).
- **HUC0.** Handwritten and printed HUC0 follow the same rule, as in C++.
  The printer adds the forward declarations that printed code needs
  (section 3.5).

For example, `describe` sees only the `g` declared above it, even when it is
called after a better one:

```huc
fn g(value: i64) -> i32 {
    return 64;
}

fn describe<T: auto>(value: T) -> i32 {
    return g(value); // Sees only g(i64), declared above.
}

fn g(value: i32) -> i32 {
    return 32;
}

fn main() -> i32 {
    return describe(5); // Returns 64, not 32.
}
```

Without the first `g`, the call in `describe` would be an error, even though
`g(i32)` is declared above `main`. The error should point to the later
declaration and suggest a forward declaration. Generic functions that call
each other need a forward declaration (section 3.3).

#### Definition and completeness contexts

A generic keeps its **definition context**. Outside names, aliases and
free-function candidates come from the definition. Arguments select
among those candidates without adding functions from the caller.
For example, `measure(value)` uses those candidates. In
`value->measure()` lookup depends on the type of `value`.

For a HUC type, use the members and facts available when the body is
prepared. The type can gain members and facts. Reusing a prepared body
keeps its resolved calls. No per-request completeness snapshot is needed
for HUC types.

For a C type, retain the **completeness context** of each supplied
argument. A use through pointers, aliases, arrays or nested requests
keeps that view. A later C block or the end-of-file queue cannot supply
a missing fact. Record the C requirements of the body and its nested
requests and check them at every request, including reuse. They do not
change the specialization key. A C name written in the body uses the
definition's own view (C staging section 1).

### 3.2 Structure forward declarations

A module-scope forward declaration lets code name a non-generic structure
before its definition. Until the structure completes, it is an incomplete
type:

```huc
struct Node;

struct Links {
    let mut first: mut Node*;
    let mut last: mut Node*;
}

struct Node {
    let value: i32;
    let links: Links;
}
```

`struct Node;` and the later definition denote one type. A forward
declaration has two uses:

- **Using a structure before its definition.** After `struct Node;`, code
  can use `Node` wherever an incomplete type is enough (section 2.1), for
  example in `mut Node*`, `size_of<Node*>()`, or a pointer-only generic
  such as `Links<Node>` (section 5.1). Structures that point to each other
  need this.
- **Opaque types.** A structure that is declared but never defined stays
  incomplete. Use it only where the name suffices, for example behind
  pointers. An incomplete C type has its own rules through `c::`
  ([C integration](../huc0/c-integration.md), section 4).

A forward may repeat. Keep the same kind, visibility, file and namespace
through the definition, if any. A forward has no base clause.
For a non-generic structure, every forward and the definition must
agree on the presence of `[nocopy]` and `[norelocate]` in any order.
Adding or removing either gives
[err-forward-mismatch](../huc0/diagnostics.md#err-forward-mismatch)
even without a query. These are the only permitted forward attributes.
Omit them from printed HUC0 forwards and keep them on the definition.

A union forward takes no attributes and only a union may complete it.
A structure family forward such as `struct Forest<T: auto>;` takes no
attributes either. It supplies a name, but a property query needs the
selected definition (section 2.1). That definition may
[generate attributes](huc1-specification.md#55-generated-attributes)
from its arguments (section 3.3).

### 3.3 Function and family forward declarations

A body-less module-scope `fn` is a forward declaration. It lets code call a
function defined later, as mutual recursion needs. Its definition follows in
the same file, with the same signature:

```huc
fn compute() -> i32;

fn report() -> i32 {
    return compute(); // Valid: compute is declared above.
}

fn compute() -> i32 {
    return 42;
}
```

- A body-less `fn` with no definition in the file is an error. C functions
  are declared in C blocks, not with `fn`.
- A forward declaration makes the signature available, not the body. A
  compile-time call still needs the definition first.
- A function may be forward-declared more than once, with the same
  signature. Function and parameter attributes go only on the definition.
  The exceptions are `callconv` and `export`, which are part of the signature
  (HUC0 specification section 4.9.3), so every declaration repeats them.
  Callers need the convention because a `gpu_kernel` function cannot be called
  directly (HUC0 specification section 4.9.7). All declarations of one function have
  the same visibility.
- Methods follow the single-forward rule in section 4.1.

A generic family's primary can be forward-declared the same way: its header,
binders included, without a body. A generic body sees only the names
declared above it (section 3.1), so generic functions that call each other
need this:

```huc
fn odd<T: auto>(value: T) -> bool;

fn even<T: auto>(value: T) -> bool {
    if (value == 0) {
        return true;
    }
    return odd(value - 1); // Valid: odd is declared above.
}

fn odd<T: auto>(value: T) -> bool {
    if (value == 0) {
        return false;
    }
    return even(value - 1);
}
```

Without the forward declaration, `odd` would be an error in `even`'s body.
Moving `odd` up would not help, because `odd` calls `even`. A structure
family is forward-declared the same way, such as `struct Forest<T: auto>;`,
so that generic structures can point to each other.

- The definition follows in the same file. The first forward declaration
  carries the binder defaults. Later forward declarations and the
  definition repeat the header without them, as an `impl` header does
  (section 4.2). Only `callconv` repeats on a generic function forward.
  A generic family cannot have `export` (C staging section 5).
- A family may be forward-declared more than once. All its declarations
  have the same visibility. A forward declaration with no definition in the
  file is an error.
- Only a primary is forward-declared. Specializations are selected at the
  point of call, so they need none, and they may follow the forward
  declaration.
- A runtime call may use a matching forward before the definition.
  A compiler call needs the selected definition immediately. A generic
  structure needs its definition when preparation begins (section 2.1).
- Generic variable families have no forward declarations. Declare them
  above their uses.

### 3.4 Generated code

**Module code is generated directly.** `#` inserts only local code:
code from `meta::local` and `meta::around`, and attributes (HUC1 specification section
5.5, HUC1 specification section 3.2). Module code needs no `#`. The two module
operations are compiler actions. They add module code when they run,
and return nothing:

```huc
meta::module(text)        // module code after the anchor
meta::module_before(text) // module code before the anchor
```

So a `meta::Code` value holds only local code. Module actions follow
these rules:

- **Program mode only.** Call the action directly, usually in an `@`
  item or statement. A builder runs in evaluation mode, where an action
  is an error. It returns text to the caller. A body used in both modes
  can guard the action with `if1 (meta::emitting())`
  ([HUC1 specification section 3.1](huc1-specification.md#31-program-mode-and-evaluation-mode)).
- **Generation site.** The action's site determines the file and
  namespace. The declaration being prepared determines the anchor
  (section 4.4). A module-scope action anchors itself.
- **Timing.** Process `meta::module_before` output when the generating
  computation finishes. Publish `meta::module` output when its anchor
  completes (section 4.4).

**What generated text may contain.** Generated text may contain any HUC1
code that would be valid written where it is inserted. It may contain generic
families, `specialize`, `impl` blocks, and compile-time constructs such as
`if1`, `let1`, `@`, and `#`. The compiler processes the text as it would
written source at that point:

- Local code is processed in place of its `#`, before the source after it.
  `meta::module` output is processed when it is published after its
  module insertion anchor (HUC1 specification section 3.2). `meta::module_before`
  output is processed when the code that generated it finishes (below).
- Compile-time items in the text run then, in order. Code that the text
  generates belongs to the same file as the text (HUC1 specification section 3.2).
- A generated family follows the same selection and preparation rules
  as a written family (sections 2.1 and 3.5).
- Generation that never ends, such as text that generates itself again, is
  stopped by the limits of HUC1 specification section 1.11, as a `while1` that never
  ends is.

**Declaration order.** `meta::module` output is published after its
module insertion anchor, so code above that point cannot name it. A
function that generates a helper and calls it is an error:

```huc
fn health_check_text<>() -> meta::Text {
    return "fn health_check() -> i32 { return 200; }";
}

fn run() -> i32 {
    @meta::module(health_check_text());
    return health_check(); // Error: health_check is published after run.
}
```

The compiler adds no declaration for generated code. Compile-time code
already cannot use pending module code, and runtime code now follows the
same rule. As for any later function, a forward declaration of
`health_check` above `run` fixes the error, because the generated
definition is in the same file. Three patterns avoid the error altogether:

- Place the code above the function with `meta::module_before`
  (below).
- Generate the code at module scope, above the code that uses it. Module
  code generated by a module-scope item is published right after that
  item.
- Write an on-demand helper as a generic family. Its point of call names a
  family declared earlier, and its body can be generated with
  `meta::local`.

**Module code before an item.** `meta::module_before` places module
code right before the current item, instead of after it. With it, the
helper example above is valid:

```huc
fn run() -> i32 {
    @meta::module_before(health_check_text());
    return health_check(); // Valid: health_check is placed above run.
}
```

- **Placement.** The code goes right before the module insertion anchor
  that `meta::module` output would follow. Several pieces go in the
  order they were generated.
- **Printing.** Put placed declarations before the anchor. An ordinary
  function definition may follow the anchor, with a forward before it.
  Structures contain declarations and fields. Apply the method and
  generic body placement rules of section 3.5.
- **Visibility.** The code is processed as soon as the compile-time code
  at its site finishes. It sees the module-scope names declared so far,
  including the completed structure for an inline method. The rest
  of the item and the code below it can name what it declares. Earlier
  code cannot. A generic body may
  name what its own compile-time code placed, although it is not above the
  body's definition.
- **No more module code.** While processing placed code, reject further
  module actions, including those caused by nested preparation. A body
  queued during this work runs later and may generate module code.
  Show the chain back to the placed code on failure.
- **Other rules.** Placed code follows the rules of other module code. The
  action is an error in evaluation mode, and in a finished module the
  placed names are late names (HUC1 specification section 3.2, and late module output
  below).

For example, a method can place a helper that reads a field of its own
structure:

```huc
struct Item {
    let value: i32;

    fn read(&self) -> i32 {
        @meta::module_before(
            "fn read_item(p: Item*) -> i32 { return p->value; }");
        return read_item(&self);
    }
}
```

The body of `read` sees the complete `Item`. Its implicit `impl` is the
anchor. The printer places the helper declaration between `Item` and the
`impl` and the helper body after the `impl`.

```huc
struct Item {
    let value: i32;
    fn read(&self) -> i32;

    // generated
    fn [fieldwise] init(&mut self, value: i32);
}

fn read_item(p: Item*) -> i32;

impl Item {
    fn read(&self) -> i32 { return read_item(&self); }
}

fn read_item(p: Item*) -> i32 { return p->value; }
```

**Late module output.** A deferred body may be prepared after its module
finished, when another file first requests it. Its compile-time code may
still generate module code then, including specializations and `impl`
blocks (HUC1 specification section 3.2). A late name can be used only by the code that
generated it. A late specialization or `impl`, by contrast, applies to all
code after its insertion point, and code before that point does not see
it.

Reject a specialization that changes an earlier selection (HUC1
specification section 1.3). An applicable generic `impl` must precede the
start of structure preparation (section 4.2). Both rules apply to generated
code. A later ordinary `impl` may affect later overload choices.

### 3.5 Point of call and point of instantiation

The **point of call** is where a specialization is requested. Its
**point of instantiation** is where HUC0 gets the definition. Preparation
and printing have separate rules.

#### Program-mode preparation

The first runtime request for a generic function selects the specialization
and fixes its signature, including any `callconv`. A forward suffices.
The definition must match. Prepare its attributes, including generated
attributes, once per specialization. Do so at the first runtime request
when the definition is visible, otherwise with the body.

Queue the bodies of generic functions and methods, including full
specializations, empty `<>` families and every method of a generic
structure. Process this queue at the end of the requesting file. A
library request on a caller's behalf belongs to the caller's file.

- Queue each concrete program body once. A recursive request for it
  reuses its signature. Calls, implicit calls and function values retained
  in the program count. Include calls in field initializers and fieldwise
  inits even when no written call uses them.
- When runtime code first needs a generic structure's definition, request
  the bodies of `copy`, `drop` and virtual methods even if uncalled. A
  name alone queues nothing. If a query already prepared the type,
  reuse its fields and headers without repeating its compile-time items.
  A fieldwise or abstract declaration has no body to queue.
- Process requests in order, breaking simultaneous requests by declaration
  order in the structure. Append newly requested bodies to the back.
  Run the file's final checks and save its compiler state after the queue
  empties.
- While a defining file is being processed, its bodies share its compiler
  state in queue order. A first request after that file finishes gets a
  [fresh private view](compilation-model.md#88-late-preparations-start-fresh)
  of its saved state. Later writes never change a prepared body.
- A body's module actions use its function or `impl` as the anchor.
  Earlier code cannot observe the declarations or the compiler state
  changes produced by the body.
- Keep the request that first queued each body. For mandatory methods
  this is the first runtime use needing the structure's definition.
  Trace failures outward along that chain. The specialization-depth
  limit counts this chain even when the work does not nest on the stack.

A compiler call needs the definition and required type facts at the call.
It prepares and executes the body privately. Report a failure at the
actual invocation. A compiler-only call, a function value kept in the
compiler or a `type_of` operand alone requests no runtime body.

```huc
fn bytes<T: auto>() -> usize { return size_of<T>(); }

struct Item;
fn width() -> usize { return bytes<Item>(); }
struct Item { let value: i32; }
```

The signature suffices for `width`. When the queue reaches `bytes<Item>`,
`Item` is complete. Writing `@bytes<Item>()` at the call would require
its size too early.

#### Printing

> Printed HUC0 keeps every call target that HUC1 resolved. Moving a
> definition never runs overload selection again against a different set
> of declarations.

HUC1 records each call's target when it resolves the call, under the
declaration order of section 3.1. It never resolves a name again at
printing time. The printer then makes each target explicit:

- **Overloads.** HUC0 has no function or method overloading, in printed
  and handwritten code alike. The printer gives each overload its own
  name, as it does for specializations, and each call names the overload
  that HUC1 selected. So every HUC0 call names exactly one function, and
  moving a definition cannot change which one. HUC0 still checks the
  arguments against that function, so their conversions follow from it.
- **Constructors.** Inits are the one exception. A structure may still
  have several inits in HUC0, such as the two that HUC1 adds to a
  structure with no written `init` (HUC1 specification section 5.15). A
  construction such as `Item(argument)` names no function, so there is
  nothing to rename. It is printed as it is, so construction directly
  into the destination and argument order do not change. An assignment is
  printed as it stands too, with each `old` where the author wrote it, and
  each argument of a fieldwise init stays a direct result. Both languages
  select the init on the complete structure. Keep every fieldwise init
  and every init selected by a runtime use, including implicit calls.
  An unused ordinary init of a generic structure can be absent from
  HUC0. Removing a losing candidate cannot change the winner.
  The backend gives each init its own symbol, for example from its
  position in the structure. No other symbols need to tell apart
  functions with the same name. Because HUC0 chooses the init again, the
  printer keeps the type of every argument of a structure with several
  inits: a compiler value prints with its suffix, and a function value or a
  typed null prints inside `as<T>(...)` (HUC1 specification section 5.12.6).
- **Early operands.** Keep each `old` in its prepared position, in
  source order within the same full expression. If an inner compiler
  expression becomes a literal, print it inside the same marker.
  Canonical names for the same global must preserve path matching.
  Preserve the written assignment or `init_at`. A direct field move
  cancels cleanup. Replacing the same operation through a pointer can
  change which destructor runs. Check the guard restriction at the
  insertion site (HUC1 specification section 5.8).
- **Result locals.** A local marked `[result]`, its mark, and each
  `return` are printed as they stand, in their block. The scope rule
  depends on the block, so the printer does not move the declaration, and
  it does not split or join blocks around it. It never adds the mark and
  never removes it, also for a Basic specialization
  (HUC1 specification section 5.8).
- **Comments.** The printer adds a one-line comment before each printed
  declaration of a specialization or a renamed overload. This includes
  forward declarations and the `impl` blocks of structure specializations.
  The comment is the source declaration's header with its generic
  arguments filled in, such as `// fn twice<i32>(value: i32) -> i32` or
  `// struct Box<i32>`. It uses source type names and leaves out `pub` and
  attributes. The printer builds it from the resolved declaration, not
  from text. So generated declarations get one too, and diagnostics can use
  the same form. The comments have no meaning for HUC0. Neither has the
  line `// generated`, which the printer writes before the declarations
  that HUC1 added to a structure (HUC1 specification section 5.15.6).
- **Generated code.** The printer works from resolved code, not from text.
  Generated text is resolved when it is inserted, and its calls are printed
  like any other.

**Structure bodies in printed HUC0 contain no method bodies.** Keep
declarations in the structure and put every method definition in an
`impl` in the type's namespace. This includes static functions and
source methods whose entire body could have stayed inline. Preserve
member order and the receiver. Keep constructor entries and definition
attributes on the definition. Repeat the required signature attributes.
`[abstract]` and `[fieldwise]` declarations are complete as written.

- **Structures.** Print a required definition once, after everything it
  holds by value and before the first use requiring it. Place module
  output around that definition. Print a forward if the name is needed
  earlier or if runtime code needs only the name.
- **Field defaults.** Print each default beside its field, also in a
  generic structure, whose `init` bodies come at the end of the file. So
  print everything that a default needs above the structure
  (section 2.1).
- **Members.** Keep the declarations of `copy`, `drop`, virtual, abstract
  and fieldwise methods. In a generic structure, declare other methods
  only when prepared for runtime. Put the inits and fieldwise copy added
  by HUC1 last. An ordinary method or static function whose signature
  needs a name unavailable in the structure can have its forward in an
  `impl` once that name is visible (section 4.1).
- **Ordinary inline bodies.** Print these in source order in an `impl`
  immediately after the structure and the declarations or definitions
  its bodies require. These may include structures completed immediately
  afterward, as in section 5.2, and `meta::module_before` output.
  Keep ordinary definitions written in an `impl` at their source positions.
- **Queued bodies.** Declare each concrete function before its first
  printed use. Print queued definitions at the end of the requesting
  file's output in queue order and in the function or type's namespace.
  Use `impl` blocks for the methods. Place module output around the
  corresponding function or `impl` (section 3.4).
- **Local variables.** Keep a generic local at its family's declaration,
  so it initializes on every execution reaching that site.
- **Globals.** Start at the selected primary, partial or full
  specialization. For an imported declaration, start after the first
  requesting file's imports. Print each variable once, as soon as its
  type and initializer can be checked in HUC0. The first direct use can
  be too late if an earlier initializer reaches it through a queued body.

At a shared position, a global is ready once the other globals it names
have been printed. Ignore its own storage address in a valid self-link.
Choose the ready global with the earliest selected declaration in
[source order](../huc0/huc0-specification.md#222-globals), following
imports depth first and reading each file once. Break ties by first
runtime request. If none is ready because of a cycle, report
[err-variable-cycle](diagnostics.md#err-variable-cycle) with the chain.
Do not follow function calls for placement. HUC0 diagnoses possible
early reads through statically resolved calls with
[warn-global-order](../huc0/diagnostics.md#warn-global-order).

For example, if `a<i32>` names `c<i32>` and the selected declarations
stand in order `a`, `b`, `c`, print `b<i32>`, `c<i32>`, `a<i32>`.
Two independent requests for `tick<2>` then `tick<1>` from one primary
initialize in that order. A cycle such as `ring<0> → ring<1> → ring<0>`
cannot be expressed with earlier declarations.

Here `Box<i32>` is needed by value, while `get` and `twice<i32>` wait.

```huc
struct Box<T: auto> {
    let value: T;

    fn get(&self) -> T {
        return self.value;
    }
}

fn twice<T: auto>(value: T) -> T {
    return value + value;
}

fn main() -> i32 {
    let item: Box<i32> = Box<i32>(21);
    return twice(item.get());
}
```

The generated HUC0 uses shortened names.

```huc
// fn twice<i32>(value: i32) -> i32
fn __huc_twice_i32(value: i32) -> i32;

// struct Box<i32>
struct __huc_box_i32 {
    let value: i32;

    fn get(&self) -> i32;

    // generated
    fn [fieldwise] init(&mut self, value: i32);
}

fn main() -> i32 {
    let item: __huc_box_i32 = __huc_box_i32(21);
    return __huc_twice_i32(item.get());
}

// struct Box<i32>
impl __huc_box_i32 {
    fn get(&self) -> i32 {
        return self.value;
    }
}

// fn twice<i32>(value: i32) -> i32
fn __huc_twice_i32(value: i32) -> i32 {
    return value + value;
}
```

## 4. Method bodies in `impl` blocks

A complete closed enum can have ordinary methods and static functions
in an `impl` in the same namespace and file. They share the enumerators'
namespace and become visible at their headers. HUC1 adds no lifecycle
declarations to an enum. The structure-specific rules below apply to
structures only.

```huc
struct Node {
    let value: i32;
}

impl Node {
    fn value_bytes(&self) -> usize {
        let1 bytes: usize = size_of<Node>();
        return bytes;
    }

    fn doubled(&self) -> i32 {
        return self.value * 2;
    }
}
```

An ordinary method has one definition, inline or in an `impl`. Both
forms can query the completed `Node`. The printer always puts the body
in an `impl` (section 3.5).

### 4.1 Method declarations in the structure

Together, `init`, `copy`, and `drop` decide a type's category, its copy
support, its default initialization, and the declarations that HUC1 adds
(HUC1 specification section 5.15). So the structure body must declare
them. Their bodies may be inline or in an `impl`:

```huc
extern "C" {
    void release_ticket(unsigned int value);
}

struct [nocopy] Ticket {
    let value: u32;

    fn drop(&mut self) -> void;
}

let1 can_copy: bool = is_copyable<Ticket>(); // false: the ticket is [nocopy]

impl Ticket {
    fn drop(&mut self) -> void {
        c::release_ticket(self.value);
    }
}
```

Inline methods see all the members in the structure. A member supplied
by an `impl` needs an earlier declaration for a call before its definition.

```huc
struct Parser {
    let mut depth: u32;

    fn parse_term(&mut self) -> i32; // Declared: parse_expression calls it.

    fn parse_expression(&mut self) -> i32 {
        return self.parse_term();
    }
}

impl Parser {
    fn parse_term(&mut self) -> i32 {
        if (self.depth == 0) {
            return 0;
        }
        self.depth -= 1;
        return self.parse_expression();
    }
}
```

- A structure must declare its `init`, `copy`, `drop`, virtual methods
  and overrides. It may declare ordinary methods and static functions
  too. An `impl` can introduce only ordinary methods and static functions.
- An ordinary method or static function permits one forward per overload
  across the type and all its `impl` blocks. Its definition follows in
  the same or a later `impl` in the same file and namespace. The receiver,
  parameter types and result must match. A method family permits a
  forward of the primary only. Omit binder defaults on the definition.
- A selected forward needs exactly one matching definition. Under `if1`
  select or omit the declaration and the separate body together. A
  `[fieldwise]` init or copy and an `[abstract]` method are complete at
  their semicolon and must never have a body.
- Constructor entries and definition attributes belong on the definition.
  Repeat `virtual` or `override` where required. The structure fixes the
  virtual method table and the set of constructors.

A method family can need a type that was declared below its structure.
Suppose `Mapper` has `fn id<T: auto>(value: T) -> T { return value; }`.
HUC0 has no enum forwards. For `Mapper::id<Color>(Color::blue)` the
printer emits this sequence after `Mapper`, with shortened names.

```huc
enum Color : u8 { red, blue }
impl Mapper {
    // fn id<Color>(value: Color) -> Color
    fn id_color(value: Color) -> Color;
}

fn blue() -> Color { return Mapper::id_color(Color::blue); }

impl Mapper {
    // fn id<Color>(value: Color) -> Color
    fn id_color(value: Color) -> Color { return value; }
}
```

### 4.2 Generic structures

An `impl` for a generic structure repeats the target's angle lists, so that
it names exactly one primary or specialization. It omits attributes and
binder defaults:

```huc
struct Cell<T: auto> {
    let mut element: T;
}

struct Cell<T: auto><T*> {
    let mut element: T*;
}

impl Cell<T: auto> {
    fn get(&self) -> T* {
        return &self.element;
    }
}

impl Cell<T: auto><T*> {
    fn get(&self) -> T* {
        return self.element;
    }
}
```

- The header must match an existing primary or specialization, with the
  same binders and pattern. It never declares a specialization.
- Register each block after the definition it extends and before the
  first preparation of any type selected from that definition. A pointer
  or a type argument alone only selects a specialization. Starting
  preparation of the primary leaves an unused partial specialization
  open to its own `impl`.
- Report [err-late-impl](diagnostics.md#err-late-impl) at a late block
  and point to the use that started preparation. This applies even to
  an `impl` generated while preparation is underway.
- Process the applicable blocks' compile-time items and headers with
  the structure. Their method bodies follow section 3.5. Resolve a base
  clause at preparation and require a complete base.

```huc
struct Arena<T: auto>;
struct Node { let arena: Arena<Node>*; }

struct Arena<T: auto> {
    let mut items: Vector<T>;
}

impl Arena<T: auto> {
    fn size(&self) -> usize { return self.items.size(); }
}

fn count(a: Arena<Node>*) -> usize { return a->size(); }
```

The pointer in `Node` selects the primary. `count` starts preparation
and sees `size`. A `size_of<Arena<Node>*>()` before the `impl` would
still leave it valid. A `size_of<Arena<Node>>()` or
`is_copyable<Arena<Node>>()` there would make it late.

### 4.3 Initial scope

- An `impl` is a module-scope item in the same file and namespace as its
  target's definition, after that definition. It takes no `pub`, since its
  methods are public like all members. For a structure specialization of another
  module's family, the `impl` takes `specialize` too (section 7).
- The target is a HUC structure named directly: a non-generic structure, or
  a generic primary or specialization (section 4.2). Foreign types and
  aliases are not targets.
- Several blocks may target one structure. Their methods share one member
  namespace with inline methods, under the normal overload and duplicate
  rules.
- A block may supply bodies, introduce ordinary methods or static
  functions, and forward-declare them under section 4.1.
- A block cannot add fields or attributes. Like a structure body, it may
  contain `if1`, `for1`, `while1`, `let1`, compiler assignments, standalone
  `@` items, and `#` (HUC1 specification section 1.6, HUC1 specification section 1.9, HUC1
  specification section 3.2). What they select or
  insert must be methods or static functions that the block could contain
  directly.
- For a generic target, these items run once for each prepared
  specialization, and each specialization gets its own `let1` values, as in
  a generic structure body.
- An `impl` may itself be selected by phase control at module scope, or
  generated as module code (HUC1 specification section 1.6, and section 3.4). It then
  follows the rules of a written one. A generated `impl` belongs to the
  file of its generation site, so that site must be in its target's file.
  It goes into the namespace of that site, unless it takes `specialize`
  (section 7). Late module output may contain an `impl` too (section 3.4).

A `let1` in an `impl` block, outside its methods, lives until the block's
closing brace, so its lifetime is its scope. Only the block's compile-time
items can use it. A method in the block cannot name it, because the method
may be prepared after the brace: a generic method at file end, and
any method again at each compiler call (HUC1 specification section 4.2).

```huc
struct Item {
    let value: i32;
}

impl Item {
    let1 answer: i32 = 42;

    if1 (answer > 40) { // Valid: runs inside the block.
        fn big(&self) -> bool { return true; }
    }

    @meta::module_before("let1 placed_answer: i32 = 42;");

    fn read<>(&self) -> i32 {
        return answer; // Error: a method cannot name the block's let1.
    }

    fn read_placed<>(&self) -> i32 {
        return placed_answer; // Valid: a module-level let1 above the impl.
    }
}
```

Put a value that methods need in a module-level `let1`. Compile-time code
in the block can place one above the block with `meta::module_before`,
as `read_placed` shows (section 3.4). A block's `let1` is destroyed at the
brace, so a pointer to it dangles after that (HUC1 specification section 4.1).

Placing a `let1` works while the module is being processed. A generic
`impl` first prepared after its module finished is different. It runs in
a late private view of the module's saved state (HUC1 specification section 1.8). A
`let1` that it places lives only in that private view, which is discarded
afterwards, and its name is a late name (section 3.4). A method prepared
later, such as a queued method, starts again from the
saved state, which has no such `let1`. The fallback for missing objects
reads only that saved state too (HUC1 specification section 1.8.1). So naming the
placed `let1` there is an error.

The same rule covers a `let1` in a structure body, and the header `let1`
of a `for1` at module scope (HUC1 specification section 1.6). A field
default cannot name its structure's `let1` either, because it is checked
after the brace. In general, a function can name only a module-level
`let1`, or one in its own body. So a deferred
function in a module-scope `for1` cannot name the loop's counter, because
it may be prepared after the loop ends. Compile-time code in the loop can
instead generate the function with the counter's value written into its
text, or generate a module-level `let1` above the function.

Design status: these capture and later-access restrictions are provisional,
pending a separate capture/lifetime design. Capturing an enclosing block's
`let1`, or later naming one created only in a discarded private view, remains
an error for now. This does not settle whether a future design may support it.

### 4.4 Preparation order

Read an `impl` in order. Compile-time items run where they stand. An
ordinary method on a non-generic type becomes visible at its header if
it has no earlier declaration. Prepare its body there. For a generic
method or a method of a generic structure, register the header and use
the queue in section 3.5. A compiler call still needs the definition at
the call, including for implicit `init`, `copy` and `drop` calls.

Inline bodies of ordinary methods on a non-generic structure are
prepared in source order immediately after completion, as if written in
an `impl` there. During the structure's preparation none of its own inline
bodies count as defined for compiler execution. An inline method can use a
later field or method in its structure, but it cannot introduce a later
`impl` member into scope. An ordinary body added in an `impl` needs a
forward for any later method it calls.

Module code is anchored at the declaration whose preparation generates it:

- An `impl` is the anchor for its methods. This includes the implicit
  `impl` for inline methods and the end-of-file `impl` of a queued method.
  An `impl` of a non-generic type is also the anchor for its own
  compile-time items.
- A structure is the anchor for the compile-time items in its body. The
  items of a generic `impl` run with the structure (section 4.2), so the
  structure is their anchor too.

An item that only requests a specialization never becomes its anchor.
Process placed code as in section 3.4. Static functions follow the same
rules.

### 4.5 The receiver `self` and static functions

A method declares an explicit receiver. It accesses its receiver
through `self`; a bare name never implicitly names a member. A member
function without a receiver is a static function.

```huc
let limit: i32 = 10;

struct Counter {
    let limit: i32;
    let mut hits: i32;

    fn over(&self, n: i32) -> bool { // Reads the object.
        return n > self.limit; // The field.
    }

    fn over_global(&self, n: i32) -> bool {
        return n > limit; // The module-level limit, not the field.
    }

    fn record(&mut self) -> void { // Changes the object.
        self.hits += 1;
    }

    fn finish(self) -> i32 { // Takes the object.
        return self.hits;
    }

    fn make(limit: i32) -> Counter { // No receiver: a static function.
        return Counter(limit, 0);
    }
}

fn main() -> i32 {
    let mut counter: Counter = Counter::make(10);
    counter.record();
    return counter.finish(); // Counter is Basic, so this copies it.
}
```

| Receiver | The method | Like the parameter (HUC0 specification section 6.9) |
|---|---|---|
| `&self` | reads the object | `value: T*` |
| `&mut self` | changes the object | `value: mut T*` |
| `self` | takes the object | `value: T` |
| `mut self` | takes the object and may change it | `mut value: T` |

- **Receiver.** A method declares its receiver as its first parameter, in
  one of these forms. The receiver takes no type: it is always the
  structure that the method belongs to. `&self` and `&mut self` replace
  implicit receivers and trailing `mut`, so `fn drop() mut -> void` becomes
  `fn drop(&mut self) -> void`. Calls do not change: `counter.over(7)` and
  `pointer->record()` pass the receiver under these rules.
- **What `self` means.** In every form, `self` names the object, so
  `self.limit` is a field and `self.get()` calls a method. `&self` is its
  address: `mut T*` with `&mut self` or `mut self`, and `T*` otherwise. `copy self` copies it. In
  Rust, `self` in an `&self` method is a reference instead, but HUC has no
  references (HUC0 specification section 4.3).
- **Borrowed receivers.** With `&self` or `&mut self`, `self` is the
  caller's object. Binding it and returning it transfer no value.
  - Track its direct fields at every depth. After
    `let name: Text = self.name;`, use `self.name = replacement;`
    before returning or using `self` as a whole. This holds even if
    the caller supplied an element or a pointee. No cleanup flag
    crosses the call (HUC0 specification section 6.12).
  - `drop self;` and an assignment to `self.[active]` are errors
    (HUC0 specification section 7.7).
  - A method executed in the compiler still needs an actual receiver
    object, never an expression binding (HUC1 specification section 1.7.1).
  - Read-only covers the object's own fields, not what a pointer field
    points to. With a field `target: mut i32*`, an `&self` method may
    write `*self.target = 5;`, but not `self.target = null;`.
- **Owned receivers.** With `self` or `mut self`, the method takes the
  object, as a by-value parameter does (HUC0 specification section 6.9). The call moves
  an Advanced object in, so the caller's local must be `mut` (HUC0 specification section 6.1),
  and the caller cannot use it afterwards (HUC0 specification section 6.12). A Basic object is
  copied. Inside the method, `self` is an
  owned parameter, tracked like any by-value parameter. Scope-exit cleanup
  runs for both forms unless ownership was transferred. Explicit `drop self;`,
  an assignment to `self.[active]`, and relocating an Advanced `self` onward
  require `mut self`; fixed `self` cannot be consumed again. `mut self` also
  permits mutation.
  The receiver is bound before ordinary arguments. Thus moving a named
  Advanced `x` into `x.consume(x.field)` makes the later argument a checked
  use of an inactive root. A fresh relocatable owned receiver is handed to
  its parameter at call entry. A non-relocatable receiver is built there;
  an existing non-relocatable object cannot transfer into it.
  `x = x.transform()` with an owned receiver is an error for an Advanced
  `x`, because the assignment destroys the old value first. In
  `x = (old x).transform()` the receiver takes `x` before that, so no old
  value remains to destroy (HUC0 specification section 6.3).
- **Pointer and subobject calls.** Both `p->finish()` and
  `(*p).finish()` may bind an owned receiver. Basic objects copy. Advanced
  objects require writable storage (`mut T*` for a pointer), relocate into
  the parameter and leave the source inactive. A pointer or element
  receiver leaves cleanup due. A direct field move cancels the
  corresponding cleanup (HUC0 specification section 6.4).
  All compiler method calls require a real receiver object.
- **No `this`.** `this` and `this->` are removed, and `&self` replaces
  `this`, as in `read_item(&self)`. `this` stays reserved: using it is an
  error that suggests `self` or `&self`, and the reserved `@this` of HUC1 specification section
  2.3 keeps its meaning. `self` is a reserved word too.
- **Members only through `self`.** A bare name never finds a member, so
  in `over_global`, `limit` is the module-level one.
- **Static functions.** A function in a structure or `impl` without a
  receiver is a static function. It has no object, so it cannot name
  `self`. It is called through its type: `Counter::make(10)`,
  `geo::Point::origin()`, `Box<i32>::make()`, or `T::make()` in generic
  code. When the part before `::` is a type, the name after it is one of
  that type's static functions. A static function cannot be called
  through an object, and a method cannot be called through its type.
  Otherwise, static functions follow every method rule in this document:
  declaration, preparation, specialization, attributes, generation
  anchors, and printing. `if1` and `#` in an `impl` may produce them too.
- **One kind per name.** In one structure, a name is either methods or
  static functions, never both. So overloads of one name are all methods
  or all static functions.
- **No receiver-only overloads.** Two declarations with the same name and
  ordinary parameter types and arity cannot differ only in receiver form.
  `self` versus `mut self` is binding mutability, not a distinct type. For
  overloads with different ordinary parameters, use the ordinary ranking
  rules, then check the selected receiver's permissions and transfer rules.
  Ownership, liveness, and receiver mutability are not tie-breakers or a
  reason to retry a different overload. HUC0 has no ordinary overloads.
- **Lifecycle members.** `init`, `copy`, and `drop` take borrowed
  receivers: `fn init(&mut self, ...)`, `fn copy(&self) -> T`, and
  `fn drop(&mut self) -> void`. None of them can be static or take an
  owned receiver.
- **HUC0.** HUC0 has the same rules, since both stages share syntax.

## 5. Recursive containers

### 5.1 Pointer-only containers work

```huc
struct Links<T: auto> {
    let mut first: mut T*;
    let mut last: mut T*;
}

struct Node {
    let links: Links<Node>; // Valid: Links only stores pointers.
}
```

An inline container that holds `T[N]` instead needs a complete element type,
so it cannot hold its incomplete owner.

### 5.2 Recursive values behind a pointer

`Vector<T>` stores a pointer and two counts. It tests
`is_relocatable<T>()` and selects a `copy` with `is_copyable<T>()`.
Both queries have early answers. A test of `is_basic<T>()` in `reserve`
requires the completed type, so it belongs in the body. The same applies
to the default-initialization test in `resize`.

```huc
struct Node {
    let value: i32;
    let mut children: Vector<Node>;

    fn append(&mut self) -> void {
        self.children.push(Node(1, Vector<Node>()));
    }
}

struct [nocopy] Window {
    let file: File;
    let mut children: Vector<Window>;
}
```

The vector selects its copy for `Node`. At completion `Node` gets a
fieldwise copy. When `reserve` is prepared, `is_basic<Node>()` is false.
Assume `File` is relocatable and cannot be copied. Without `[nocopy]` the
query about `Window` would give the wrong answer. Report the cause at
`file`. Two structures may likewise hold vectors of each other using
matching forwards.

When one of the structures is generic, declare the non-generic one
first and put the family definition above the query that needs it.

```huc
struct [nocopy] Panel;

struct Tree<T: auto> {
    let value: T;
    let mut panels: Vector<Panel>;
}

struct [nocopy] Panel {
    let mut trees: Vector<Tree<File>>;
}
```

`Vector<Tree<File>>` can now inspect `Tree<File>`. In turn,
`Vector<Panel>` can use the early answers for `Panel`. Since `Panel`
is noncopyable, so is `Vector<Panel>`. This prevents a fieldwise copy of
`Tree<T>` even for a copyable `T`. With only a forward of `Tree` above the
body of `Panel`, the first query about `Tree<File>` would give
[err-generic-definition](diagnostics.md#err-generic-definition).

A query may need to inspect a generic structure that itself holds an
unfinished type. Prepare its fields and headers once. If a held type is
unfinished, use its early answers when computing the queried property
from those fields, base, attributes and method declarations. The
specialization remains incomplete until all its parts complete. It still
cannot be built, measured or accessed by value in the meantime.

```huc
struct Entry<K: auto, V: auto> {
    let key: K;
    let mut value: V;
}

struct Json {
    let mut members: Vector<Entry<String, Json>>;

    fn first_key(&self) -> String* {
        if (self.members.empty()) { return null; }
        return &self.members.slots[0].key;
    }
}
```

The vector asks about `Entry<String, Json>`. It can store a pointer to
that type. The vector completes, then `Json`, then `Entry`, before
`first_key` is prepared. Print a forward of `Entry`, the vector, `Json`,
the definition of `Entry` and the `impl` containing `first_key` in that
order. Generic method bodies come at file end.

### 5.3 Requests during preparation

A query about a specialization already being prepared uses its early
answer without starting preparation again. A by-value field referring
back to a type still being prepared during a query waits for that type's
layout. A cycle of by-value fields remains an error.

```huc
struct Tree<T: auto> {
    let value: T;
    let mut children: Vector<Tree<T>>;
}
```

Either `Tree<i32>` or `Vector<Tree<i32>>` may be prepared first. With
`File`, a generated `[nocopy]` on `Tree<File>` works in both orders.
Without it, starting with the tree gives an early answer of true for
its copyability. That fails when `value` is checked. Starting with the
vector lets the query inspect the tree's fields. The `File` already
makes the answer false. Both types complete and neither is copyable.

### 5.4 Checking early answers

Compare only the property of the type that was queried. If `Json` gains
a noncopyable `file: File` field, report the dependency path
`Entry.value → Json.file → File` at the failing early answer. With
`Vector<Entry<File, Json>>` the key alone makes the answer false, so
`Json` needs no `[nocopy]` for that query. A queried type that never
completes is an error even if the answer looked certain.

## 6. At most 512 active compile-time calls

Compile-time execution allows at most 512 active HUC function calls. The
first call in an evaluation has depth 1, and entering depth 513 is an error.
This limit is fixed, not configurable (HUC1 specification section 1.11). The instruction,
allocation, specialization-depth, and generated-byte limits stay as they are.

Every active call counts, recursive or not:

- ordinary and deferred functions, methods, and code-builder functions;
- `init`, `copy`, and `drop` methods, including implicit calls. A fieldwise
  init or copy counts like one with a body, whether the source wrote it or
  HUC1 added it;
- HUC code run by an intrinsic, including an Advanced `drop_at`
  that calls a user `drop`. Basic `drop_at` evaluates its pointer
  once and invokes no cleanup.

Automatic field and element cleanup adds no frame of its own, and neither
does an intrinsic itself. `@` and `#` neither add a frame nor reset the
depth. A call's frame starts before its evaluation-mode body is prepared and
lasts through execution and cleanup, so compiler calls made while preparing
or cleaning up are nested. Calls that compute arguments run in the caller,
before the callee's frame starts. Preparing a runtime definition is not a
call, but compiler calls it makes count. Optimizations never change the
count.

```huc
fn descend<>(remaining: usize) -> usize {
    if (remaining == 0) {
        return 0;
    }
    return descend(remaining - 1);
}

let1 allowed: usize = @descend(511); // 512 active calls at the deepest point.
let1 rejected: usize = @descend(512); // Attempts call 513: error.
```

A runtime call to `descend(1000)` is not limited. Recursion over
compile-time data counts the same way: destroying a compile-time linked list
whose `drop` destroys the next node uses one frame per node, and copying the
recursive tree can require several calls per level.

[err-eval-call-depth](diagnostics.md#err-eval-call-depth) names the
limit and the attempted call. It then lists the active
frames from the innermost out, each with its function or specialization and
call site, and ends with the evaluation or insertion that started the chain.
The default diagnostic shows the 5 innermost and 5 outermost frames and
replaces the rest with one line saying how many it skipped. An
implementation option may show every frame. The specialization-depth
limit follows the original request chain
(section 3.5). It is independent of the active compiler call count.

## 7. Specializing another module's family

A file specializes another module's family with a `specialize` prefix on
one declaration:

```huc
module app.point;

import library.hash;

pub struct Point {
    let x: i32;
}

// Allowed: this file declares Point.
specialize library.hash
fn hash<><app::point::Point>(value: app::point::Point*) -> u64 {
    return as<u64>(value->x);
}

pub fn x_of(point: Point*) -> i32 {
    return point->x;
}
```

`specialize library.hash` puts only the next declaration in that module's
namespace, and the code after it is in `app.point` again. The keyword also
states the rule: another module accepts only specializations.

The declaration after the prefix is one specialization of a module-scope
`fn`, `struct`, or `let` family. Each specialization takes its own prefix,
and attributes stay after the declaration keyword, as in `fn [inline]`. An
`impl` for a structure specialization written this way takes the prefix
too, since an `impl` must be in its target's namespace (section 4.3):

```huc
specialize library.box
struct Box<><app::point::Point> { ... }

specialize library.box
impl Box<><app::point::Point> { ... }
```

- **Module name.** It is written as in a `module` line: the canonical name,
  not an import alias. It must name a visible module other than the file's
  own (HUC0 specification section 2.1).
- **Names inside.** Unqualified names resolve in the family's namespace, where
  other files' private declarations stay hidden (HUC1 specification section 1.3;
  compilation model section 6.4). The file's own imports, aliases, and private
  declarations still apply. So the example names its own type
  `app::point::Point`.
- **Unchanged rules.** Only an owning file may write the specialization, the
  family must be `pub`, and the end-of-file clash check and the
  late-specialization error apply under these rules (HUC1 specification section 1.3; compilation
  model section 9.5).
- **Code generated inside.** Local code from a `#` in such a
  specialization is allowed. Module code generated there would go into the
  family's namespace, so it is still an error (HUC1 specification section 3.2). Put such
  helpers in the file's own namespace and call them with a qualified name,
  as compilation model section 6.4 calls `app::point::mix`.
- **Generated specializations.** Generated module code may contain
  `specialize` declarations, which go into the named module's namespace as
  written ones do. Such a declaration belongs to the file of its
  generation site (section 3.4), so that file must be an owning file. Late
  module output may contain them too.
- **`module` lines.** In HUC1, a `module` line names only the
  file's own module. `specialize` is the only way to add to another module.
- **HUC0.** HUC0 has no families, so it has no `specialize`. A printed
  specialization still keeps its family's namespace (HUC1 specification section 1.3), so
  printed HUC0 opens a section of that namespace for it. The HUC0 root may
  open any namespace; file privacy and duplicate checks still apply
  (HUC0 specification section 2.1).

For example, these lines in `app.point`, below `Point`, generate the `hash`
specialization from the start of this section. The
[`meta` namespace](huc1-specification.md#21-bootstrap-boundary) is
already in scope.

```huc
fn hash_text<>() -> meta::Text {
    let point: meta::Text = "app::point::Point";
    return "specialize library.hash fn hash<><" + point + ">(value: "
        + point + "*) -> u64 { return as<u64>(value->x); }";
}

@meta::module(hash_text()); // Allowed: this file owns Point.
```

