# HUC1 diagnostic reference

For a staged program, start at the original source location. A warning
about a runtime operation can appear while preparing a specialization.
A failure during compiler execution also tells you which calls ran.

| When the problem appears | Where to look |
|---|---|
| Parsing or checking a selected body | [Shared diagnostics](#shared-diagnostics) |
| Resolving a family, binding, or generated declaration | [Staging errors](#staging-errors) |
| Running a compiler call | [Execution errors](#execution-errors) |
| Following a generated location or call chain | [Origins and evaluation notes](#origins-and-evaluation-notes) |
| Lowering, an external tool, or linking | [Build messages](../huc0/diagnostics.md#build-messages) |

Each heading is a stable code. The quote is the primary text, with
named arguments in braces. A note belongs to the preceding warning or
error. Examples are fragments with the necessary declarations in scope.
The [compiler messages](../../include/huc/common/Diagnostics.td)
supply the templates used in both references. The HUC1 compiler
and evaluator are planned.

## Reading a staged report

Suppose `Holder<T>` has a mutable field `item: T`, and `wrap` accepts
and returns a `T` by value.

```huc
fn renew<T: auto>(holder: mut Holder<T>*, flag: bool) -> void {
    if (flag) {
        holder->item = wrap(old holder->item);
    }
}
```

- A Basic `T` copies the field. There is no warning about cleanup.
- For a relocatable Advanced `Buffer`, the move empties the field.
  The assignment tries to destroy it before `wrap` runs.
- A non-relocatable `T` cannot transfer an existing field by value.
  That is [err-nonrelocatable](../huc0/diagnostics.md#err-nonrelocatable).

```text
error [err-empty-slot]
  cannot destroy 'holder->item' because a required value is missing
note [note-moved] 'holder->item' was moved here
note [note-specialization] while preparing 'renew<Buffer>'
```

[err-empty-slot](../huc0/diagnostics.md#err-empty-slot) applies when the
operation is reachable in the prepared body. The
[example](huc1-specification.md#58-runtime-checks-and-compiler-execution)
repairs the pointer case. Direct fields of `self` use ordinary assignment
for both categories.

## Shared diagnostics

For [labels, jumps and switches](../huc0/diagnostics.md#labels-jumps-and-switches),
check the prepared blocks after insertion. Point to both conflicting
declarations or cases, or to the jump, target and any binding it skips.
For each generated location include [note-insertion](#note-insertion)
and identify the generating iteration. A discarded `if1` arm supplies
no target. See the [two-block example](huc1-specification.md#582-labels-after-preparation).

Resolve named loop exits in the prepared function. For a generated
`break rows;` or `continue rows;`, show the exit and its insertion
origin. If `rows` resolves to a block or a loop that does not enclose
the exit, point back to that label, including its origin if generated.
A discarded `if1` branch supplies no label. A `for1` or `while1`
provides no ordinary loop target.

Apply the [closed enum checks](../huc0/diagnostics.md#closed-enums) to
inserted declarations and operands after substitution. A literal with
no matching enumerator is an error even on an untaken ordinary path.
Retain the request location when a binder supplied the literal.

Apply the
[shared bit and offset checks](../huc0/diagnostics.md#bit-reinterpretation-and-field-offsets)
after substitution. For `bit_as` report both types and target sizes.
Preserve the source and insertion origin of each `offset_of`
component. Report a missing field at the first invalid name in the
original path.

Apply the [union checks](../huc0/diagnostics.md#native-unions)
and [constant initializer checks](../huc0/diagnostics.md#constant-initializers)
after substitution. Show the request or insertion that supplied
the failing operation or operand. For a selected global or function,
apply the same errors and
[warn-undefined-operation](../huc0/diagnostics.md#warn-undefined-operation)
as in standalone HUC0. For ordinary code executed by the compiler
use the [evaluator errors](#operations-in-the-evaluator) only on
the path taken.

The HUC0 compiler and staging use the same runtime checker.
The links below open the entry with the message, example and remedy.
Report each warning where the checker finds it, with its original
source location and the available origin notes. One written line can
warn in several specializations, insertions or `for1` iterations.
A function checked for `@helper()` and for the program can warn in
both copies. Each report shows which use triggered it.

### Default warnings

| Diagnostic | What to check |
|---|---|
| [warn-self-address](../huc0/diagnostics.md#warn-self-address) | Can the object move after publishing its address? |
| [warn-result-alias](../huc0/diagnostics.md#warn-result-alias) | Does the call receive another path to its reserved result? |
| [warn-global-order](../huc0/diagnostics.md#warn-global-order) | Can a direct call use a later global too early? |
| [warn-byte-slot](../huc0/diagnostics.md#warn-byte-slot) | Does this specialization's size and alignment fit? |
| [warn-return-local-address](../huc0/diagnostics.md#warn-return-local-address) | Does the returned pointer point into this call's storage? |
| [warn-discarded-value](../huc0/diagnostics.md#warn-discarded-value) | Does this builder or the code it inserts discard an operator result, such as `n == read();`? |

The [other recommendations](../huc0/diagnostics.md#other-warnings)
and [optional warnings](../huc0/diagnostics.md#optional-warnings)
also apply to prepared operations. No warning arises inside a discarded
`if1` body. An `if` still prepares both branches.
There is no unused-import warning or warning for an ordinary
merge where a later import supplies the winning value.

### Shared errors

- [Source and syntax](../huc0/diagnostics.md#source-and-syntax)
- [Modules and declarations](../huc0/diagnostics.md#modules-and-declarations)
- [Order and lifetime](../huc0/diagnostics.md#order-and-lifetime)
- [Types and expressions](../huc0/diagnostics.md#types-and-expressions)
- [Control flow and calls](../huc0/diagnostics.md#control-flow-and-calls)
- [Lifecycle methods](../huc0/diagnostics.md#lifecycle-methods)
- [Layout and attributes](../huc0/diagnostics.md#layout-and-attributes)
- [Inheritance and dispatch](../huc0/diagnostics.md#inheritance-and-dispatch)
- [C integration](../huc0/diagnostics.md#c-integration)
- [Build messages](../huc0/diagnostics.md#build-messages)

## Staging errors

- [Staging and module boundaries](#staging-and-module-boundaries)
- [Families and specialization](#families-and-specialization)
- [Generated code and bindings](#generated-code-and-bindings)
- [Inference and implicit declarations](#inference-and-implicit-declarations)
- [Overloads and permissions](#overloads-and-permissions)
- [C names and output](#c-names-and-output)

## Staging and module boundaries

Apply the
[staging rules](huc1-specification.md#11-source-levels-and-preparation),
[import rules](huc1-specification.md#51-source-keywords-and-imports) and
module state rules in section
[1.8.1](huc1-specification.md#181-isolated-compiler-state-and-ordered-imports)
at the declaration or selected use.

The [compiler supplies `meta` and `std`](huc1-specification.md#21-bootstrap-boundary).
HUC1 binds `meta` before imports. Import `std` to write its names.
Neither module uses a project search path.

- A user module called `meta`, `meta.tools`, `std` or `std.io` gives
  [err-reserved-name](../huc0/diagnostics.md#err-reserved-name). The same
  applies to a top-level declaration such as `struct std`.
- In a function declaring `args: Types`, a declaration such as
  `let args_0: i32 = 1;` gives
  [err-reserved-name](../huc0/diagnostics.md#err-reserved-name).
  Rename the local or the list. The [entry names](huc1-specification.md#51-source-keywords-and-imports)
  are reserved even for an empty list. Check inserted declarations too.
- Importing `meta` gives [err-builtin-import](#err-builtin-import).
- An import alias that takes either reserved name, even implicitly in
  `import app.std;`, gives [err-import-alias](../huc0/diagnostics.md#err-import-alias).
  Suggest `import app.std as tools;`.

Local variables can use either name. A generated canonical path such as
`std::check_failed` still needs the module to be visible at the site.

### err-phase-keyword

> unsupported staging keyword '{token}'

Use `fn1` for a module-level builder, `fn helper<>()` for a deferred
function and `struct Helper<>` for a deferred structure. Reject `struct1`.
A keyword after a member separator follows the member grammar.

### err-phase-import

> '{module}' is unavailable for {use} through this import

A retained runtime reference needs `import`. `import1` grants
compiler-only access to a module, including `std`. An `import1` cannot be
re-exported with `pub`. A compiler operation such as `meta::allocate` left
in runtime code gives [err-phase-escape](#err-phase-escape).

**Notes** [note-import](../huc0/diagnostics.md#note-import)

### err-builtin-import

> module '{module}' is built in and needs no import

A HUC1 file imports `meta`, with any import form or alias. Suggest removing
the line. Every HUC1 file can use
[`meta::`](huc1-specification.md#21-bootstrap-boundary) without it.

### err-huc0-import

> module '{module}' needs '{required}', but only '{found}' exists

For `import app.io;`, search all roots for `app/io.huc1`. Report this
error only if that search fails and a root supplies `app/io.huc0`.
The same rule applies to `import1` and `pub import`. A HUC1 version of
the module needs HUC1 versions of its imports too. If neither file
exists, use [err-module-not-found](../huc0/diagnostics.md#err-module-not-found).

**Notes** [note-import](../huc0/diagnostics.md#note-import)

### err-namespace-owner

> '{module}' belongs to a different source file

An authored file, even the root, tries to open someone else's namespace or add
a declaration there without a specialization. Use an eligible
`specialize module.name` declaration for an external specialization.

**Notes** [note-import](../huc0/diagnostics.md#note-import)

### err-deferred-delimiter

> cannot find the closing delimiter of this deferred {construct}

The scanner cannot locate the end of an opaque body or deferred attribute
list. An otherwise malformed skipped body gets no token, type or staging error.

**Notes** [note-source](../huc0/diagnostics.md#note-source)

### err-phase-condition

> '{construct}' requires a compiler-known boolean

A compile-time condition such as `if1 (runtime_flag)` depends on runtime data
or has the wrong type. Select at runtime with `if` when the data arrives only
then.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-phase-context

> '{item}' cannot appear in the selected {context}

After selection an item must be valid in that precise scope. A function
statement cannot be inserted at module scope. Selection introduces no
extra runtime block.

**Notes** [note-insertion](#note-insertion)

### err-preparation-value

> '{name}' has no value while this body is being prepared

An `if1`, `@` or insertion tries to inspect a value parameter or local before
execution. Supply a binder, use a `let1` value, or perform the test inside the
executing body.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-phase-escape

> compiler-only '{item}' cannot appear in printed HUC0

A program body, signature or field requires compiler-only storage or
operations. This includes retaining `meta::allocate` or a compiler
check. Use `@std::check(test);` to check a compiler value during
preparation or `#std::check(test);` to test it when the body runs.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-materialize

> cannot write compiler value of type '{type}' as runtime source

An evaluated expression has no allowed runtime spelling. A substitution
can quote a compiler string or view. A pointer into an allocation cannot
stand for a literal, even if the bytes end in zero. Use the complete view
to copy the bytes into the fragment.

For a captured operand, point to the compiler value that has no
HUC0 spelling of the same type. In `#save(.count, text.size());`
a compiler view `text` is the problem. Compute `@text.size()` first.

**Notes** [note-source](../huc0/diagnostics.md#note-source)

### err-phase-item

> standalone '@' item must produce void or never, found '{type}'

An `@` statement must complete a check or another compiler action.
Use `#builder();` to insert a fragment. Keep a result with
`let1 part: auto = #builder();`.

### err-phase-assignment

> '{target}' is not writable compiler storage

At module or type scope an assignment item targets runtime storage, a fixed
binding or another ineligible place. Use `let1 mut` for writable compiler
state. The item cannot be public.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-compiler-capture

> '{name}' does not survive into this deferred body

A method or a field default captures an enclosing type or impl block's
`let1`, or a module compile-time loop counter. Pass it explicitly or make it a
supported module binding.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-compiler-mutable

> non-generic function cannot name mutable compiler binding '{name}'

A non-generic function refers directly to `let1 mut` storage. Pass an eligible
pointer when evaluating a function, or use a deferred helper where compiler
storage is permitted.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-state-unavailable

> no completed compiler state can supply '{name}'

An absent object has no readable version in its declaring module's completed
state. Pass the needed input explicitly. An existing inactive or deallocated
entry must use ordinary lifetime diagnostics.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-state-read-only

> cannot {operation} '{name}' through a read-only module fallback

The current compiler state lacks the entry and reads the declaring module's
saved value. Mutating through an alias, extracting, destroying, or releasing
that storage is forbidden. An independent copy can be valid.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-late-private-name

> '{name}' exists only in an earlier private preparation

A later request names a declaration generated after the defining module
finished. Define a shared helper in the original module scope instead.

**Notes** [note-insertion](#note-insertion),
[note-specialization](#note-specialization)

### err-compiler-binding

> '{operation}' cannot apply to {binding}

Compiler lifetime operations need real storage and the appropriate binding.
For example, `drop` and `.[active]` cannot target module-level `let1` or
captured operands. `let1` itself takes no attribute list.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

## Families and specialization

See [angle headers](huc1-specification.md#12-uniform-generic-families),
[selection](huc1-specification.md#13-selection-and-printing) and
[generic variables](huc1-specification.md#14-generic-variable-families).
Selection uses the headers. An error in the chosen body is reported for that
request.

### err-family-header

> expected a binder declaration or a specialization pattern for '{name}'

For `fn first<T>(...)`, suggest `<T: auto>` to introduce a binder or `<><T>`
to specialize on an existing type. A request has only one angle list.

### err-family-scope

> a {kind} family cannot be declared in {scope}

A structure or builder family must be at module scope. A `fn` family can also
be a member. Generic `let` is allowed at module or local scope and cannot be a
field.

### err-family-name

> '{name}' cannot name both a generic family and a non-generic overload set

One `fn` name already denotes a primary or an overload set. Use a full
specialization such as `fn convert<><i32>(...)` for a concrete family
case. A separate `fn1` family can share the name.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-binder

> invalid binder '{binder}' because {reason}

Each binder needs a name and type. Reject `mut` on the name and defaults
on specializations. A primary can give defaults to the last binders before the
list. A [list binder](huc1-specification.md#variadic-families) must come last and takes no default. For
`<Types: meta::Args, T: auto>` put `T` first. Reject a second list binder.

For a [value key](huc1-specification.md#values-in-angle-brackets),
identify the first disqualifying part. An Advanced type or a data
pointer prevents a key. Inspect bases, array elements, all
union members and the table pointer of a virtual structure.
For `std::StringView`, point to `Slice<c8>.first`. A C union has no
tracked selection to compare. A required part must have a written
value. A pointer in a callback's signature is fine.
For a special builder form use [err-builder-storage](#err-builder-storage).

### err-binder-kind

> '{binder}' requires {expected}, found {actual}

A supplied value, type or family has the wrong kind. `C<T>` matches
a request with one angle entry after expansion. An `auto` binder used
as a type must hold a type. Apply this check to each list entry and
give its index. A whole family cannot be an entry. If `Types` holds
a value, `args: Types` cannot use it as a parameter type.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-binder-deduction

> cannot deduce '{binder}' for '{family}'

The argument types do not determine a unique binding or a required angle
argument is missing. Supply it explicitly. A structure or variable needs its
angle list even with zero binders. A constructor call cannot infer
a structure's arguments. For `Tuple(1, true)` write
`Tuple<i32, bool>(1, true)` or call a
[factory](use-cases-and-examples.md#451-factory-functions).

In [`notify(s, n)`](huc1-specification.md#deducing-a-list), identify
entry zero, the `i64` from `s` and the `i32` from `n`. For different
lengths give both counts and their sources. For an untyped `null`
or overloaded name without context, show where the caller can
write the type. A specialization cannot supply it.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-candidate](../huc0/diagnostics.md#note-candidate)

### err-phase-arguments

> invalid angle arguments for '{family}' because {reason}

The request has the wrong count, supplies a value unavailable to the compiler,
or does not satisfy the declared type. A typed count such as `N: usize`
requires a matching compiler value.

For `f<Types: meta::Args>(args: Types)` the [supplied list](huc1-specification.md#deducing-a-list)
is complete. Report both counts. In `f<i32>()` one operand is missing.
In `f<i32>(1, true)` point to the extra operand. Write `f(1, true)`
or `f<i32, bool>(1, true)`.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-list-use

> cannot use '{name}' as {role}

Use `meta::Args` only for the last binder. Write
`<Types: meta::Args>(args: Types)` for values or captures, or
`args: Types*` for one pointer per type. An expanding parameter
must come last. A whole list cannot supply one value, as in
`type_of(args)`, `&args`, `copy args` or `old args`. Select
`args[i]` for a parameter and `Types[i]*` for one pointer type.
Reject `Types*[i]` and `mut<args>`. Each `mut?` entry has its own
permission. Use `mut<args[i]>` to follow one pointer. For `1 + $args`
point to the substitution at insertion.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-insertion](#note-insertion)

### err-list-index

> invalid index for '{name}' because {reason}

Use an integer known during preparation. Point to the index and
give the count for a range error. With three entries, `args[3]` and
`args_3` are both past the end. Check `mut<args[i]>` at the same
index, including in a result type. Write `args_0` in place of `args_00`.
Use `for1` to visit the entries. Reading a `let` binding too early
to compute an index gives [err-preparation-value](#err-preparation-value).

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-specialization-header

> invalid specialization of '{family}' because {reason}

The primary must already exist, and the pattern and binders must be well
formed. A specialization has no independent `pub`. Place `if1` inside the
body, never on the selection header.

Use `<><>` only for a primary whose sole binder is a list. Match one
pattern per leading binder first. A list binder must stand last in
its own brackets. Reject `<Rest, T>`, `<Rest[0], Rest>` and `<Rest*>`.
A function specialization keeps the primary's expanded parameter types
and forms. A parameter such as `rest: Rest*` can preserve those types.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-specialization-owner

> this file cannot specialize '{family}' for '{pattern}'

Check the primary namespace, visibility and owning-file rule. A file defining
`Point` can specialize a public family on `Pair<Point, T>`, but the binder in
`Pair<T, Point>` comes too early. An alias gives no ownership.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-specialization-overlap

> specializations of '{family}' overlap at '{pattern}'

At file completion, two declarations across the relevant import closure can
match a common request and neither wins. Add an exact overlap specialization
when the rules permit it.

**Notes** [note-candidate](../huc0/diagnostics.md#note-candidate),
[note-import](../huc0/diagnostics.md#note-import)

### err-ambiguous-specialization

> no unique most-specific specialization of '{request}'

Two equal or incomparable patterns match the same request. Point to their
patterns. Reordering source declarations cannot break the tie.

**Notes** [note-candidate](../huc0/diagnostics.md#note-candidate),
[note-specialization](#note-specialization)

### err-late-specialization

> new specialization would change the earlier selection for '{request}'

A later declaration would win or make a previous selection ambiguous. Show the
earlier request and chosen declaration. A later losing candidate is allowed.

**Notes** [note-specialization](#note-specialization),
[note-declaration](../huc0/diagnostics.md#note-declaration)

### err-generic-impl

> 'impl' for '{family}' does not match a declared family header

The binder list or pattern differs from the corresponding primary or
specialization. An impl cannot introduce a specialization.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-late-impl

> 'impl' appears after preparation of '{type}' began

Move the generic `impl` below the definition it extends and above the
first use that starts preparing a type from that definition. A pointer
to `Arena<Node>` only selects it. A field of that type, member lookup
or a query such as `is_copyable<Arena<Node>>()` starts preparation.
Point to that first use, including when it occurs in compiler code.

**Notes** [note-specialization](#note-specialization)

### err-generic-let-header

> generic variable '{name}' needs a plain header and a selection block

Reject outer attributes, `mut` on the name, type or initializer on a generic
`let` at header parsing, even before a request. Put them on the inner
declaration. A selection block requires an angle header.

### err-generic-let-result

> selection of '{family}' must leave one runtime 'let' named '{family}'

The selected body leaves zero, multiple, wrongly named, or additional retained
items. For example, `let flag<> { let flag: bool = true; }` produces one
correctly named value.

**Notes** [note-specialization](#note-specialization)

### err-generic-let-insertion

> cannot insert code in a generic variable selection body

Reject `#` in the selected body, including an inner attribute list. Select a
declaration with `if1` instead.

**Notes** [note-specialization](#note-specialization)

### err-completion-context

> '{operation}' requires '{type}' to be complete at this request

A query or member operation needs facts absent at this use. A pointer
can be complete while the pointee is incomplete. Check the supplied C
view at every request, even when another request prepared the body.
An early copyability or relocatability query on a native type requires
that type to complete.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-early-answer

> '{query}' returned {early} before '{type}' was complete, but the result is
> {actual}

At completion, an early answer to `is_copyable` or `is_relocatable`
disagrees with the type. Show the query and the cause, including the
field path, for example `Entry.value → Json.file → File`. Where legal,
suggest `[nocopy]` or `[norelocate]` on the definition and its forwards.
An abstract base with a fieldwise copy cannot take `[nocopy]`.

**Notes** [note-dependency](#note-dependency),
[note-specialization](#note-specialization)

### err-variable-cycle

> global '{name}' depends on itself through {chain}

The initializers of distinct generic globals directly name one another.
Show the chain, such as `ring<0> → ring<1> → ring<0>`. A global can form
its own [self-link](huc1-specification.md#585-constant-initializers).
For early reads through calls see
[warn-global-order](../huc0/diagnostics.md#warn-global-order).

**Notes** [note-dependency](#note-dependency),
[note-specialization](#note-specialization)

## Generated code and bindings

At [preparation](huc1-specification.md#32-code-values-and--insertion),
check the binding and kind of every substitution, including in branches skipped
during execution. An unknown `$nmae` gives [err-unknown-name](../huc0/diagnostics.md#err-unknown-name). Reject a float,
type, fragment or captured expression used to finish a name. At construction,
reject a negative integer ending and show the call that supplied it. Check the
resulting items and block substitutions at insertion. Show the builder and
insertion chain for generated tokens. Point into the caller's block for errors
in its statements.

### err-expr-type

> expression of type '{actual}' cannot bind exactly to '{expected}'

An operand must have the exact parameter type. A capture cannot drop
pointer permissions. A program body needs a HUC0 expression. In a
compiler body the expression may use a compiler local that will exist
when that body runs. For a fixed compiler value without a spelling,
see [err-materialize](#err-materialize).

**Notes** [note-required-type](../huc0/diagnostics.md#note-required-type)

### err-expr-value

> '{name}' describes an expression and cannot be used as a value

The builder tries to read, mutate, address, return or store a capture.
Forward the parameter unchanged, inspect its type with `type_of` or
its spelling with `meta::expr`, or substitute it with `$`. For
`if (enabled)`, show `if ($enabled)` in the fragment and the alternative
of an eligible angle argument such as `<Enabled: bool>`.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-capture-scope

> captured '{name}' no longer names the original declaration

A declaration used by a captured expression is hidden or out of scope
at insertion. Point to the original declaration, the hiding declaration
if any, and the insertion. A generated local needs a different name
when it would hide a captured local.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-source](../huc0/diagnostics.md#note-source),
[note-insertion](#note-insertion)

### err-expr-text

> 'meta::expr' requires a captured parameter of this builder

Pass an expression parameter of the executing `fn1`, optionally
parenthesized. For a list, select one capture with `meta::expr(args[i])`.
A value parameter, special form, local or arbitrary expression has
no incoming capture. The returned `std::StringView`
describes the parenthesized operand without evaluating it.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-text-argument

> 'meta::error' expects a compiler-known string literal or std::StringView

Pass one literal or a compiler-known view. For a computed message,
build a `std::String` with `append` and `append_number`, then pass
`message.view()`. A string argument to `#` is a different error.

### err-insertion-type

> '#' expects meta::Code, found '{type}'

A string cannot supply executable code. Build a `meta::Code` with
`meta::local { work(); }`. To emit text as data, substitute it inside
the braces. A name literal such as `.item` supplies only a spelling.

**Notes** [note-insertion](#note-insertion)

### err-insertion-context

> generated {item} cannot appear in {context}

A fragment is invalid in the receiving scope. A generated `return` at module
scope cannot be made valid by the builder's own function context. Use ordinary
parse or type errors for errors inside otherwise eligible items.

**Notes** [note-insertion](#note-insertion)

### err-builder-header

> invalid builder '{name}' because {reason}

A builder takes no receiver, attributes, written result type or
`let1` parameter. A capture cannot take `mut` on the name.
For a misplaced declaration use [err-family-scope](#err-family-scope).
Only a builder can specialize a builder. Match parameter forms and
types after substitution.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-builder-call

> cannot call builder '{name}' because {reason}

Select a builder with `#`. A bare call or `@f()` selects `fn`. If only
a builder exists, point to its declaration and show the required prefix.
Reject calls through objects or types, discarded fragments, and a
selected builder that fails to return a fragment on every path.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-insertion](#note-insertion)

### err-builder-storage

> cannot use '{type}' in {context}

Reject special builder forms in a `fn` signature, function type,
field, array, pointer, container or specialization argument. For
`fn make<>() -> meta::Code`, write `fn1 make()` and omit the result
type. Check aliases, deduction, defaults and patterns.
A fragment can live in a compiler binding.
A constructed name can only initialize a fixed `meta::Name` local
in an executing builder. A block parameter has no stored value.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-builder-name

> invalid generated name because {reason}

A name argument needs a name literal or an unchanged name parameter.
`meta::Name(view)` takes exactly `std::StringView` and validates every
byte of one identifier immediately. Reject empty or invalid names, a
leading dot, an embedded zero and `_`. Point to the construction even
if the name is unused. A quoted string in an identifier position needs
a name constructed before substitution.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-insertion](#note-insertion), [note-evaluation](#note-evaluation)

### err-block-parameter

> invalid meta::Block parameter because {reason}

Only the first parameter of a builder may have type `meta::Block`.
Reject a second one, `mut`, a default or a changed block requirement
in a specialization. The block does not occupy an argument position.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-block-attachment

> invalid caller block because {reason}

A builder declaring `meta::Block` needs `: { … }` at insertion, even
for empty code. A saved fragment carries this requirement. Point to
its original call. Reject an unexpected block, a missing colon and a
block supplied to a builder call in an expression.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-insertion](#note-insertion)

### err-block-substitution

> cannot substitute the caller's block because {reason}

A reached `$body` must stand where a statement block can go. Reject
passing a block to another function, including through a fragment
that needs a block. Check copies and splices, nested code literals,
module actions and other insertions. A builder cannot
return a fragment needing a block without declaring `meta::Block`.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-insertion](#note-insertion), [note-evaluation](#note-evaluation)

### err-generated-module-name

> generated module path '{path}' must be canonical and visible at the
> insertion site

The builder wrote an import alias instead of a canonical path. Use
`library::output::record` if that module and declaration are visible. Authored
code in the caller's block retains its aliases.

**Notes** [note-insertion](#note-insertion),
[note-import](../huc0/diagnostics.md#note-import)

### err-module-action

> '{action}' can only publish declarations while preparing the program

A module action was reached while preparing a compiler call, including
a builder. A builder can return a fragment containing the action.
Publish it by inserting the fragment while preparing the program.
For program-only work use `if1 (meta::for_program())`.

**Notes** [note-evaluation](#note-evaluation),
[note-insertion](#note-insertion)

### err-module-before-recursion

> processing 'module_before' output cannot generate more module output

Processing code placed by `meta::module_before` generates more module code.
Move the second action outside the placed code. The restriction ends when
processing finishes. A generic body queued there may generate module code
when it runs at file end.

**Notes** [note-insertion](#note-insertion)

### err-module-action-owner

> a module action cannot add declarations to another module's namespace

A specialization in someone else's namespace tries a module action, or
inserted code tries to introduce an import or foreign module section. Declare
helpers in the owning file's namespace.

**Notes** [note-insertion](#note-insertion),
[note-declaration](../huc0/diagnostics.md#note-declaration)

### err-pending-output

> '{name}' is not visible until the requesting declaration is complete

A function calls a helper it queued with `meta::module`. Supply a forward
declaration first or publish an eligible declaration with `module_before`.

**Notes** [note-insertion](#note-insertion)

### err-generated-duplicate

> generated declaration '{name}' conflicts with an earlier declaration

The declarations fail the sharing test or are never shareable. Identical
renderings can carry different bindings. Compare each token, including
whether it is bound or left for lookup. Two identical generated module
`let1` declarations still conflict. Report both origins.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-insertion](#note-insertion)

### err-generated-position

> shared declaration '{name}' reads different values of '{intrinsic}' at its
> origins

A shared declaration reads a source position that differs between sites. For
example, two calls on different lines generate one helper that reads
`source_line()`. Show both origins and use distinct declarations or supply the
position explicitly.

**Notes** [note-insertion](#note-insertion),
[note-source](../huc0/diagnostics.md#note-source)

### err-generated-attributes

> expected a comma-separated attribute list without a caller block

Reject a fragment that needs a caller block, an attached block or a
non-attribute item. Empty output contributes no entry. Check the
combined list for conflicting or repeated attributes after insertion.

**Notes** [note-insertion](#note-insertion)

## Inference and implicit declarations

See
[inference](huc1-specification.md#52-inference-arrays-and-concrete-output),
[layout and property queries](huc1-specification.md#53-layout-and-property-queries),
[type_of](huc1-specification.md#514-type_of) and the conditions for
adding an init or copy in section
[5.15](huc1-specification.md#515-declarations-that-huc1-adds-to-a-structure).

When a structure receives no automatic `copy`, the declaration can
still be valid. At an attempted copy, report
[err-copy-unavailable](../huc0/diagnostics.md#err-copy-unavailable)
and identify the missing condition in
[note-member-unavailable](../huc0/diagnostics.md#note-member-unavailable).

```text
error [err-copy-unavailable] 'Log' does not support 'copy'
note [note-member-unavailable]
  'Log' has no usable 'copy' because it declares 'drop' and no explicit copy
```

If the type owns a resource, implement an independent copy or keep it
move-only. A fieldwise copy is appropriate only if both objects can
release their resources independently.

### err-auto-context

> 'auto' is unavailable here, use a binding with an initializer or write the
> type

A deduced binding lacks an initializer, or a function parameter or result
attempts to use `auto` instead of a written type. In a function header
introduce a binder such as `T: auto` and use `T`.

### err-auto-match

> cannot deduce '{pattern}' from '{actual}'

The initializer does not match the written parts of the pattern, as in
`let items: Vector<auto> = 5;`. An untyped `null` or unresolved overload also
needs more type information.

**Notes** [note-required-type](../huc0/diagnostics.md#note-required-type)

### err-auto-field

> field '{field}' needs a written type without 'auto'

The layout needs the type of every field before the field defaults are
checked. Write `Text[3]` in place of `Text[auto]`. A local, a `let1` and a
global can use `auto`.

### err-array-length

> expected a positive compiler-known usize length, found {value}

An array length expression is unavailable at preparation, zero, or of the
wrong type. For zero capacity use `if1` to choose a representation without
that array.

**Notes** [note-specialization](#note-specialization)

### err-phase-attribute

> attribute '{attribute}' requires {expected} during preparation

An integer argument is unavailable or a computed value is used where an option
name is needed. Generate the whole attribute when choosing an option. Check
the resulting range in the selected specialization.

**Notes** [note-specialization](#note-specialization)

### err-type-query

> '{query}' cannot inspect '{type}' at this point

A layout query needs a complete program type. A pointer to an incomplete
program type has a known size. A name or caller block has no object
properties to inspect. A code fragment has no runtime layout.
Only `is_copyable` and `is_relocatable` can use an unfinished native
record. A [field offset](huc1-specification.md#field-offsets) needs
the whole layout. For an incomplete C view supplied to a generic, see
[err-completion-context](#err-completion-context).

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-type-of-context

> 'type_of' is unavailable in {position}

The expression-type form occurs in a header, field or global. Use it in a body
where types are permitted, as in `let next: type_of(x) = x;`.

### err-type-of-operand

> '{expression}' has no independent type for 'type_of'

An untyped null, family name or overload set lacks its own type. Supply a
typed expression first. A valid operand is inspected without moving its value.

### err-family-forward

> invalid forward declaration for '{family}' because {reason}

Only `fn`, `fn1` and `struct` primaries may be forwarded. Keep defaults on
the first declaration. A structure family forward has no attributes,
including generated ones. Repeat
`callconv` on a generic function forward if present.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-generic-definition

> definition of '{name}' is unavailable at the request for '{specialization}'

A compiler call needs the selected definition at the call. A runtime
call can use a matching forward if the definition follows in the same
file. A generic type needs its definition when preparation starts.
For a query in a container, show the field that requested the
container and the query that needs the element's definition. See
[the `Panel` example](declarations-and-preparation.md#52-recursive-values-behind-a-pointer).

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

## Overloads and permissions

See [overload selection](huc1-specification.md#57-non-generic-overloads),
[function values](huc1-specification.md#512-function-types-and-function-values)
and permission inference in section
[5.13](huc1-specification.md#513-a-permission-that-follows-the-argument).

### err-overload-conflict

> '{name}' cannot be overloaded by {difference} alone

Receiver form or return type alone cannot distinguish overloads. Do not
combine method and static functions under one name or add an overload for a
permission already covered by `mut?`. Identical signatures after
expansion give [err-duplicate-name](../huc0/diagnostics.md#err-duplicate-name).
This includes `init(&mut self)` beside `init(&mut self, args: Types)`
when the structure's list is empty.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-virtual-family

> virtual method '{name}' cannot be a family or overload

Even an empty angle header makes a family. Declare a single non-generic
virtual slot and call a helper family from its body.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-function-selection

> '{name}' needs a complete expected function type to select a value

As a value, an overload set needs an exact expected function type.
A family request needs one for permission selection only if a `mut?`
parameter or receiver [remains after expansion](huc1-specification.md#5136-the-name-as-a-function-value).
Identify the first unresolved position. For `let f: auto = scan<i32>;`
it is `args_0`. Supply the function type or `as<F>`. Accept
`let f: auto = scan<>;` because it has no such position.

**Notes** [note-candidate](../huc0/diagnostics.md#note-candidate)

### err-function-request

> function family '{name}' needs a fully specified request here

A bare family name is used as a value. Supply all binders that lack defaults,
for example `convert<i32>`. There are no ordinary call arguments from which to
deduce them.

### err-retained-null-call

> substitution makes the callee of this retained call null

`if (run) { F(); }` retains the call even when the runtime argument is false.
For a known nullable binder, select with `if1 (F != null)`. Calling an actual
null value in the evaluator gives [err-eval-null-call](#err-eval-null-call).

**Notes** [note-specialization](#note-specialization)

### err-permission-token

> write 'mut?' with no space before '?'

A permission in a type is spelled `mut ? T*`. Join the two tokens. A
conditional expression keeps its normal meaning.

### err-permission-family

> '{parameter}' uses 'mut?' in a function without an angle list

Change `fn find(...)` to `fn find<>(...)` if both versions should be prepared
on demand. The declaration cannot be exported or virtual.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-permission-position

> 'mut?' cannot choose a permission for {position}

The choosing position must be the parameter's own pointer or a borrowed
receiver. For a result, name the input it follows, such as `mut<self> T*`. A
field may use a boolean binder.

### err-permission-source

> '{name}' cannot supply a permission here

`mut<name>` and `meta::is_writable(name)` require a pointer parameter
of the same function or a borrowed receiver. Apply the same check to
`args[i]` and its expanded name, such as `args_0`. A binding's `mut`
alone and a chain of dependent permissions are ineligible. Report an
invalid index with [err-list-index](#err-list-index).

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-permission-bool

> computed permission requires a compiler-known boolean, found '{type}'

A computed permission is neither a permitted named source nor a compiler
boolean. In a specialization pattern use fixed `mut` or no permission instead
of a computation.

### err-permission-mismatch

> '{argument}' cannot supply the permission selected by '{parameter}'

The choosing position determines the version. A following input cannot weaken
it. If `mut<first> T*` is writable, passing a fixed second object fails.
Choose a read-only first argument if that is intended.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-required-type](../huc0/diagnostics.md#note-required-type)

## C names and output

See [C integration during staging](c-integration-staging.md). Shared C errors
still refer to the original C unit. A printed reference must designate the
same entity.

### err-generated-c

> C blocks must be written directly at module scope

A generated fragment or selected `if1` arm contributes an `extern "C"`
block. Put it in the original module and use C preprocessing inside the block.

**Notes** [note-insertion](#note-insertion)

### err-foreign-context

> '{name}' would refer to a different C entity in '{module}'

A function, global or other C name is absent or has a different identity at
its printed position. In particular a static function cannot move to another
module. Use a HUC wrapper in the original module.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-specialization](#note-specialization)

### err-foreign-spelling

> cannot print the inferred C type '{type}', provide a C typedef

An anonymous nested record or an unsupported callback spelling has no usable
name. Introduce an explicit typedef in the C block. A named type may instead
be preserved with a printer-generated alias.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-generic-export

> cannot export '{name}' as a single C symbol

A generic family or overloaded name asks for `export`. Provide a non-generic,
unambiguous exported wrapper for a chosen specialization. A permitted
`callconv(c)` family may still supply a callback.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration)

### err-package-fingerprint

> packages '{first}' and '{second}' require different definitions of
> '{dependency}'

For the future package model only, an existing package was built against a
different dependency fingerprint. Name the packages to rebuild. See
[definition fingerprints](compilation-model.md#137-definition-fingerprints).

## Execution errors

These checks run on the executed path with the target layout. A failure
stops the evaluation and carries its call stack, regardless of runtime
warning settings. See HUC1 specification section
[4.1](huc1-specification.md#41-running-functions-in-the-compiler).

- [Operations in the evaluator](#operations-in-the-evaluator)
- [Storage in the evaluator](#storage-in-the-evaluator)

## Operations in the evaluator

Apply the
[compiler execution rules](huc1-specification.md#4-compile-time-execution-model)
to actual calls, including generated bodies. Stop at a reached failure. An
untaken ordinary branch can still contain a source error.

### err-eval-enum

> value {value} names no member of '{type}' during compiler execution

When an executed `enum_as` produces an unnamed value or a read
encounters one, stop evaluation. Show the value, the enum type and
the [evaluation trace](#origins-and-evaluation-notes). For a computed
input the check applies only to the path taken. A generated runtime
conversion has no implicit membership test.

**Notes** [note-evaluation](#note-evaluation)

### err-user

> {message}

Execution reaches `meta::error(message)`. Preserve the supplied text
exactly, even if it contains braces or looks like a diagnostic code. Point to
the call and its request. Failure in a selected specialization never tries a
different candidate.

```huc
if1 (Count > 64) {
    @meta::error("expected at most 64 entries");
}
```

For `Count == 65` this reports `expected at most 64 entries`.
The discarded branch for `Count == 64` reports nothing.

**Notes** [note-evaluation](#note-evaluation),
[note-specialization](#note-specialization)

### err-eval-panic

> evaluated code would cause a fatal runtime error

Report this at the executed expression that would cause a
[fatal runtime error](../huc0/huc0-specification.md#65-destruction-order),
for example an indirect call to an abstract method during construction.
Stop the evaluation and show the call trace. An unselected branch does
not trigger the diagnostic.

A function named `panic` follows its own definition. For example,
`@panic()` can return 7. An executed foreign call gives
[err-eval-body](#err-eval-body), and a reached `meta::error` gives
[err-user](#err-user).

**Notes** [note-evaluation](#note-evaluation)

### err-eval-runtime

> cannot {operation} runtime storage '{place}' during compiler execution

A compiler call reads or writes a runtime object, including through an alias.
A compiler-known immutable constant needs no access to runtime storage.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-eval-body

> cannot evaluate '{callee}' without an available HUC definition

The executed path reaches a foreign or native call or a declaration whose
checked body is unavailable. An earlier prototype alone suffices for a runtime
call.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-eval-unsupported

> '{operation}' is unavailable during compiler execution

An executed operation would rely on an unsupported feature or external state.
For example, an ordinary deferred wrapper cannot make a clock or network read
available.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-volatile

> cannot perform a volatile access during compiler execution

An executed volatile intrinsic or foreign place requires an observable runtime
access. Select the target operation only while preparing the program.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-address

> cannot observe the numeric address of '{place}' during compiler execution

A conversion such as `ptr_as<usize>(p)` tries to expose a compiler address.
Ordering pointers into unrelated objects also fails. Compare supported logical
identities instead.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-representation

> cannot inspect the byte representation of '{type}' during compiler execution

A byte pointer reads the representation of a different object type. Reading
real `u8` or `c8` elements and using typed objects built in byte storage
follow their own rules. For equal-sized numeric representations, use
[`bit_as`](huc1-specification.md#583-bit-reinterpretation-and-field-offsets).

**Notes** [note-evaluation](#note-evaluation)

### err-eval-staged-position

> '{intrinsic}' has no value until the staged file is written

A compiler expression reaches `staged_line()` or `staged_file()`, for example
in an `if1` condition or an `@` argument. Use `source_line()` or
`source_file()` for the original position.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-overflow

> {operation} overflows '{type}' during compiler execution

Signed arithmetic exceeds the target type's range, for example adding
one to the maximum `i32`. This includes `/` and `%` when the quotient does
not fit, as in `-128i8 % -1i8`. Also report this at an executed
[floating-to-integer conversion](../huc0/huc0-specification.md#55-casts)
if the operand is nonfinite or its truncated value is out of range.
For example, `as<u8>(255.99)` yields 255 and `as<u8>(256.0)` fails.
Target-width unsigned arithmetic wraps and integer narrowing keeps
the low bits.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-zero-divisor

> zero divisor in integer '{operator}' during compiler execution

Integer division or remainder encounters a computed zero divisor. For a
divisor made only of literals see
[err-literal-division](../huc0/diagnostics.md#err-literal-division).

**Notes** [note-evaluation](#note-evaluation)

### err-eval-shift

> shift count {count} is invalid for a {width}-bit operand

The executed count is negative or at least the width of the left operand.
Check the computed count before shifting.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-null-call

> cannot call a null {kind} function value

An executed call has a null plain function value or a null virtual slot. Check
for null before dispatch.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-call-type

> call through '{actual}' is incompatible with '{original}'

A cast callback changes more than the allowed pointer types, for example the
argument count, result kind or calling convention. Point to the cast and the
call.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-call-depth

> entering '{callee}' would exceed 512 active HUC calls

Reject entry to call 513. Count calls active during preparation, execution and
cleanup. Intrinsics and automatic field cleanup frames do not add calls. Show
the initiating site and the shortened trace.

See [the recursive example](declarations-and-preparation.md) in section 6 for
the boundary between the two calls.

**Notes** [note-evaluation](#note-evaluation), [note-frames](#note-frames)

### err-eval-limit

> compiler {resource} limit of {limit} exceeded

A configured instruction, memory, generation or specialization budget is
exhausted. Identify the limit and innermost request. Repeated calls count even
with identical arguments.

**Notes** [note-evaluation](#note-evaluation),
[note-specialization](#note-specialization)

## Storage in the evaluator

Use the live object, actual offset, target size and permissions at the
operation. [note-evaluation](#note-evaluation) shows which calls ran.
Look for the earlier lifetime event that made this use invalid.

### err-eval-null

> cannot {operation} through a null pointer

An executed read, write, construction or destruction requires a real address.
A pointer comparison alone is valid.

**Notes** [note-evaluation](#note-evaluation)

### err-eval-dangling

> cannot {operation} through a pointer to expired storage

A saved pointer outlived its frame, temporary, compiler allocation, or another
storage owner. For example, dereferencing a returned `&n` after the call ends
triggers this error even if the static warning was off.

**Notes** [note-ended](../huc0/diagnostics.md#note-ended),
[note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-bounds

> {operation} at index {index} exceeds the bounds of {object}

An actual index violates the operation's range or pointer arithmetic leaves
the allocation, including its permitted end. For `T[4]`, `&a[4]` is valid and
reading through it fails. `&a[5]` fails at address formation. A matrix row has
its own bounds.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-slot-size

> '{type}' does not fit at offset {offset} in '{slot}'

The executed typed operation needs more bytes than remain. For `u8[12]`, a
`u64` store at offset 8 needs eight bytes with only four available.

**Notes** [note-capacity](../huc0/diagnostics.md#note-capacity),
[note-storage](../huc0/diagnostics.md#note-storage),
[note-evaluation](#note-evaluation)

### err-eval-alignment

> address at offset {offset} is misaligned for '{type}'

The evaluated address lacks the target alignment. For example, offset 4 into
eight-byte-aligned storage fails for a type requiring eight, even if it fits.

**Notes** [note-alignment](../huc0/diagnostics.md#note-alignment),
[note-storage](../huc0/diagnostics.md#note-storage),
[note-evaluation](#note-evaluation)

### err-eval-access

> cannot {operation} '{place}' through '{type}'

An executed access writes actually fixed storage, violates a pointer's access
type, or uses the wrong object type after a cast. A cast cannot make the
storage writable. The spelling owned by a name and the bytes returned
by `meta::expr` are immutable. Edit the independent string returned by
`name.str()` on an incoming name.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-unwritten

> read of unwritten '{place}'

An executed scalar read reaches unwritten bytes, for example after a flag was
set on `[noinit]` storage. An eligible representation transfer can carry
unwritten data without reading the scalar. An executed `bit_as` needs
every bit. For `bit_as<u32>(bytes)` on a partly written `u8[4]`, point
to the operand and identify the first unwritten element.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-eval-inactive

> cannot {operation} '{place}' because it has no live value

An operation needs a value in an empty slot, including a field moved out
through a pointer. A valid scalar store may start a lifetime. Raising an
active flag creates no value. This also covers a union member outside its
lifetime and an attempted store through an unbuilt HUC structure or array of
HUC structures inside a union. Report an unreadable element of a live member as
[err-eval-unwritten](#err-eval-unwritten) when it has no written value in the current lifetime.

**Notes** [note-moved](../huc0/diagnostics.md#note-moved),
[note-ended](../huc0/diagnostics.md#note-ended),
[note-evaluation](#note-evaluation)

### err-eval-empty-drop

> cannot destroy '{place}' because its slot is empty

An explicit or implicit cleanup reaches an object that was moved, ended or
never built. Use the actual slot on the executed path, including a manually
emptied local whose flag is still true.

In the [union owner](../huc0/huc0-specification.md#412-native-unions),
`value.data = value.data;` with `text` live leaves the tag set and
the union empty. Diagnose the executed `drop_at` in `Value.drop` and
point back to the store, even with warnings disabled.

The static check can lose track of an alias. If the evaluator executes
a second destruction through that alias, report both locations.
Direct moves from `self.buffer` cancel the field's cleanup.

```text
error [err-eval-empty-drop]
  cannot destroy '*slot' because its slot is empty
note [note-moved] '*slot' was moved here
note [note-evaluation] while evaluating 'renew()'
```

**Notes** [note-moved](../huc0/diagnostics.md#note-moved),
[note-ended](../huc0/diagnostics.md#note-ended),
[note-cleanup](../huc0/diagnostics.md#note-cleanup),
[note-active-flag](../huc0/diagnostics.md#note-active-flag),
[note-evaluation](#note-evaluation)

### err-eval-incomplete

> cannot {operation} '{object}' while '{part}' is unbuilt

A whole-object read, transfer, copy, handover or cleanup requires an object
that was never built or has been extracted. Unwritten scalar bytes alone do not
make a whole transfer invalid.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-moved](../huc0/diagnostics.md#note-moved),
[note-evaluation](#note-evaluation)

### err-eval-derived-object

> '{object}' no longer holds a whole '{type}' after rebuilding its base

A method, whole-value operation or cleanup uses the former virtual derived
object after `init_at` built only an exact base. Rebuilding an ordinary
extracted field does restore that field. See
[virtual bases](huc1-specification.md#compile-time-execution).

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-payload

> cannot relocate '{owner}' with a live non-relocatable '{type}' payload

An executed transfer would move a live address-dependent payload hidden in a
byte array or union. Keep the owner stable or remove the payload first.

**Notes** [note-declaration](../huc0/diagnostics.md#note-declaration),
[note-evaluation](#note-evaluation)

### err-eval-overlap

> '{operation}' uses overlapping source and destination slots

The actual slots in an Advanced assignment or `take` overlap. Two different
pointer expressions can reach the same object. An invalidated source instead
fails the corresponding lifetime check.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-handover

> pointer predates the handover of '{object}'

An executed access attempts to reach the handed-over object through its old
pointer, even when the address was reused. Obtain a pointer from the receiving
value.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-ended](../huc0/diagnostics.md#note-ended),
[note-evaluation](#note-evaluation)

### err-eval-result-access

> cannot {operation} the reserved result of '{callee}' through this path

An independent pointer accesses a relocatable non-scalar result during its
call, or any path accesses it between return and the end of cleanup. Comparing
addresses alone is valid.

**Notes** [note-result](../huc0/diagnostics.md#note-result),
[note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

### err-eval-result-empty

> '{callee}' has no live result at {boundary}

A marked local lacks a live value at return, or cleanup leaves an empty
non-relocatable result at call completion. Distinguish the two points in the
message.

**Notes** [note-ended](../huc0/diagnostics.md#note-ended),
[note-evaluation](#note-evaluation)

### err-eval-deallocate

> deallocation does not match the original allocation of '{type}'

The pointer, allocation identity, count or element type differs, or the block
was already released. Use the original pointer and count, including for a
zero-length allocation.

**Notes** [note-allocation](#note-allocation),
[note-ended](../huc0/diagnostics.md#note-ended),
[note-evaluation](#note-evaluation)

### err-eval-live-slot

> cannot deallocate storage while element {index} contains a live Advanced
> value

A compiler allocation still holds an Advanced value, possibly inside
a union or byte buffer. Transfer or destroy it before release.
Clearing its cleanup flag leaves it live. Basic lifetimes end when
the block is released.

**Notes** [note-allocation](#note-allocation),
[note-evaluation](#note-evaluation)

### err-eval-leak

> allocation of {count} elements of '{type}' is still live at {boundary}

At a top-level evaluation boundary a live block is unreachable from `let1`
storage, or a block survives final module cleanup. A reachable allocation may
outlive an individual compiler call. A view from `meta::expr` needs
no release. The `std::String` from `code.render()` owns its bytes.

**Notes** [note-allocation](#note-allocation),
[note-evaluation](#note-evaluation)

### err-eval-base-stride

> cannot step a '{base}*' through an array of '{derived}'

Indexing a base pointer assumes an array of exactly the base type. Index the
original derived array, then convert the address of that element.

**Notes** [note-source](../huc0/diagnostics.md#note-source),
[note-evaluation](#note-evaluation)

## Origins and evaluation notes

These notes accompany the relevant primary message. Repeated requests for the
same declaration can contribute different origins.

### note-specialization

> while preparing '{specialization}'

Identify the family and actual bindings at the request that selected this
body. For a queued body, show the request that first queued it and follow
its callers back to the original use. For `copy`, `drop` and virtual methods
start with the first use in the program that needed the structure's definition.

### note-insertion

> code inserted here by '{builder}'

Show the `#` or module action and the call that produced the fragment.
Preserve the generated buffer for the failing range.

### note-generated

> corresponding output is at {location}

Add the printed location when output exists. A compiler body has no
printed range.

### note-evaluation

> while evaluating '{call}'

Show the evaluation stack for an executed failure, starting with the failing
operation and working out to the request.

### note-frames

> {count} intervening frames omitted

In a shortened trace, put the skipped count between the five innermost and
five outermost frames. Preserve the initiating site.

### note-dependency

> '{request}' requires '{dependency}' here

Follow the requests that made completion depend on itself. Point to the field
or declaration that introduced each dependency.

### note-allocation

> storage allocated here for {count} elements of '{type}'

Show the allocation site for an invalid release, leaked allocation, or access
through an expired pointer.
