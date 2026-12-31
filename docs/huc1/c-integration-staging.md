# C Integration During Staging

Status: normative companion to the [HUC1 specification](huc1-specification.md).
The runtime boundary is defined by [HUC0 C integration](../huc0/c-integration.md).
This document adds only staging and printing rules.

## 1. Inputs and staging

A module's C blocks form one C unit, as in HUC0 (C integration section 2.1).
Embedded Clang parses that unit once, and HUC code sees only the C blocks above
it. C blocks are allowed only at module scope, never inside `if1`, `for1`,
or `while1`, or in generated code. So the whole unit is known before any HUC
code is prepared ([err-generated-c](diagnostics.md#err-generated-c)).
C blocks cannot depend on HUC compile-time values. Use C
preprocessing inside a block. The scanner balances raw C braces without
evaluating `#if`.

A written `c::` name sees C as C code at that position would. It needs a
declaration in a C block above it or in the module's imports, and a C structure
is complete only when its definition is above. This includes C type queries
evaluated during staging. A deferred body uses the C context of its own
definition, not of its call site, like its other outside names. None of
this changes the separate completion rules for HUC structures.

Ordinary and deferred bodies retain the C-name availability of their source
definition. Requesting a generic later cannot make a later C declaration visible
to that body. Written C names in a fragment use the insertion site's
availability. Module actions use the chosen before or after anchor.
A substituted C type keeps its supplied identity and completeness
context, even when the receiving code cannot spell its name. A name
literal such as `.old` supplies just a spelling for a C field.

**Completeness of a foreign type argument.** Apply the
[definition and completeness contexts](declarations-and-preparation.md#definition-and-completeness-contexts)
rule. A foreign type supplied to a generic carries the C context of the
request that supplies it: the module and its source position, including its
imported declarations. This view determines whether the type is complete;
it grants no new C names to the generic. Aliases preserve identity. A fresh
request through an ordinary source alias takes the view at that request,
not at the alias's declaration. An alias of a bound type parameter instead
preserves its supplied view, as does forwarding that parameter through
another generic. Keep each entry's view when indexing, forwarding or
substituting a list. The helper cannot supply a later C definition.

For [`offset_of<T>(.header.length)`](huc1-specification.md#field-offsets)
use Clang's recorded field offsets in that same view. A later C
definition cannot supply a field missing at the request. A written
C name uses its definition context. Keep the type and the dotted
path in an ordinary initializer, including a
[keyword field](../huc0/c-integration.md#36-tags-keywords-and-macro-defined-fields)
such as `offset_of<c::struct_Event>(.old)`. A count computed from
the offset still prints as a literal.

The same completeness context applies to size queries in a generic.

```huc
fn bytes<T: auto>() -> usize {
    let1 result: usize = size_of<T>();
    return result;
}

fn forwarded_bytes<T: auto>() -> usize {
    return bytes<T>(); // Keeps the caller-supplied view of T.
}

extern "C" { struct node; }
type Node = c::struct_node;

fn too_early() -> usize {
    return forwarded_bytes<Node>(); // Error: node is incomplete here.
}

extern "C" { struct node { int value; }; }

fn ready() -> usize {
    return forwarded_bytes<Node>(); // Valid: node is complete here.
}
```

The example's invalid function must be removed for the program to compile.
The same rule works when the generic is in another module with no declaration
of `node`. A written `size_of<c::struct_node>()` in its body is different:
that name and its completeness use the body's definition context. The request
does not supply them merely because it supplies some other type argument.

A pointer-only generic may accept an incomplete pointee. Check only facts
that the selected body needs. If a prepared body needs a complete foreign
type, every request must supply that fact, including requests that reuse the
body after another module prepared it with a complete view of the same type.
No request is upgraded from Clang's final AST. The emitted type and function
identities remain shared, and printing uses the foreign-type aliases of
section 4.

HUC1 imports HUC1 modules. Its `#` calls a builder or inserts code.
A caller block follows `:` and `$body` substitutes it in a fragment.
At both stages C macros apply only to C text. They cannot rewrite
a substituted token or any other HUC name.

**The supplied library.** The compiler owns the C unit of `std`.
Importing or re-exporting the module creates no C import edge. Keep
its C declarations, macros and header guards private. A user's
`#ifdef EOF` in a C block must behave the same with and without
`import std;`. A user include of `<stdio.h>` remains independent.

C-name availability depends on the module's own C blocks and imported contexts.
The existing cross-unit type-identity checks still consider loaded C units
(C integration section 4.3), so their inputs remain build settings for state
isolation. They grant no additional name visibility. A later package sees
only its own C blocks and those of its dependencies. Mark used C declarations
as foreign so future reflection can inspect them; that API is not yet designed.

C types belong to no HUC file, like built-in types. Only a family's own file
may specialize for a foreign type. Wrap it in a HUC structure to supply an
owned type for another family's specialization or to add methods.

## 2. Specializations

A specialization of another module's family, or its `impl` (HUC1 specification section 1.3),
is written in one module but printed in the family's module section in HUC0. Its
HUC names are printed in full, so they keep their meaning. Its `c::` names would
be looked up again in the family's module. So a specialization may use a `c::`
name only if it is available at its source use and denotes the same entity in
the family's C context for printing. Otherwise
[err-foreign-context](diagnostics.md#err-foreign-context) identifies
the name and its destination module.
There is no program-wide fallback in either context. A `static` function or
global cannot satisfy that rule across modules, because it belongs to one
module. Wrap the C name in a HUC function in your own file instead:

```huc
module app.main;
import library.reader;

extern "C" {
    static int next(void) { static int counter; return ++counter; }
}

pub struct Item { let id: i32; }

fn next_here() -> i32 { return c::next(); } // app's own next

specialize library.reader
fn read<><app::main::Item>() -> i32 {
    return app::main::next_here();
}
```

Inside a foreign specialization, unqualified names resolve in the family's
namespace, so the example writes its own names in full (declarations and
preparation section 7, and HUC1 specification section 1.3).

Writing `return c::next();` there is an error. The specialization is printed in
`library.reader`'s section, so app's `static` function would be named outside
the module that owns it.

A `static` C entity is never printed outside its own module. So it cannot
be an angle argument of another module's family when the resulting code
would name it there, outside its owning C context. The check is made where
the name is printed, not where it was passed
(HUC1 specification section 5.12.7). A compile-time helper that only
compares a `static` callback with null and returns a `bool` prints no name,
so it is accepted: the `bool` can cross the boundary, and the private C
name cannot. A C function as a function-valued angle argument follows the
same rule for `c::` names.

A native union used as a type argument keeps its HUC identity even
when an imported union has the same members. Apply the
[C signature restrictions](../huc0/c-integration.md#62-c-abi-functions)
after substitution, including for aliases and typed pointers.

## 3. Constants

C enumeration constants are compiler values in HUC1. Clang evaluates
them. They retain their integer mapping in compile-time control flow and in
integer switch cases. A [native enum](huc1-specification.md#581-closed-enums-and-switches)
keeps its own type and requires cases of that enum.

```huc
extern "C" {
    enum { FEATURE_LEVEL = 2, LIMIT = 4 };
}

if1 (c::FEATURE_LEVEL >= 2) {
    fn use_new_path() -> bool {
        return true;
    }
}
```

A foreign constant acts like an unsuffixed numeric literal (HUC0 specification section 5.2.1).
It takes its type from context, and its value must fit that type.
Without context, it has its C type, mapped to HUC. So `LIMIT`, whose C type is
`int`, can initialize a `usize` or give an array count:

```huc
let1 count: usize = c::LIMIT;
let mut buffer: c8[c::LIMIT];
```

HUC0 keeps the same rule, so generated HUC0 prints a constant by name in an
ordinary expression. An array count prints as a literal, because HUC1 resolves
counts to literals.

A macro is not a constant in this sense. C integration section 5.2 shows how a C block
publishes a macro's value as an enumeration constant.

C function calls, volatile accesses, and runtime C memory are not available
to the evaluator. This preserves the compile-time effect restrictions.

**C addresses in printed globals.** Preserve the C symbol and
the checked path for a field or element in static storage. A
[C thread-local address](../huc0/c-integration.md#42-foreign-places)
needs runtime evaluation even inside a constant-looking aggregate.
Apply this distinction in the original C context and on independent
lowering. Never substitute the address of compiler storage.

## 4. Printing and independent lowering

HUC1 copies each C block into HUC0 unchanged, preserving the block order within
each module's C unit. It emits these blocks in module sections before concrete
HUC declarations, including generated foreign-type aliases. HUC code keeps its
checked `c::` names. Earlier printed C declarations do not excuse an invalid
source use: HUC1 checks availability at the original definition or insertion
site before printing.

Expand every forwarded list before checking a [C call](../huc0/c-integration.md#51-direct-calls).
In `c::printf(args)` the first entry supplies the format. In
`c::printf(format, args)` the list can be empty. Check the leading
arguments against the declaration from Clang. Apply C restrictions
and default argument promotions to the arguments passed through
`...`. A HUC function with `args: Types` prints a fixed signature.

For a needed program definition of `std`, carry the corresponding
library C unit and record its inputs for standalone HUC0 lowering.
Keep it separate from user units. Do not replay its header guards in
an importer. A compiler-only use creates no runtime dependency.

**File and line.** The copied block stands in another file, at another line.
Without help, `enum { ID = __LINE__ };` would have one value at staging and
another at lowering. So HUC1 prints a `#line` directive inside the C block,
before the copied text.
It names the block's source file and the line where that text starts (C
integration section 2). The file name is the one that `source_file()` gives
for that file (HUC0 specification section 3.5). `__LINE__` and `__FILE__` then
have the same values at both stages, and a C diagnostic at lowering points at
the source. A header and a `#line` directive in the C text keep their C
meaning. Neither changes what HUC code reports (HUC1 specification section
5.10).

In this example, the source `app.main` imports `app.io`. The flattened text
erases that source import; its explicit C dependency record retains it:

```huc
module app.main;

module app.io;

extern "C" {
#line 4 "app/io.huc1"
    #include <stdio.h>
}

module app.main;

fn main() -> i32 {
    c::puts("Hello, world!");
    return 0;
}
```

There is no second description of C. The HUC0 compiler runs Clang on each C
unit, then looks up each `c::` name again, by name. No Clang pointer crosses
from HUC1 to HUC0. Types, layouts, qualifiers, and link names all come from
that lookup. Each use is checked like any other HUC0 code, so a mismatch is a
compile-time diagnostic, never a silent calling-convention error.

That second lookup can choose something else only when code is printed in a
different module's section from the one that resolved it. Two rules cover this:
a foreign specialization's written `c::` names (section 2), and foreign types
that reach a generic as arguments (below).

Functions follow the first rule. An external function is the same entity in two
modules only when it has the same link name and compatible types in both
(C integration section 3.1). The C name alone does not decide that: in a test, two units
declared `read_value` with the `__asm__` labels `read_a` and `read_b`, and
their calls went to different functions. So an external function that reaches
another module's section must be the same entity there, or it is a
compile-time error. A `static` one is never named in another module's code
(C integration section 3.3).

**Printing foreign types.** A generic's concrete function is printed in its
family's section, but a type argument can come from the caller's module:

```huc
module library.identity;

pub fn identity<T: auto>(value: T) -> T {
    return value;
}
```

Suppose `app.main` calls `identity` with a `c::Item*`, where `c::Item` is app's
typedef of an unnamed structure. The printed function cannot say `c::Item*`,
because in `library.identity`'s section that name could mean a different type,
or nothing. So the printer never relies on a second lookup for a foreign type.
When a foreign type would be printed in a section whose C context names it
differently, the printer declares a type alias in the original module's section
and prints that alias's full name. HUC0 keeps type aliases, so no new syntax is
needed:

```huc
module app.main;

type __c_item = c::Item; // generated; resolved in app.main's C context

module library.identity;

// The concrete identity for app's type; the printer chooses its name.
fn identity_1(value: app::main::__c_item*) -> app::main::__c_item* {
    return value;
}
```

Generated names are opaque, as all names the printer chooses are (HUC1 specification section
1.7.1). Where `c::name` means the same thing in both sections, the printer
writes it unchanged.

A reader of HUC0 therefore sees C text, not a short list of signatures. That is
the accepted cost of having only one description. A HUC0 author can write the
same form by hand.

HUC1 prints the concrete type of every inferred local. A C function-pointer
type that HUC0 can spell prints as `fn [callconv(c)] (...) -> R`, with no
`typedef` (HUC0 specification section 4.11.13). If a foreign type has
no usable HUC spelling, such as an unnamed nested record or a function
pointer that takes a structure by value, inference
fails with [err-foreign-spelling](diagnostics.md#err-foreign-spelling).
Add a C `typedef`. Parenthesized pointer types preserve
inner permissions: `mut T*` with `T = mut c8*` prints as `mut (mut c8*)*`.

## 5. Reproducibility and callbacks

Preserve each C block's module section and copy its text unchanged after the
block's `#line` directive (section 4). Write the explicit dependency
record described in C integration section 8, including original C imports and
source directories. Both stages use the same fixed time for `__DATE__`,
`__TIME__`, and `__TIMESTAMP__`. Lowering reparses C and validates the record.

Staging takes the program's optimization level as an input, because C code can
see it through `__OPTIMIZE__`. It records the level with the complete C
configuration. Lowering at level 1, 2, or 3 accepts a record made at any of
those levels. A change between level 0 and a higher level is an error: stage
again at the new level. Conflicting explicit C settings, changed hashes,
changed header resolution, and changed file tests are errors too, including
when a C constant was used only by compile-time control flow. No Clang pointer
or hidden compiler state crosses this boundary.

A generic function may carry `callconv(c)` (C integration section 6.2).
Check the [signature rules](../huc0/c-integration.md#62-c-abi-functions)
on each concrete specialization after substitution. Reject a native
enum even through a type alias or typed pointer. A function family used
as a C callback must name a
concrete specialization. `export` is an error on a generic family and on an
overloaded name, because each exported function needs one C name. The printer
keeps an exported function's declared name and prints both attributes; it may
choose the name of any other `callconv(c)` function as usual. Compile-time
execution may call a `callconv(c)` function like any HUC function. It may
also hold one that has a HUC body in a `fn [callconv(c)]` value and call
through it. A C function with no HUC body can be held, compared, and
printed, but not called in the compiler
(HUC1 specification section 5.12.4).

A wrapper such as `Owned<mut c::FILE*, c::fclose>` takes the C function as a
function-valued angle argument. Its code is printed in the section of the
module that declares `Owned`, so that module must declare the same `fclose`
(HUC1 specification section 5.12.7).

## 6. Validation and open questions

- Round-trip a foreign type through a generic whose module binds its C typedef
  name differently; the generated alias must preserve identity.
- Reject a foreign specialization whose C function has a different `__asm__`
  link name or incompatible type in the family's module. External linkage alone
  never proves identity.
- Reject static C names that would be printed outside their owning module.
- Reject C blocks selected by compile-time control flow or generated code.
- Accept an earlier C forward declaration with a later definition. Reject a
  deferred body's later-only C name even when requested after its declaration.
- A generic in a module with no C declaration accepts a complete foreign type
  from its caller. Its type queries and dependent field access use that view;
  a written `c::` name still uses the generic's definition context.
- Reject a completeness-requiring request before the C definition and accept
  it below, including through an earlier alias and nested generic forwarding.
  Pointer-only requests remain valid before the pointee completes.
- Reusing a body prepared with a complete foreign type must reject another
  request that supplies only an incomplete view of the same canonical type.
  A rejected or incomplete view never creates a second specialization.
- Check written C references at insertion and retain the supplied
  C view of substituted types, including when a fragment is reused.
  Hoisting a C block cannot make an invalid source use valid.
- Import `std` under an alias and call `#s::check(test);`. Lower the
  staged program independently. Check that `EOF`, the C declarations
  and an include guard of `<stdio.h>` stay private to the library.
- Preserve per-C-unit block order and recorded imports while placing C blocks
  before concrete declarations and generated aliases in the output.
- Test contextual enumeration constants, including array counts and values
  that do not fit their destination; counts print as literals.
- Test a C-header change affecting only a compile-time branch. A macro from
  an imported HUC1 module must work in the importer's C blocks without
  rewriting an identically named HUC variable at either stage.
- A C block's `__LINE__` and `__FILE__` must have the same values at both
  stages, including an enumeration constant set from `__LINE__` and used in
  compile-time control flow. A C diagnostic at lowering must name the source
  file.
- `__FILE__` in a C block must equal `source_file()` in the HUC code beside
  it, at both stages. A `#line` inside the block must change only the C
  values.
- Stage at level 0 and lower at level 2: an error. Stage at level 2 and lower
  at level 3: accepted, with the same C declarations.

Allowing generated C blocks or C blocks selected at compile time would need a
separate decision about when their names become visible and how their text
joins the C unit and dependency record. Reflection over C declarations is also
future work.
