# C Integration During Staging

Status: normative companion to the [HUC1 specification](huc1-specification.md).
The runtime boundary is defined by [HUC0 C integration](../huc0/c-integration.md).
This document adds only staging and printing rules.

## 1. Inputs and staging

Before preparing HUC code, find all C blocks and parse each module's C unit
with embedded Clang, in import order. C blocks are allowed only at module
scope, never inside `if1`, `for1`, or `while1`, or in generated text. They
cannot depend on HUC compile-time values; use C preprocessing inside a block.
The scanner balances raw C braces without evaluating `#if`.

HUC1 imports only core `.huc0` modules, never full HUC0. Its own `#` is code
insertion, not preprocessing. `stage` prints core HUC0, and `build` lowers it
without `--full`. Applying `--full` to generated core output can rewrite names
that staging already checked; the shared `.huc0` extension cannot detect this
misuse.

C blocks from the whole program count as build inputs to module-state isolation,
including the static-ownership exception. A later package sees only its own C
blocks and those of its dependencies. Mark used C declarations as foreign so
future reflection can inspect them; the reflection API is not yet designed.

C types belong to no HUC file, like built-in types. Only a family's own file
may specialize for a foreign type. Wrap it in a HUC structure to supply an
owned type for another family's specialization or to add methods.

## 2. Specializations

A specialization of another module's family, or its `impl` (HUC1 specification section 1.3),
is written in one module but printed in the family's module section in HUC0. Its
HUC names are printed in full, so they keep their meaning. Its `c::` names would
be looked up again in the family's module. So a specialization may use a `c::`
name only if it means the same thing in both modules; otherwise it is a
compile-time error. A `static` function or global never does, because it belongs
to one module. Wrap the C name in a HUC function in your own file instead:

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

A `static` C entity also cannot be passed as a generic argument to another
module's family: the resulting code would name it outside its owning C context.
The existing design for general function-valued generic arguments is still
unresolved; this restriction does not itself add that feature.

## 3. Constants

Enumeration constants are compiler values in HUC1. Clang evaluates them, and
they can be used in phase control:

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
to the evaluator. This preserves the ordinary compile-time effect restrictions.

## 4. Printing and independent lowering

HUC1 copies each C block into HUC0 unchanged, and HUC code keeps its `c::`
names. So HUC0 reads like the source. Flattened HUC0 keeps each block in its
module's section, and the blocks of one module form its C unit:

```huc
module app.main;

module app.io;

extern "C" {
    #include <stdio.h>
}

module app.main;

fn main() -> i32 {
    c::puts("Hello, world!");
    return 0;
}
```

There is no second description of C. The HUC0 translator runs Clang on each C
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

HUC1 prints the concrete type of every inferred local. If a foreign type has
no usable HUC spelling, such as an unnamed function-pointer type, inference
fails with a request to add a C `typedef`. Parenthesized pointer types preserve
inner permissions: `mut T*` with `T = mut c8*` prints as `mut (mut c8*)*`.

## 5. Reproducibility and callbacks

Copy C blocks unchanged into the output, preserving their module sections.
Write the explicit dependency record described in C integration section 8,
including original C imports and source directories. Both stages use the same
fixed time for `__DATE__`, `__TIME__`, and `__TIMESTAMP__`. Lowering reparses C
and validates the record. Changed hashes or header resolution are errors,
including when a C constant was used only by compile-time control flow.
No Clang pointer or hidden compiler state crosses this boundary.

A function family used as a C callback must name a concrete specialization.
The callback then follows the ordinary runtime entry-point rules. An illustrative
future `Owned<c::FILE*, c::fclose>` wrapper would need function-valued generic
arguments, which are not added by C integration. Concrete wrappers work today.

## 6. Validation and open questions

- Round-trip a foreign type through a generic whose module binds its C typedef
  name differently; the generated alias must preserve identity.
- Reject a foreign specialization whose C function has a different `__asm__`
  link name or incompatible type in the family's module. External linkage alone
  never proves identity.
- Reject static C names that would be printed outside their owning module.
- Reject C blocks selected by phase control or generated code.
- Test contextual enumeration constants, including array counts and values
  that do not fit their destination; counts print as literals.
- Test a C-header change affecting only a compile-time branch, and rejection
  of full HUC0 imports.

Allowing generated or phase-selected C blocks would need a separate decision
about when their names become visible and how their text joins the C unit and
dependency record. Reflection over C declarations is also future work.
