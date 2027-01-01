# C Integration

Status: normative companion to the
[language specification](huc0-specification.md). These rules apply to the
complete language design; release 0.1 may implement a documented subset. This
is not a pending proposal.

This document defines how HUC code uses C libraries and how C code calls HUC.
[Specification section 9](huc0-specification.md#9-foreign-interfaces) gives the
short form. The design builds on the LLVM-first backend of the
[implementation plan](../implementation-plan.md) and adds a Clang library
embedded in the HUC compiler. C++ interoperability is out of scope.

Clang preprocesses C blocks and the headers they include. C macros never
expand in the surrounding HUC code.

The guiding division is:

- **HUC implements HUC semantics.**
- **Clang implements C semantics.**
- **An explicit integration layer connects them.**

HUC never translates C function bodies, macros, or layouts into ordinary HUC
constructs. It asks Clang what the C code means and connects to the result.

The document has three parts:

- Sections 2 to 6 are the language rules: C blocks, C names, types, calls, and
  ownership.
- Sections 7 to 9 describe how the compiler implements them: the pipeline, the
  dependency record, and linking.
- Section 10 is the validation plan, and section 11 lists open questions.

Key terms:

- **C block**: an `extern "C"` block whose body is C text.
- **C unit**: the C translation unit formed by one module's C blocks, in source
  order.
- **C context**: what a module's HUC code can name through `c::` at some point.
  It is the C declarations in the module's C blocks above that point, plus the
  C declarations of the module's imports.
- **Foreign name**: a C function, type, global, or enumeration constant that
  HUC code reaches through `c::`. A macro is not a foreign name.
- **Integration layer**: the compiler component that turns uses of foreign
  names into LLVM IR, relying on Clang for C types, layouts, link names,
  calling conventions, and C code.
- **Direct call**: a call from HUC-generated IR to a C function, lowered using
  Clang's description of the C calling convention for that signature.
- **Helper**: a small C function written by hand in a C block, for a C
  construct that HUC cannot use directly, such as a function-like macro.
- **Dependency record**: everything outside the HUC0 file that can change the
  meaning of a C unit.

## 1. Principles

1. C is described once, in C blocks. Embedded Clang parses and compiles it;
   HUC syntax never repeats a C declaration.
2. HUC0 source and its explicit dependency record are enough to compile it,
   as long as the recorded inputs remain available and match (section 8).
3. HUC calls C functions directly. C constructs that HUC cannot use directly
   go through hand-written helpers.
4. Only C-representable values cross the boundary by value: C-compatible
   scalars, pointers, and C types. HUC ownership never crosses implicitly.
5. The [HUC0 calling convention](abi.md#3-huc0-calling-convention)
   can change between releases. Foreign calls and functions marked
   `callconv(c)` follow the target's C calling convention.
6. Correctness never depends on inlining.
7. C names use `c::`, resolved in the current module's C context. External
   linkage does not make a declaration visible in another module.
8. A macro is not a C entity, so HUC code cannot read one through `c::`.
9. HUC code sees C as C code at the same position would. A later C block never
   changes the meaning of the HUC code above it.

## 2. C blocks

HUC has one form for foreign declarations: a block. Its body is C text:

```huc
module hello;

extern "C" {
    #include <stdio.h>
}

fn main() -> i32 {
    c::puts("Hello, world!");
    return 0;
}
```

A C block has no name. HUC code below the block reaches its declarations
through `c::`, and so does a module that imports this one (section 2.2). A
single foreign function is simply a block with one declaration. Two kinds of C
name are limited:

- A `static` function or global can be named only in its own module
  (section 3.3).
- A macro is not a C entity and cannot be named through `c::` (section 5.2).

A C block may contain:

- `#include` directives and preprocessor definitions;
- C declarations;
- small C helper definitions, for C constructs that HUC cannot use directly
  (section 5.3).

**No import directives.** A C block may not contain `#import` or
`#pragma clang module import`. Only `#include` brings in other C text, and only
HUC's own `import` brings in modules.

- Clang accepts both forms, so HUC rejects them itself, during preprocessing.
  Afterward they are gone: in a test, preprocessing replaced an `#import` with
  the header's text, and the output no longer showed the directive.
- The preprocessor still knows each directive's spelling and where it was
  written. So HUC rejects the ones written in the HUC file itself.
- Inside headers, `#import` is allowed, but loading a module is not
  (section 2.2).
- In a test, none of 113 system headers used these forms. Some use
  `#include_next`, which must keep working.

**Strict C23.** All C blocks use strict C23 (`-std=c23`). In C23, `bool` and
`true` are keywords, so `<stdbool.h>` defines no macros for them. Strict mode
also does not define `linux` or `unix`. It does hide POSIX names such as
`fileno`, until a C block defines `_GNU_SOURCE` or `_POSIX_C_SOURCE` above the
header.

One exception follows the platform. Where Clang's own driver turns on vendor
extensions for a target by default, HUC turns them on too. On Windows with
Microsoft's headers, these are the Microsoft extensions, which those headers
are written for.

**Module scope only.** A C block appears only at module scope. Put `#if`
inside the block to select C code, not around the block.

```huc
extern "C" {
    #if defined(__linux__)
    #include <sys/epoll.h>
    #endif
}
```

**Where a block ends.** Before preprocessing, the compiler scans raw C tokens
to find the closing brace. It skips C comments, strings, and character
constants, and counts braces without evaluating `#if`. Braces must balance
across all raw branches. This valid C must therefore go in a header:

```c
#ifdef A
struct s {
#else
struct t {
#endif
    int x;
};
```

**Quoted includes.** A quoted `#include` resolves relative to the source file
that contains the block. Flattened HUC0 merges modules from different folders,
so the dependency record keeps each module's directory (section 8).

**File and line.** In a C block, `__FILE__` and `__LINE__` give the HUC0 source
file and the line in that file. The file's name is the one that `source_file()`
gives (HUC0 specification section 3.5), so C code and the HUC code beside it
name the file alike. C diagnostics use the same positions. A `#line` directive
in the block changes them, as in C, and an included header has its own. Neither
changes what the HUC code below the block reports. Flattened HUC0 holds blocks
that were copied from other files. Its producer writes a `#line` directive
inside each such block, just before the copied C text, to preserve those
values.

### 2.1 C blocks are read in order

A module is read from top to bottom, and HUC code sees only the C blocks above
it. The compiler may parse a module's whole C unit at once (section 7.1). Even
so, a later block never changes the meaning of the HUC code above it.

- All C blocks of a module form one C translation unit, in source order. Each
  block continues the blocks above it.
- Each block holds whole declarations. A declaration or a preprocessor
  conditional that starts in one block and ends in another is an error.
- The unit starts from the C declarations and macros of the module's imports
  (section 2.2). Import cycles are errors.
- A macro defined in one block reaches the later blocks of that module. It
  reaches other modules only through imports.

**HUC code sees C as C code at that position would.** A `c::` name can be used
only when a C block above the use, or an import, declares it. HUC code then
sees the entity as C knows it at that point:

| C entity | What HUC code at that point can do |
|---|---|
| A function or global declared above | Use it. Its definition may come in a later block, or from a library. |
| A structure or union whose definition is above | Everything: `size_of`, fields, and values. |
| A structure or union that is only declared above | What an incomplete type allows, such as a pointer to it. A later definition does not help the code above it. |
| A name declared only in a later block | Nothing. The name is not declared yet. |

```huc
module app.main;

extern "C" {
    int read_value(void);
    struct node;
}

fn read() -> i32 {
    return c::read_value(); // Valid: declared above, defined below.
}

fn early_size() -> usize {
    return size_of<c::struct_node>(); // Error: node is not complete here.
}

fn early_call() -> i32 {
    return c::late(); // Error: late is not declared yet.
}

extern "C" {
    struct node { int value; };
    int read_value(void) { return 7; }
    int late(void);
}

fn later_size() -> usize {
    return size_of<c::struct_node>(); // Valid: the definition is above.
}
```

Both C records and [HUC structures](huc0-specification.md#462-incomplete-and-complete-types)
must be complete at a layout query. A method defined in the HUC structure and a
field default may measure their own structure, because both are checked just
after the closing brace.

More details:

- **Headers.** A header's declarations become available below the block that
  includes the header.
- **Removed text.** C declarations excluded by `#if` do not become visible.
- **Imports.** Imports come before a module's body. So imported C declarations
  are available from its start, as complete as the imported module left them.
- **No other modules.** There is no lookup through unrelated modules. A module
  that uses `c::puts` must include `<stdio.h>` in a C block above the use, or
  get it from an import. Another module that includes it does not count,
  whichever module the compiler reads first.
- **Aliases.** A type alias names a type. It does not fix whether that type is
  complete. An alias written above a structure's definition can be used for
  field access below it, as a C `typedef` can. Each operation that needs a
  complete type asks at its own position.
- **Diagnostics.** An error should point to the later declaration or
  definition when there is one. Otherwise it should suggest an include or an
  import.
- **The whole unit, at the end.** When a module ends, its C unit is complete,
  and C's end-of-unit rules apply. For example, a tentative definition such as
  `int count;` becomes a definition. Importers receive that whole unit
  (section 2.2), and it is compiled as one translation unit (section 7.2). None
  of this changes the HUC code above.

Declarations that HUC code never uses need not be lowered into HUC, though
Clang still preprocesses and parses them. An unsupported C construct is
diagnosed only when HUC code uses it. So a large header never fails merely
because one unused declaration in it is unsupported.

### 2.2 Imports: modules act as header units

Inside C blocks, a HUC module follows the rules of a C++20 header unit:

- Importing a module brings its macros and C declarations into your C blocks.
- Your macros do not reach the module you import.
- Redefining an imported macro differently is an error, unless you `#undef` it
  first.
- If two imports define a macro differently, using that macro is an error.
  Macros are not declarations, so unlike section 3.2, this waits until the
  macro is used.
- `pub import` passes on C declarations as well as macros, and a private
  import passes on neither, as with other HUC names (HUC0 specification section
  2.1). C++ header units have no private imports, so this is HUC's own rule.

Macros and declarations travel together, because include guards are macros.
After `import std.c;`, your own `#include <stdio.h>` is skipped by its guard,
and your C block still sees `FILE`.

So a feature macro must be set early. `#define _GNU_SOURCE` after an import has
no effect on headers that the import already included. The result is an
undeclared name, not wrong code. Set the macro in the module that first
includes the header, or in the build settings.

**Definitions stay with their module.** An import brings declarations, not a
second copy of the code. A function or global with external linkage that a
module's C unit defines is emitted once, with that unit. A tentative
definition, such as `int count;`, counts as a definition here. An importer only
declares these names, so its C code and its HUC code use the one object. This
is HUC's own rule: a C++ header unit has no object code of its own. A `static`
function or global is different, because each module that uses it has its own
copy (section 3.3).

`inline` does not remove this ownership rule. In C23, an `extern inline`
definition can provide an external definition, as can an inline function
with another declaration that requires external emission. Such a definition
stays with its owner. A non-defining inline body may be available in importers
for optimization, but does not provide another external symbol. A call that
is not inlined still needs the external definition required by C. Internal
`static inline` functions keep the per-unit rule of section 3.3.

Clang's module files already do this for plain C. In a test, they carried macros
and types, kept the importer's macros out, and still emitted inline function
bodies. Importing 12 headers took about 4 ms on top of starting Clang, against
about 17 ms to parse them. Clang reports the two macro conflicts above as
warnings, and HUC treats them as errors.

HUC loads only the module files it builds itself. So it runs Clang with
implicit module loading turned off, using `-fno-implicit-modules` and
`-fno-implicit-module-maps`. In a test with it on, a plain `#include <stddef.h>`
silently loaded Clang's own `_Builtin_stddef` module from a cache, an input that
the dependency record would not list.

A header that tries to load a module is a compile-time error. In a test, Clang
reported one itself, saying that the module was not found. But Clang would load
one of HUC's own module files, so HUC also checks where each module import was
written, as it does for C blocks (section 2).

## 3. C names in HUC

### 3.1 The module's `c::` context

There is no `module::c::name`. Each module uses the same spelling, `c::`, for
its own C context: the declarations of its C blocks and of its imports.

- C blocks take no `pub`. Imports and re-exports decide which other modules
  receive their declarations.
- A `static` function or global stays with its module (section 3.3).
- `c` is reserved as a namespace name, so `import app.c;` needs another alias.

Lookup uses the declarations above the use and the imported ones, as C knows
them at that point (section 2.1). There is no program-wide fallback. External
linkage connects declarations when the program is linked; it does not declare a
name in every module.

**When two declarations are one entity.** This is a separate question from
whether a name is available. Declarations from different C units count as one
entity only under these rules:

- **Types:** all complete definitions must be compatible under C's rule for
  types in different translation units, and have the same layout from Clang. A
  declaration with no body joins that entity only if all those complete
  definitions agree. It never bridges two incompatible definitions. The check
  of section 4.3 applies even when one of the units gives this module no name.
- **External functions and globals:** the resolved link names and the C types
  must agree.
- **Enumeration constants:** the value and the C type must agree.
- **`static` functions and globals:** a declaration matches only itself, and
  only its own module's HUC code can name it.

A disagreement inside one module's C context is an error under section 3.2. A C
unit outside that context gives the module no names, and it does not complete
the module's incomplete types. The linked program must still follow C's rules
across units (section 3.5).

Comparing text would be wrong in both directions. On x86-64 Linux,
`_FILE_OFFSET_BITS=64` changes the text of `struct stat` while its size stays
144 bytes, and identical text can give different layouts under `#pragma pack`.
Clang has a public check for structural equivalence
(`StructuralEquivalenceContext`), and the layout check comes on top of it.

A name that clashes is resolved by giving it a unique name in a C block, which
still sees its own definitions:

```huc
extern "C" {
    #include "library_a.h" // defines struct node

    typedef struct node a_node;
}
```

A module that imports this declaration can then use `c::a_node` (section 4.3).
A conflicting function is renamed with a helper (section 5.3), or wrapped in
a HUC function.

### 3.2 One meaning per name in a module's scope

A module's C context must not hold two different C declarations of one name.
This covers `static` functions and globals, enumeration constants, types, and
external functions and globals. It is a compile-time error even if nothing uses
the name, as in one C file:

- Declaring one that an import already brings is a redefinition error.
- Importing two modules that bring different ones is an error at the import
  that brings the second.

A module brings its own C declarations and those it passes on through
`pub import` (section 2.2). So if `W1` re-exports `X`, `W2` re-exports `Y`, and
`X` and `Y` define `struct node` differently, a module that imports both `W1`
and `W2` gets the error at its import of `W2`.

Two declarations are not different when they are one entity under section 3.1.
So these do not clash:

- the same declaration reaching a module through two imports, such as one
  header included by both with the same macro settings;
- matching declarations, such as two compatible declarations of one external
  function.

HUC compares definitions after preprocessing, not header names. The same header
under different macro settings can give different definitions, and those clash.
In a test, Clang accepted one header imported through two modules with the same
settings, and rejected it with different settings once the name was used. A
`static` function or global matches only itself: two separate definitions always
clash, even with the same text, so `static` names must be unique.

So two modules that each include `<stdlib.h>` or `<netinet/in.h>` can still be
imported together, even though those headers bring six `static` helpers such as
`__bswap_16`. In a test, that compiled cleanly.

This is stricter than C++20 header units and Clang's module files, which report
two different imported definitions only when the name is used, so HUC checks
its imports itself. In a test, Clang reported the redefinition at once, but the
clash between two imports only when the name was used.

### 3.3 `static` functions and globals

A `static` C function or global belongs to the module whose own C blocks contain
it, much like a HUC declaration without `pub`. HUC code can name it only in that
module. Naming one that arrives through an import is an error. The error comes
where HUC code names it, not at the import: importing a module that includes
`<stdlib.h>` brings six `static` helpers such as `__bswap_16`, and that import
must stay possible.

A module's HUC code and C code share that module's copy, so `c::next()` uses the
same counter as the module's C blocks. As in C, each module that uses a `static`
function has its own copy. In a test, a `static` function with a counter kept a
separate count per file under plain `#include`, a C++20 header unit, and Clang's
module files.

**A used `static` function needs its definition.** C requires a `static`
function that is used to be defined in the same translation unit. HUC applies
this whether C code or HUC code uses the function. The definition may come in a
later block. If the module's C unit ends without one, that is a compile-time
error, reported at the use. Otherwise the call would be left to the linker. In
a test, Clang emitted an ordinary external declaration for such a function,
and that can bind to an unrelated function of the same name in another object
file. Clang itself only warns, and only when C code is the user.

If an import already brought the header, the module's own `#include` of it is
skipped by its guard, so the `static` function belongs to the imported module,
not to this one. So adding an import can turn a working `c::next()` into an
error. The diagnostic should name the module that supplied the function, and
suggest the two fixes below.

C code is not affected. A module's C blocks can still use the `static` helpers
their headers bring, including ones that arrive through an import, as C does.
For example, `htons` expands to `__bswap_16` at `-O2`.

The two fixes differ in which copy they use. To share the owner's copy, wrap the
function in a `pub` HUC function in the module that owns it:

```huc
module library.counter;

extern "C" {
    #include "next.h"
}

// All callers share this module's copy.
pub fn next() -> i32 {
    return c::next();
}
```

To use a copy of your own, call the function from C code in your own C block.
That C code may use the imported `static` function, and as in C it gets this
module's copy:

```huc
module app.main;
import library.counter; // also brings next.h's static next()

extern "C" {
    // An external C function, so app.main's HUC code can name it.
    int app_next(void) { return next(); }
}

fn main() -> i32 {
    let shared: i32 = counter::next(); // library.counter's copy
    let own: i32 = c::app_next();      // app.main's copy
    return shared + own;
}
```

C++ has the same rule for named modules: naming a `static` entity of another
translation unit is ill-formed (C++ standard, [basic.link] paragraph 18). C++
header units are exempt, so HUC is stricter than C++ here.

### 3.4 HUC wrappers preserve C context

A HUC function resolves C names in its own module, not its caller's. A public
HUC wrapper therefore lets callers use the owner's static C helper without
naming that helper themselves. Section 3.3 shows how this differs from a local
C wrapper, which uses the caller's C-unit copy.

### 3.5 C's own rules still apply

HUC checks declaration availability at each `c::` use and checks conflicting
imports under section 3.2. Separately, every C unit and the linked program
stay subject to C's rules. C allows the same
`struct` tag or `static` name in several files. It does not allow incompatible
declarations of one external function, even if HUC never names that function. In
a test, such declarations compiled and linked with no warning, which is
undefined behavior in C that happened to work. Two external definitions of one
function fail at link time. HUC does not promise that such a program is valid.

### 3.6 Tags, keywords, and macro-defined fields

C keeps structure, union, and enumeration tags apart from ordinary names, so
`struct stat` and the function `stat` can both exist. HUC writes constructors
as `Point(1, 2)`, so `c::stat(...)` must mean one thing:

- `c::stat` is the ordinary C name: a function, global, typedef, or enumeration
  constant.
- `c::struct_stat` is C's `struct stat`. `c::union_name` and `c::enum_name` work
  the same way. An ordinary C name with the same spelling is a compile-time
  error when HUC code uses it.

A C name can match a HUC keyword, such as `self`, `copy`, or `drop`. After `::`,
`.`, or `->`, the parser reads a keyword as a name.

The same rule applies to the
[field path in `offset_of`](huc0-specification.md#674-target-layout-queries).
Both field names in this C record are HUC keywords.

```huc
extern "C" {
    struct Event { int old; int drop; };
}

let old_offset: usize = offset_of<c::struct_Event>(.old);
let drop_offset: usize = offset_of<c::struct_Event>(.drop);

fn equal_fields(event: c::struct_Event*) -> bool {
    return event->old == event->drop;
}
```

Use Clang's recorded offset at each step through a complete C
structure or union. A packed field can have a byte offset even if
`&` is forbidden. Reject a bit-field even on a byte boundary.

A field name that a macro defines is not a field. On glibc, `sa_handler` and
`st_atime` are macros, so `action.sa_handler` finds no field. Use the real
path, such as `action.__sigaction_handler.sa_handler`, or a helper
(section 5.3). The diagnostic should name the macro.

### 3.7 C constants

Clang evaluates enumeration constants. In HUC expressions, a foreign constant
acts like an unsuffixed numeric literal (HUC0 specification section 5.2.1): it
takes its type from context and must fit. Without context it has its C type,
mapped to HUC. Together with integer literals it forms one exact number, as in
`c::LIMIT * 2 - 1`.

```huc
extern "C" { enum { LIMIT = 4 }; }
let count: usize = c::LIMIT;
```

Array counts and integer attributes require literal tokens, so `c::LIMIT`
cannot be written in those positions. Ordinary expressions may keep the
enumeration name.
Section 5.2 explains how to publish a macro value as an enumeration constant.

## 4. How C declarations appear in HUC

| C construct | HUC view | Lowering |
|---|---|---|
| External function | Foreign function | Direct call using Clang's lowering of the signature |
| `static inline` function | Foreign function | Clang emits the body because HUC code uses it; direct call; only the module that owns it can name it (sections 3.3 and 7.2) |
| Non-returning function | Foreign function returning `never` | Direct call with no normal successor (HUC0 specification section 9) |
| Variadic function | Foreign variadic function | Direct call with C's default argument promotions (section 5.1) |
| Enumeration constant | Foreign constant | Evaluated by Clang; acts like an unsuffixed numeric literal (section 3.7) |
| Macro | No C entity | Publish its value or write a C helper (sections 5.2 and 5.3) |
| Structure | Foreign Basic type | Layout from Clang; fields accessible by name |
| Bit-field | Foreign field | HUC's `bits` lowering with Clang's layout. Reject `&` and `offset_of` on a bit-field (section 4.4) |
| C union | Foreign Basic type | Access follows C member and representation rules. Clang supplies the offsets |
| Enumeration type | Alias of an integer type | The integer type Clang chose for it |
| Incomplete type | Opaque foreign type | Usable only behind pointers |
| Global variable | Foreign place | Accessed through its address; `volatile` is kept by name (section 4.2) |
| Function-pointer type | The HUC type `fn [callconv(c)] (...) -> R` when its signature is in the set of section 6.2; otherwise a foreign function-pointer type | Can be stored, passed, compared, and called (section 6.3) |

HUC never recomputes a C layout. Sizes, alignments, field offsets, and
bit-field positions always come from Clang.
If an extension gives a defined record size zero, HUC can pass a
pointer to it. A use requiring an object layout, such as `size_of`,
gets [err-c-type](diagnostics.md#err-c-type).

### 4.1 Type mapping rules

An imported C enum maps to an integer. Its C enumeration constants
can supply case values for integer and `c8` selectors when they fit
(HUC0 specification section 7.3.1). A
[native closed enum](huc0-specification.md#411-closed-enums) is a
distinct type. Its cases require enumerators of that type.

- C integer types map to HUC's exact-width types for the target. For example,
  `int` becomes `i32`; `long` becomes `i64` on LP64 targets and `i32` on
  Windows; `size_t` becomes `usize`; and `char` becomes `c8`.
- `usize` is an alias (HUC0 specification section 4.8). With 64-bit pointers a
  `size_t*` parameter takes a `mut usize*` and a `mut u64*`, which are one type.
- `c8` has the size and signedness of the target's C `char`, which is signed
  on x86-64 Linux and unsigned on arm64 Linux.
- A pointer to `const T` becomes `T*`. A pointer to non-`const T` becomes
  `mut T*`.
- `volatile` disappears from pointer types. `volatile T*` becomes `mut T*`, and
  `const volatile T*` becomes `T*`. No conversion is involved (section 4.2).
- `void*` becomes `mut u8*`, and `const void*` becomes `u8*`. HUC0 specification
  section 5.3 lets `u8*` view any object. Other pointers convert explicitly with
  `ptr_as`.
- A string literal converts to `c8*`. It is read-only, and it always has a zero
  byte after its last byte, so it is a valid C string. Adjacent literals
  concatenate first. To pass a literal to a C function that declares `char*`
  but does not write through it, use `ptr_as<mut c8*>`.
- A fixed C array field maps recursively to `T[N]`. C's `float m[3][4]` becomes
  HUC `f32[4][3]`: both have three rows of four, indexed `[row][column]`.
  Translate the nested type, not the printed suffix order. Clang still owns the
  enclosing foreign record's layout.
- C can leave out the length of an array, as in `extern char image_end[];` or
  in a last field `char data[];`. Its elements have ordinary addresses, so
  `&c::image_end[16]` is a constant address. The start of the array is still
  a bound. From `&c::image_end[2]`, an offset of −2 reaches the first byte
  and −3 goes too far. For a flexible member the bound is the start of
  that member, even when other fields precede it.
- A flexible member ends where its containing object ends. Extra storage
  can follow a structure that ends in such a member. The structure can also
  be the last field of another C or HUC structure, or a member of a union.
  A HUC variable and each element of an array have exactly the size of
  their type. A field after a base closes the base's flexible member,
  even if the derived structure has a flexible member of its own.
  Neither a following field nor a following element supplies extra
  space. For a structure in a byte buffer, count the complete
  elements that fit between the member and the buffer end.
- Arrays do not decay in HUC. Pass `&a[0]` to a C element-pointer parameter,
  or `&a` to a matching pointer-to-array parameter. A C array parameter is
  imported after C's adjustment to pointer type. C functions cannot pass or
  return arrays by value; records containing them are allowed.
- C types are Basic in HUC. They have no `drop`, and copying one is a bitwise
  copy, exactly as in C. They are never `[norelocate]`; when a foreign object
  must stay at one address, such as a `pthread_mutex_t`, keep it in a HUC
  structure marked `[norelocate]`.

**Union storage.** A [native union](huc0-specification.md#412-native-unions)
has unmanaged members and defaults to empty. An imported C union
retains C's [initialization](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3220.pdf#page=151)
and [member access](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3220.pdf#page=89)
rules. Interpreting a different member can encounter a non-value
representation. C also permits inspection of a
[common initial sequence](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3220.pdf#page=90)
in specified cases. Neither exception permits reading an inactive
native member. Define a constant table needing initially selected
C union members in a C block.

Two kinds of type need a rule, because HUC must be able to write every type
down.

**A writable pointer inside a pointer.** A type's `mut` applies to the pointee
of its last `*` (HUC0 specification section 4.7.1). A pointer to a pointer
raises two questions, and one `mut` cannot answer both, so HUC adds parentheses:

| C | Can you change the inner pointer? | Can you change the text? | HUC |
|---|---|---|---|
| `const char* const*` | No | No | `c8**` |
| `const char**` | Yes | No | `mut c8**` |
| `char* const*` | No | Yes | `(mut c8*)*` |
| `char**` | Yes | Yes | `mut (mut c8*)*` |

```huc
let mut end: mut c8* = null;
let slot: mut (mut c8*)* = &end;
let value: i64 = c::strtol(text, slot, 10);
```

Read it from the inside out: `(mut c8*)` is a pointer to writable `c8`, and the
outer `mut ...*` is a writable pointer to that. A type alias can also name
the inner pointer.

**C types with no name.** HUC has no syntax for an unnamed nested record, or
for a C function pointer whose signature is outside the set of section 6.2,
so code cannot write such a type down. A `typedef`
in the C block gives it a name. Clang supplies the real type:

```huc
extern "C" {
    #include <signal.h>

    typedef void (*handler_fn)(int);
    enum { my_sigint = SIGINT };
}

fn [callconv(c)] on_interrupt(signal: i32) -> void { }

let previous: c::handler_fn = c::signal(c::my_sigint, on_interrupt);
let same: fn [callconv(c)] (i32) -> void = previous; // one type, two spellings
```

`handler_fn` has a signature in the set, so it is the HUC type
`fn [callconv(c)] (i32) -> void` (HUC0 specification section 4.11.13), and
the typedef is not needed only to declare the local. For a type that HUC
cannot spell, use an existing typedef when one is available, or add one in
the C block; HUC0 has no inferred local type.

### 4.2 Foreign places

The integration layer keeps the C type, qualifiers, and alignment behind each
foreign name. Mapping to a HUC type must not lose anything that a correct access
by name needs.

A C `const` global or field is a fixed place. It cannot be assigned, and `&`
gives `T*`.

**Volatile.** HUC has no `volatile` type. Volatile is something an access does,
not something a type has, as in LLVM and Rust:

- Reading or writing a `volatile` global or field by name is a volatile access,
  even through a plain pointer, as in `regs->ctrl = 1`. The exception is a
  `volatile` bit-field (section 4.4).
- `&` on a `volatile` place is allowed. It gives an ordinary pointer, with no
  cast.
- An access through an ordinary pointer is not volatile, so the optimizer can
  remove it. In a test with Clang at `-O2`, `*p = 1; *p = 2;` lost its first
  store, and `while (*p == 0) { }` was deleted.
- `volatile_load(p)` and `volatile_store(p, value)` are volatile accesses
  through any pointer. They are compiler-known intrinsics, like `init_at`,
  and they infer `T` from the pointer. They take scalars at first.

```huc
let p: mut u32* = &c::status;
volatile_store(p, 1);
while (volatile_load(p) == 0) { }
```

The cost is that the programmer must remember to use them, because plain `*p`
stays legal.

**Properties that cannot go through a pointer.** Read and write a C
variable with the alignment Clang gives its visible declaration. If that
is less than its type requires, use it by name, as for a packed field
(HUC0 specification section 4.9.5). Taking its address gives
[err-packed-field](diagnostics.md#err-packed-field). The rule also covers elements
of an under-aligned array. A bit-field has no address (section 4.4).
A C pointer to under-aligned data has no HUC type. Use a helper
(section 5.3). `_Atomic` types are also unsupported at first.

**Addresses in global initializers.** Use the
[constant address rules](huc0-specification.md#223-constant-initializers)
for a visible C object with static storage duration, including its
fields and array elements. Use the recorded layout at the
point of use. Bit-fields and under-aligned places still have no
usable address.

An imported C thread-local object has a different instance on each
thread. Its address, including the address of any part,
requires runtime evaluation. An ordinary global initialized from it
captures the startup thread's address once. Later reads of that
pointer must preserve its value. The lifetime of the thread that
owns the instance and the C rules for indirect access still apply.

```huc
extern "C" { _Thread_local int count; }

let saved: mut i32* = &c::count;    // requires startup and main
```

**Weak symbols.** C can declare a function or an object weak, with
`__attribute__((weak))` or `#pragma weak`. The program then links even if
no file defines the symbol, and the address is null. HUC keeps the
declaration weak. Calling an absent function or reading an absent object
is undefined behavior, so test the address first.

```huc
extern "C" {
    __attribute__((weak)) int on_event(int code);
    extern int trace_level __attribute__((weak));
}

fn notify(code: i32) -> i32 {
    return c::on_event != null ? c::on_event(code) : 0;
}
fn level() -> i32 {
    return &c::trace_level != null ? c::trace_level : 0;
}
```

- Only the linker knows whether the symbol exists. The address can be
  constant data in a global, but testing it for null
  [requires startup](huc0-specification.md#223-constant-initializers).
- A weak definition in a C block always has an address. Another object file
  can replace it.
- Linkage applies to the whole C unit. A later `#pragma weak` in that
  unit covers earlier references too. Across units, one strong
  declaration of the same link name makes a used symbol required.
- Test the symbol's own address. Adding an offset to a missing symbol
  can give a nonzero number.
- A target that cannot represent a missing symbol with a null address
  rejects the use. On x86-64 Linux this includes a weak thread-local
  object without a definition. A weak thread-local definition works.

The C `weakref` attribute gives another symbol a private name. HUC
diagnoses direct use of that alias with
[err-unsupported](diagnostics.md#err-unsupported). Use it inside a C
helper or declare the target itself weak.

### 4.3 Type identity

Three ideas are kept apart:

- **Declaration identity:** which C declaration a type came from.
- **Compatibility:** whether declarations from different C units count as one
  type. They do when all their complete definitions agree under C's rule and
  have the same layout (section 3.1).
- **Lookup name:** which declaration a particular `c::name` selects
  (section 3.1).

So a name is not a type. A typedef gives another name to an existing type; it
does not make a new one. If two C units define incompatible `struct node` types,
they stay two types. `typedef struct node a_node;` in one unit and
`typedef struct node b_node;` in the other give `c::a_node` and `c::b_node`.
`c::struct_node` means the module's own type in a module whose C blocks declare
or import one. A module that imports both gets an error at the import
(section 3.2). In a module with no declaration of that name, `c::struct_node`
is undeclared; it does not search either unit.

C's compatibility does not chain:

```c
struct node;                     // unit A
struct node { int value; };      // unit B
struct node { float value; };    // unit C
```

A is compatible with B and with C, but B and C are not compatible with each
other. In a test, all three compiled and linked with no warning: C checks each
file alone, and a struct type leaves no symbol for the linker to compare. So A's
declaration never joins B and C into one type.
Because B and C disagree, A matches neither of them (section 3.1). A module that
imports A and B therefore gets an error at the import, although one C file
could hold both declarations.

Compatible declarations count as one type, so `c::FILE` is one type even when
several modules include `<stdio.h>`. In a test on x86-64 Linux, the definition
of `FILE` was identical with default settings, `_GNU_SOURCE`, and
`_FILE_OFFSET_BITS=64`. So `fopen` and libpng's `png_init_io` can share one
`c::FILE*`.

Typedefs of scalars and enumeration types are aliases of built-in types.

Foreign types cannot be `impl` targets, and they cannot be bases
(HUC0 specification section 4.10.2). Wrap one in a HUC structure to add
methods. Wrapper modules are not needed to share a type, but can save parsing:
a header in a wrapper is parsed once, and an importer's later include is
skipped by its guard (section 2.2).

### 4.4 Bit-fields

A foreign bit-field uses the same lowering as a HUC `bits` field (HUC0
specification section 4.9.6), with the layout Clang computes for the real C
record. Its reads, writes, and compound assignments follow that section. A C
`char` bit-field becomes `i8` or `u8`, following the signedness of the target's
`char`, because that section rejects character types. Applying `&` to a
bit-field is a compile-time error in HUC as in C.

An access touches only the bytes that hold part of its run of adjacent
bit-fields. A store keeps the other bit-fields there and never touches a plain
field. In this structure, a store to `f` must not rewrite `c`, because C treats
them as separate memory locations. Clang writes one byte here:

```c
struct S { char c; unsigned f : 8; };
```

C's memory-model rule carries over: adjacent bit-fields form a single memory
location, unless a plain field or a zero-width bit-field separates them. Two
threads writing neighboring bit-fields in one location therefore race, even
though the fields are distinct.

A `volatile` bit-field is unsupported at first; use a helper (section 5.3). Its
access width is a target rule that HUC does not reimplement. For
`struct { volatile unsigned a : 3; unsigned b : 5; }`, Clang reads `a` with one
byte on x86-64 and four bytes on 32-bit ARM. If the `bits` path ever falls
short, generated C getter and setter functions are a proven fallback; Swift
imports C bit-fields that way.

## 5. Calls, macros, and helpers

### 5.1 Direct calls

Ordinary external functions, `static inline` functions, and variadic functions
are called directly. The integration layer asks Clang how the signature is
lowered for the target, including how structures are passed and returned, and
generates a matching call.

A variadic call has three additional rules:

- Only Basic scalars and pointers may be passed as variadic arguments. C's
  default argument promotions apply: `float` is passed as `double`, and
  integers narrower than `int` are passed as `int`. A `c8` widens according to
  the signedness of the target's `char`.
- A native closed enum is not such a scalar, because C cannot name its
  type. Pass `as<R>(e)`, the value in its representation type `R`.
  Passing the enum itself is
  [err-c-variadic](diagnostics.md#err-c-variadic).
- The call records how many of its arguments are fixed. Some targets pass
  variadic arguments differently from fixed ones; on Apple's arm64 targets,
  variadic arguments always go on the stack.

### 5.2 Macros

**A macro is not a C entity.** `c::` names only real C entities: functions,
types, globals, and enumeration constants. A macro cannot be read
from HUC code, so `c::EOF` is an unknown name where `EOF` is only a
macro. The compiler can attach [note-c-macro](diagnostics.md#note-c-macro)
to [err-c-name](diagnostics.md#err-c-name).

```text
error [err-c-name] unknown C entity 'EOF'
note [note-c-macro] 'EOF' is a C macro. Publish it as a C entity or use a helper
```

Many common C constants are macros. In a test with 12 common headers on glibc,
778 of 927 constant-style macros had no real entity behind them, including
`EOF`, `O_CREAT`, `EINVAL`, `SIGINT`, and `AF_INET`. The other 149, such as
`SOCK_STREAM`, `IPPROTO_TCP`, and `stdin`, also exist as real entities. This can
vary by C library, so `c::SOCK_STREAM` could compile on one platform and fail on
another.

HUC code ignores every other kind of macro as well. If a real function has the
same name as a function-like macro, `c::isalpha(x)` calls the function. A macro
that only renames, such as `#define CreateFile CreateFileW`, does not create a
name, so write `c::CreateFileW`.

**Publishing a macro.** A C block can publish a constant macro as a real entity:

```huc
extern "C" {
    #include <fcntl.h>
    #include <stdint.h>

    enum { my_create = O_CREAT };
    enum : size_t { my_size_max = SIZE_MAX }; // C23 allows large values
}

let flags: i32 = c::my_create;
```

A C block can also keep the original name:

```c
enum { saved_eof = EOF };
#undef EOF
enum { EOF = saved_eof }; // c::EOF is now a real entity
```

This is a job for the default system C package (section 11), which would also
hide differences between C libraries. A macro that is not a constant, such as
`errno`, needs a helper (section 5.3).

**No generated wrappers.** HUC does not generate wrappers for function-like
macros. A macro has no declared parameter or result types, and it may need a
place or syntax rather than a value:

```c
#define BUMP(x) (++(x))

static inline int bump_wrapper(int x) { return BUMP(x); }
```

This wrapper compiles without warnings, but it increments its own parameter,
not the caller's variable. Evaluating each argument once does not fix that. A
helper states the types and the meaning by hand.

### 5.3 Hand-written helpers

Any C construct that HUC cannot use directly can be reached through a small
helper written in the C block itself. Clang compiles the helper as real C, so
it always keeps C's meaning:

```huc
extern "C" {
    #include <errno.h>
    #include <sys/select.h>
    #include "config.h" // declares PICK, fast_timeout, and slow_timeout

    static inline int* errno_place(void) { return &errno; }

    static inline void fd_set_add(int fd, fd_set* set) { FD_SET(fd, set); }

    // HUC cannot pass unevaluated arguments; this helper keeps C's meaning.
    static inline int pick_timeout(int fast) {
        return PICK(fast, fast_timeout(), slow_timeout());
    }
}
```

HUC code then calls these like any other foreign function:

```huc
*c::errno_place() = 0;
c::fd_set_add(fd, &set);
let timeout: i32 = c::pick_timeout(1);
```

Helpers are ordinary `static inline` functions in the C unit, so section 7.2
applies to them. A helper that is not inlined is still correct. A `static`
helper belongs to its module: only that module's HUC code can name it, and
another module's helper with the same name cannot break it (sections 3.1 and
3.3). To let other modules use one, wrap it in a `pub` HUC function.

## 6. Ownership and values at the boundary

### 6.1 Values crossing into C

C has no destructors and no destructive moves. Only C-representable values cross
the boundary by value (principle 4). A HUC structure or native union
has no C type identity even when it is Basic and its layout matches a
C record (HUC0 specification section 9). An Advanced HUC
value can reach C only by pointer, or through an export designed for it (section
6.4).

When a C API transfers ownership of a pointer or handle to HUC, wrap it in
a structure whose `drop` releases it. The wrapper has no `copy` unless it
declares one, so nothing copies the raw handle by itself
(HUC0 specification section 6.6). To make the wrapper copyable, write a
`copy` with a body that acquires ownership for the new wrapper. It can
duplicate the resource or, for a reference-counted handle, retain the same
handle once. Each wrapper can then release its own share without
invalidating the other. A fieldwise copy would be wrong here: both
wrappers would release one handle. The
[value-semantics guide](value-semantics.md) shows resource-owning structures.

### 6.2 C-ABI functions

HUC functions use the HUC0 calling convention by default.
Mark a function `callconv(c)` to use the target's C ABI.

```huc
fn [callconv(c)] add_one(value: i32) -> i32 {
    return value + 1;
}
```

C can call a marked function through a function pointer (section 6.3). With
`export`, C can also call it by name (section 6.4). The compiler creates no
adapter around a second, native implementation: the marked function is the one
function, with one address. Its body is ordinary HUC code. It can use
structures, arrays, methods, and cleanup, and it can call ordinary HUC
functions. HUC code calls it directly, like any function, with HUC's normal
evaluation order.

`callconv(c)` applies to a module-scope free function. At first it does not
apply to methods, static member functions, constructors, or lifecycle methods;
a free function can call those. It cannot be combined with
`callconv(gpu_kernel)`, and it cannot be applied to `main`, which keeps its
driver contract. Like every `callconv`, it is repeated on each forward
declaration (HUC0 specification section 2.2.1). `inline`, `noinline`, `cold`,
and `noalias` keep their rules for HUC calls. A `noalias` promise also binds C
callers; no runtime check is added.

Without `export`, the function has no C name. So it cannot clash with a C
symbol, or with a function in another module.

**Signature.** A marked function has a fixed parameter list. Each parameter
type and the result type must be a type that the C-to-HUC mapping of section
4.1 can produce:

| HUC type | C type on the selected target |
|---|---|
| `bool` | `_Bool` |
| `c8` | `char` |
| `i8` to `i64`, `u8` to `u64` | The exact-width C integer type |
| `isize`, `usize` | The signed pointer-sized integer type, and `size_t`. Each is an alias of a type in the row above |
| `f32`, `f64` | `float` and `double` |
| A raw pointer to a type that C can name: one of the above, a C type, an array of them, or another such pointer | The matching C data pointer |
| `u8*` and `mut u8*` | Also `const void*` and `void*` |
| A `fn [callconv(c)]` function type with such a signature | The matching C function pointer |
| `void`, as a result only | `void` |

A type alias is resolved first. A C enumeration type counts as the integer
type that it maps to. Reject a scalar that has no C representation on the
target.

A native enum is excluded even behind a typed pointer or type alias.
For `enum Kind : u8`, a callback can accept `raw: u8`, validate it
against the named values and then use `enum_as<Kind>(raw)`. Return
`as<u8>(kind)` for the opposite direction. See the
[validation example](huc0-specification.md#55-casts). Use the integer
itself when unknown codes must survive a round trip.

A pointer to a HUC structure or native union is rejected, including
through a type alias. C cannot name that type, so no C
declaration could ever match it. Take `mut u8*` and cast inside the body with
`ptr_as`, as the context example in section 6.3 does. A pointer may still carry
the address of a HUC object; it does not expose the object's layout.

Not allowed at first:

- structures, unions, and arrays by value, whether HUC or C types;
- `never` results and variadic parameter lists;
- plain and `[virtual]` HUC function types, which do not use the C convention;
- C calling conventions other than the target's default.

These limits apply only to functions that HUC defines with `callconv(c)`.
Calling C functions with richer signatures works as before (section 5.1).

**Matching a C declaration.** A C function-pointer type or a C prototype
matches a marked function only when all of these hold:

1. The C signature has a fixed parameter list and uses the target's default C
   ABI.
2. Its parameters and result map to exactly the HUC signature under section
   4.1, including pointer permissions.
3. Its ABI lowering equals the function's own lowering, including parameter
   and result extension.

Equal sizes or equal LLVM types are not enough. Nothing is converted: there is
no integer conversion, no change of pointer permission, and no reordering of
arguments. Use [err-c-callback](diagnostics.md#err-c-callback) for a
callback mismatch or [err-c-prototype](diagnostics.md#err-c-prototype)
for a conflicting C prototype.

### 6.3 Callbacks and function pointers

Where C expects a function pointer, name a `callconv(c)` function that matches
the pointer's type (section 6.2). HUC supplies the function's address:

```huc
extern "C" {
    #include <stdlib.h>
}

fn [callconv(c)] compare(left: u8*, right: u8*) -> i32 {
    let a: i32 = *ptr_as<i32*>(left);
    let b: i32 = *ptr_as<i32*>(right);
    return a < b ? -1 : (a > b ? 1 : 0);
}

c::qsort(ptr_as<mut u8*>(&items[0]), count, size_of<i32>(), compare);
```

`qsort` calls the pointer, not the name, so C needs no prototype for `compare`.

- **A function name is a value.** The name of a `callconv(c)` function is a
  value of the type `fn [callconv(c)] (...) -> R`, and so is the name of a C
  function with a signature in the set, as in `c::abs`
  (HUC0 specification section 4.11.13). Unary `&` does not take a function's
  address. A variadic C function is not a value at first.
- **One address.** Every binding of one function gives the same address, for
  the whole program. There is no separate entry point for each pair of
  function and C type. So C can store the pointer and compare it.
- **An unmarked function is an error.** A function without `callconv(c)`
  cannot be passed, even on a target where the two conventions happen to be the
  same. To keep the HUC0 calling convention, write the boundary by hand:

```huc
fn ordinary(value: i32) -> i32 { return value + 1; }

fn [callconv(c)] ordinary_for_c(value: i32) -> i32 {
    return ordinary(value);
}
```

**State through a context pointer.** A callback has no captured environment
and no hidden receiver. Pass state as a C `void*`, which is `mut u8*` in HUC:

```huc
module app;

extern "C" {
    #include <stdint.h>

    typedef int32_t (*accumulate_fn)(void*, int32_t);

    static int32_t invoke(accumulate_fn callback, void* context,
                          int32_t value) {
        return callback(context, value);
    }
}

struct Counter {
    let mut total: i32;

    fn [fieldwise] init(&mut self, total: i32);
}

fn [callconv(c)] accumulate(context: mut u8*, amount: i32) -> i32 {
    let counter: mut Counter* = ptr_as<mut Counter*>(context);
    counter->total += amount;
    return counter->total;
}

fn main() -> i32 {
    let mut counter: Counter = Counter(0);
    let total: i32 = c::invoke(accumulate, ptr_as<mut u8*>(&counter), 7);
    return total == 7 ? 0 : 1;
}
```

`invoke` calls the callback before it returns, so `counter` is still alive. If
a C API stores the context for later, the program must keep that storage alive,
and at the same address, until the last callback has run. A function pointer
does not keep any data alive.

**When callbacks run.** A callback may reenter HUC from inside a C call, or
arrive on a thread that C created. `callconv(c)` adds no locking, thread setup,
or runtime start-up. A signal handler has its own limits; being callable from C
does not make a function safe in a signal handler. Pointer validity,
alignment, permissions, ownership, and data races remain the programmer's
responsibility.

Function-pointer values that come from C keep their C type. HUC code may store,
pass, compare, and call them; a call is lowered using Clang's description of
the signature. When the signature is in the set of section 6.2, that type is
the HUC type `fn [callconv(c)] (...) -> R`. It never converts to or from a
plain HUC function type, which uses HUC's own convention.

HUC code may call a function value through a type that differs only in
pointers (HUC0 specification section 4.11.12). C has its own rule, and it is
stricter: a C call must use the function's own type. So for a callback that
C will call, keep the `mut u8*` parameter and cast inside the function, as
above.

### 6.4 Exports

`export` gives a `callconv(c)` function a C name, so that C code can call it by
name:

```huc
module app;

extern "C" {
    #include <stdint.h>

    int32_t app_add_one(int32_t value);

    static int32_t call_it(void) {
        return app_add_one(41);
    }
}

fn [callconv(c), export] app_add_one(value: i32) -> i32 {
    return value + 1;
}

fn main() -> i32 {
    return c::call_it() == 42 ? 0 : 1;
}
```

Clang compiles the call against the C prototype, and linking resolves it to
the HUC definition. A separately compiled C file can use the same prototype
from a header. HUC does not generate that header.

- **Needs `callconv(c)`.** `export` alone is an error. It has the same limits:
  a module-scope free function, and not `main`. Like `callconv`, it is repeated
  on each forward declaration.
- **The C name is the declared name.** The symbol is the one that a C
  declaration of that identifier gets on the target, with the target's normal
  C symbol decoration. There is no module prefix and no HUC name mangling. HUC
  code still uses the HUC name, such as `app::app_add_one`. Other export names,
  assembler labels, and symbol versions are not provided.
- **`pub` is separate.** `pub` decides which HUC files may name the function.
  `export` decides whether C may. Each works without the other.
- **One name in the whole program.** Two exported functions with the same name
  conflict, even in different modules, and even when neither is `pub`. An
  exported function and a C definition of the same symbol conflict too. Use a
  library or application prefix, such as `app_`. The linker reports a clash
  with an object that the compiler does not see.
- **Allowed names.** The name must not be a C keyword, because C could not
  declare it. A name that starts with an underscore is allowed; kernels and
  runtimes need names such as `_start`. A name that a C library also defines,
  such as `index` or `log`, replaces that library function for the whole
  program. In a test, another library's call to `index` then reached the
  program's own function, with no warning. Avoiding such names is the
  programmer's responsibility, as in C.
- **Always emitted.** The definition is kept even when no HUC code calls it, or
  when every HUC call is inlined.
- **C declarations stay explicit.** An export adds no declaration to any C
  block, and no `c::` name. C code needs a prototype before it calls the
  function, and a `c::` use needs an earlier or imported C declaration
  (section 2.1). When the compiler sees a C declaration of an exported symbol,
  it checks that declaration against the HUC definition under section 6.2. The
  check uses the resolved link name, so it covers a C declaration with another
  spelling and an `__asm__` label.
- **Libraries.** Static-library extraction and shared-library export tables
  remain the toolchain's job. `export` does not create a library build mode.

Advanced values cross as opaque pointers, with exported functions for
destroying and copying them where needed. Each export documents who owns each
value. A C caller that passes a value to a HUC function that consumes it must
treat its own copy as gone, because C does not mark it inactive.

### 6.5 Non-local exits

HUC has no exceptions, so nothing unwinds across the boundary. A
[fatal runtime error](huc0-specification.md#65-destruction-order) inside
a callback produces a diagnostic and terminates the process. A function
named `panic` follows its declaration and body. For example, a callback
can call `fn panic() -> i32 { return 7; }` and return the value 7 to C.

C's `longjmp` is different: it can jump over HUC frames and skip their `drop`
calls. A `longjmp` that crosses a HUC frame is undefined behavior.

HUC code cannot call a C function that returns twice, such as `setjmp`. Clang
reports this property, and such a call is a compile-time error. A C library
that reports errors by `longjmp`, such as libpng, needs a helper that calls
`setjmp` and the library function, then returns normally.

## 7. Pipeline

```text
HUC0 root and imports, plus explicit build inputs
    -> for each module: Clang parses its C unit once; then HUC code is checked
       top to bottom, each use against the C declarations above it
    -> lower HUC0; compile each module's complete C unit
    -> HUC LLVM module + one LLVM module per C unit
    -> link IR, optimize, emit an object
    -> link the configured C libraries and objects
```

### 7.1 Source and module context

C blocks remain C text. A root file can hold several namespace sections; the
blocks of one module form that module's C unit, in file order. Each `c::` use
is resolved in its module's C context at that position (section 2.1). A later
section of the same module keeps the C declarations of its earlier sections.
Switching to another module does not import them. Types, layouts, qualifiers,
and link names come from Clang, never from an unverified reconstruction of a C
signature.

**Reading in order.** Clang must answer for the C declarations above a use,
without the later blocks. The compiler parses each module's C unit once, as
one ordinary translation unit. While Clang parses, the compiler records the
block of each declaration, each definition, and each type that becomes
complete. It answers every `c::` use from that record, for the position of the
use.

- **Each block is its own file.** Clang reads the blocks as files included one
  after another. So Clang itself reports a preprocessor conditional, a macro
  call, or a comment that runs past the end of a block.
- **Declarations need a check.** In a test, Clang accepted `int x` at the end
  of one included file and `= 3;` at the start of the next. The compiler
  rejects such a declaration itself (section 2.1).
- **Not Clang's incremental mode.** That mode reads input in pieces, but it
  ends a small translation unit after every piece. In a test, `int values[];`
  in one piece and `int values[4];` in the next was a redefinition error. One
  C file accepts both lines, and so must two C blocks.

Two external declarations denote one entity only when both the resolved link
name and the C types agree (section 3.1). Equal C spellings and signatures do
not suffice: `read_value` declared with `__asm__("read_a")` differs from one
with `__asm__("read_b")`. Static entities remain module-owned.

A generated source file needs no in-memory compiler state. Any original C
imports or source directories absent from flattened text are explicit inputs
in its dependency record (section 8).

### 7.2 One final LLVM module

The initial backend produces one LLVM module for the whole program. C code
must join that module.
This is a requirement, not an optimization: a header's `static inline` function
has internal linkage, so HUC code can call it directly only from the same
module. Swift emits imported C inline functions in the same way.

Each C unit stays a separate C translation unit. Clang's code generator builds
its own LLVM module and cannot build into an existing one, so the compiler
joins the modules in four steps:

1. **Request what HUC code uses.** For each foreign function and global that
   HUC code uses, the integration layer gets the symbol from Clang's
   `CodeGenerator::GetAddrOfGlobal`. This also requests emission. Parsing a
   `static inline` function does not put its body in the IR, so a function that
   only HUC code calls would otherwise be missing. HUC never guesses a symbol
   from its C name, because C can give a function a different link name, as an
   `__asm__` label does. A weak reference stays weak unless another C unit
   requires the symbol (section 4.2). A `static` function or global comes from
   the C unit of the module that owns it (section 3.3).
2. **Protect internal symbols.** Give each internal symbol that HUC code uses a
   unique name, and make it public. An internal symbol is private to its
   module. Without this step, HUC's call stays undefined after linking while
   the C function gets a new name. The result is a link error, or a silent call
   to an unrelated function with the old name.
3. **Link.** The LLVM linker joins HUC's module and the C units' modules into
   the final module. It renames any other internal symbols that collide. So
   same-named `static` functions in two C units stay separate, each with its
   own function-local statics.
4. **Restore internal linkage.** Make the symbols from step 2 internal again.

**One definition per symbol.** An importer's C unit loads the imported module's
declarations from a module file. Left alone, Clang emits that module's external
definitions again in every importer. In a test, an importer's LLVM module
defined all three kinds again: a function, an initialized global, and a
tentative definition. Joining it with the owner's module failed with a
duplicate symbol. So the compiler holds these definitions back in importers,
and each one comes only from the unit that wrote it (section 2.2). This also
covers externally defining inline functions; testing only for the `inline`
specifier is not enough. Clang's `-fmodules-codegen` option does not cover all
of these cases, including globals and C `extern inline` definitions.

For example, the owner emits this external definition once, and an importer
must not emit it again:

```c
extern inline int plus_one(int value) { return value + 1; }
```

Use Clang's semantic linkage and emission classification, including the C
dialect, attributes, and redeclarations. Do not turn an external function into
a private copy to avoid a duplicate: that would change its address and any
associated state. Optimization-only bodies must remain non-emitting copies.

Clang supplies:

- declarations, types, and record layouts, including bit-field positions;
- the symbol for each foreign function and global, with its link name,
  linkage and target requirements;
- the calling convention, argument and result transport, alignment and
  extension requirements for each foreign signature;
- LLVM IR for `static inline` functions and helper definitions.

A `callconv(c)` function uses the target C ABI from the start. Apply
Clang's classification to its parameters and result at the definition
and every call. No adapter, thunk or trampoline is generated. An exported
function has external linkage under its C name. Any other `callconv(c)`
function has internal linkage and is kept while its address is taken.
The [native result convention](abi.md#32-result-classification) applies
only to native HUC calls, even when a C record crosses both boundaries.

**One target description.** HUC's module and each C unit's module use the
same target triple and data layout, both taken from Clang's description
of the target. Use the same processor and instruction-set defaults for
HUC and C functions. Incompatible settings can prevent inlining across
the boundary. Check data layouts before linking because the LLVM linker
only warns when two modules disagree.

The final module is optimized as one unit, so C helpers can be inlined into
HUC code and the reverse. That is an opportunity; correctness does not rely on
it.

**Errors found late.** Clang and LLVM find some C errors only while they
generate code. One example is an inline-assembly operand that does not fit its
constraint. In a test, such a function passed parsing and IR generation, and
failed only when the object file was written. This is still a compile-time
error: it stops the compilation, and its message points at the C source line.
Neither comes for free. By default, LLVM only prints such a message and goes
on. It also gives the position as a number that only the C unit it came from
can decode: in a test outside Clang, the message said "at line 34" for an
error on line 2. So the compiler installs its own handler, and it keeps each
position decodable after the modules are joined.

## 8. Dependency record and determinism

A C unit's meaning depends on more than its own text. The HUC0 file holds the C
text, and the dependency record holds the rest:

- the path and content hash of every file each C unit reads, transitively:
  headers, files named by `#embed`, and the C headers that belong to the
  compiler itself;
- every test for a file, by `__has_include` or `__has_embed`, with its answer,
  including "not found";
- the preprocessor definitions and include paths;
- the complete C configuration that the compiler built from the target and
  these settings, and the optimization level (both described below);
- each module's source directory, which quoted includes in its C blocks resolve
  against;
- each module's imports, which decide what its C unit starts from (section 2.2),
  because flattened HUC0 has no imports;
- the fixed time used for `__DATE__`, `__TIME__`, and
  `__TIMESTAMP__`;
- the target triple and calling-convention options;
- the identity and version of the embedded Clang and LLVM.

`huc lower` takes the record as an explicit input. HUC0 that comes with no
record takes these settings from the command line, and its imports are in its
own text.

**The complete configuration.** The compiler builds the C configuration as
Clang's own driver would for the target. It does not assemble options by hand.
That gives the platform's defaults, such as the system include directories and
position-independent code where the platform expects it. Many predefined
macros come from such options and not from the user: `__OPTIMIZE__`, `__PIC__`,
`__SSP__`, `__FAST_MATH__`, and `__CHAR_UNSIGNED__` are examples. So the record
holds the whole configuration, not a chosen list of options.

**The compiler's own headers.** Headers such as `<stddef.h>` and `<stdarg.h>`
belong to the embedded Clang, not to the C library. The compiler ships the
copies that match its Clang, and it never uses another compiler's.

**One optimization level.** A program has one optimization level, for its C
code and its HUC code alike. C code can see the level. At every level above 0,
Clang defines `__OPTIMIZE__`. At level 0, it marks C functions as not to be
optimized. Two separate levels would therefore disagree: C code read at level 0
would stay unoptimized in a program built at level 2. When HUC0 with a record
is lowered at another level than the recorded one, the rule is:

- Levels 1 to 3 look the same to C code, so one may replace another.
- A change between level 0 and a higher level changes what C code sees. It is
  an error. Produce the HUC0 file and its record again at the new level.

An explicit C setting that conflicts with the record is an error too, rather
than permission to reinterpret the source.

The record lists no Clang module files, because HUC builds its own from these
inputs and loads no others (section 2.2).

Hashes identify the inputs; they do not supply them. So compiling HUC0 on its
own needs the recorded inputs to remain available. The HUC0 compiler runs
Clang on them, and it compares what it read and the configuration it built
with the record. Each of these stops compilation with an error: a changed
hash, a file that now resolves to a different path, a file test with a
different answer, and a configuration that differs in a way C code can see.
This prevents silently changing the meaning of a previously recorded input.

Without a fixed time, `__DATE__` and `__TIME__` could change between
compilations even when no source text changed. Clang's `SOURCE_DATE_EPOCH`
support is one way to fix the time.

Rebuild these units from the recorded inputs on each compilation; HUC 0.1 has
no compiler or build-artifact caching. The toolchain version is pinned, because
Clang's C++ interfaces are not stable across releases.

**Deferred reuse.** Clang module files (`.pcm`) stay in memory for the
current compilation. Reconsider sharing a precompiled set of C headers
across modules or saving it for later builds only when repeated header
parsing substantially slows the edit-build cycle of a large HUC project.
Until then, put a C library's headers in one wrapper module and import
it wherever needed. Clang then parses those headers once per pass.

In an informal Linux test, parsing 12 common headers took about 22 ms
after Clang started. Loading a precompiled file added at most a few
milliseconds and still allowed Clang to emit inline function bodies.

Any future reuse must still check the dependency record. In a test, Clang
rejected a changed header and a wrong target for a precompiled file, but
silently accepted a `-D_GNU_SOURCE` that was absent when the file was built.

## 9. Linking and toolchain

Headers describe interfaces; they do not supply implementations. The build
names the libraries and object files to link.

The same embedded Clang can compile ordinary `.c` files into IR alongside HUC
modules. A complete cross-compilation toolchain needs more than headers: target
C libraries, startup code, compiler runtime libraries, and a linker. That is
later work.

## 10. Validation plan

Each case is built, run, and its output checked, at both `-O0` and `-O2`, on
each target below. The rows of required errors are checked at compile time. The
C side of each
call case is compiled separately into its own object file, by another C
compiler where one is available, such as GCC on Linux or MSVC on Windows. That
way, inlining cannot hide an ABI mistake, and Clang's view is checked against
the platform's compiler.

| Case | What it checks |
|---|---|
| Structure passed and returned by value | Small (at most 16 bytes) and large structures, in both directions |
| `static inline` function from a header | Clang emits the body when only HUC code calls it; direct call in the final module |
| Same name in two C units | Lookup uses only the current C context; incompatible imported declarations fail at the import; units not imported supply no candidates; a forward declaration never bridges incompatible definitions |
| `static` functions and globals | HUC code can name one only in the module whose own C blocks contain it; naming one that arrives through an import is an error; including the header again after such an import does not make the module its owner; the module's HUC code and C code share its copy; a `pub` HUC wrapper in the owning module shares its copy; a C function in the caller's own C block uses the caller's own copy; the diagnostic names the module that supplied the function; C code can still use imported `static` helpers; one header under two macro settings gives two definitions, which clash at the import |
| C blocks read in order | Reject a use before any declaration; accept a call with an earlier prototype whose definition comes later; accept a pointer to a structure that is only declared; reject `size_of`, field access, and by-value use of a structure whose definition is in a later block, and accept them below that block; a later block never changes the HUC code above it; `int values[];` in one block and `int values[4];` in a later one is accepted, and the array is incomplete between them; a type alias written above a structure's definition gives field access below it |
| C visibility and imports | Accept an imported declaration without a local C block; follow public re-exports; reject a name supplied only by an unrelated module in either import order; declarations excluded by preprocessing do not count |
| Flattened sections | Earlier C blocks apply in later sections of the same module, not another module; explicit recorded C imports supply declarations |
| Link name | A function whose `__asm__` link name differs from its C name; two C units that give one C name different `__asm__` link names call two different functions |
| Variadic call | Promotion of `float`, `char`, and `short`; `c8` follows the target's `char` signedness; the fixed-argument count |
| C callback into HUC | `qsort` with a `callconv(c)` comparison function; a direct HUC call and a callback reach the same body; one address across repeated bindings; C stores the pointer and calls it later with a live context pointer; narrow signed and unsigned integers, `bool`, `c8`, pointer-sized integers, floating values, null pointers, and `void` results; an `inline` function whose address is taken keeps a callable body; unoptimized IR holds no adapter pair; calling a C function pointer from HUC |
| Callback termination | A callback calling a returning `panic` function returns its value to C. With the same declaration in scope, indirect dispatch to an abstract method during construction or destruction causes a fatal runtime error. Check the diagnostic and process termination in a child process. |
| Helpers | `errno` read and written through an address-returning helper; `FD_SET` through a `void` helper with a pointer parameter |
| Constants | An enumeration constant in a `usize` context and in one number with literals; literal-only array counts; a value that does not fit is an error; a macro published as an enumeration constant, including `SIZE_MAX` |
| Enum boundaries | Use fitting C enumeration constants as integer cases. Reject two that convert to the same case value. Pass a native enum's representation to C. Reject the native type itself, an alias and a typed pointer to it in a `callconv(c)` signature. Reject a native enum value as a variadic argument. |
| Foreign places | `volatile` globals and fields stay volatile by name, including through a plain pointer; packed fields use unaligned accesses; `volatile_load` and `volatile_store` survive `-O2` |
| Native unions | Reject native union values, aliases and typed pointers in `callconv(c)` signatures. Retain imported C union support |
| Constant C addresses | Emit the address of a static C field as data. Reject a saved C thread-local address without `main`. With `main` check that an ordinary global retains the startup thread's address when read by a worker |
| Bit-fields and unions | C writes and HUC reads; HUC writes and C reads; updating one bit-field preserves its neighbors; a store never touches a plain field; signed bit-fields sign-extend; union members at the right offsets |
| Header-unit imports | Macros and declarations reach the importer's C blocks; the importer's macros do not reach the module; `pub import` passes on macros and C declarations, and a private import passes on neither; a clash brought through `pub import` is an error at the import; an `#include` after an import is skipped by its guard; an ordinary `#include` loads no Clang module |
| Definitions in imports | A function, an initialized global, and a tentative definition in one module's C blocks, used by an importer's C code and HUC code: each is emitted once, the program links, and both modules use the one object; include `extern inline` and an inline body with a redeclaration requiring external emission, test at `-O0` and `-O2`, and compare function addresses from owner and importer; optimization-only inline bodies add no external definition; each module still has its own copy of a `static` function |
| File and line | `__LINE__` and `__FILE__` in a C block give the HUC0 file and line; `__FILE__` equals `source_file()` in the HUC code beside the block; a `#line` directive changes the C values; neither that directive nor a header changes what later HUC code reports; a C diagnostic points at the HUC0 file |
| One target description | The final module has one target triple and one data layout. HUC and C functions use the same processor and instruction-set defaults. At `-O2`, a `static inline` C helper is inlined into its HUC caller. |
| Dependency record | The record lists headers, `#embed` files, the compiler's own headers, and file tests with their answers; lowering at level 3 accepts a record made at level 2 |
| Export | C calls an exported function by its C name, from a C block and from a separately compiled C file; a private exported function still has its C symbol, and `pub` does not change it; forward declarations and the definition select one symbol; an exported function stays in the output when no HUC code calls it; a C prototype with an `__asm__` label is checked against the definition; target symbol decoration; documented ownership |
| Required errors: names and calls | `c::EOF` for a macro; a C name with no earlier or imported declaration; `size_of` or field access on a C structure whose definition comes only in a later C block; naming a `static` C function or global that arrives through an import; an external C function that reaches another module's section where its link name or type differs; calling `setjmp`; a `static` C function that HUC code or C code uses and its unit never defines; an inline-assembly operand that code generation rejects, reported as an error at its C line |
| Required errors: imports and C units | two imports that define a macro differently, when it is used; redefining an imported macro without `#undef`; a changed header at the HUC0 stage; a C name declared where an import already brings a different one; two imports that bring different C declarations of one name, at the import, including two separate `static` definitions with the same text; mixing a declaration with no body with one of two disagreeing complete definitions; `#import` or `#pragma clang module import` in a C block; a header that loads a Clang module, including one that HUC built; a declaration that starts in one C block and ends in the next; a preprocessor conditional split over two C blocks; a changed `#embed` file; a header that now exists where `__has_include` found none; lowering at level 2 a program recorded at level 0 |
| Required errors: C-ABI functions | an unmarked function where C expects a function pointer; a C function-pointer type or prototype that does not match the `callconv(c)` signature; a pointer to a HUC structure, a structure by value, a plain or `[virtual]` HUC function type, or `never` in a `callconv(c)` signature; `callconv(c)` on a method or on `main`, or together with `callconv(gpu_kernel)`; `export` without `callconv(c)`; `callconv(c)` or `export` missing from a forward declaration; two exported functions with one name, even private ones in different modules; an exported function and a C definition of the same symbol; an exported name that is a C keyword |

Targets, chosen because their calling conventions differ where this design is
most likely to break:

- x86-64 Linux, the baseline, where structures of up to 16 bytes can be passed
  in registers;
- Windows x64, where structures whose size is not 1, 2, 4, or 8 bytes are
  passed by reference;
- Apple arm64, where variadic arguments are passed on the stack.

Passing these tests is strong evidence, not proof. Sanitizers should run where
the target supports them.

## 11. Open questions

- **Remaining syntax.** Names for unnamed nested records, and the dependency
  record's format and command-line option. C blocks, the current `struct_stat`
  tag spelling, and the `callconv(c)` and `export` attributes are adopted.
- **Richer C-ABI signatures.** Whether a `callconv(c)` function may later take
  or return structures by value (section 6.2).
- **Imported static identity.** Section 3.2 accepts a common header through
  two imports, but rejects separate static definitions even when their text
  matches. The exact identity test between these cases needs specification,
  including how it relates to each C unit's separate runtime copy.
- **Missing records.** A flattened file can retain C blocks but omit the
  original C-import graph. Decide how lowering diagnoses a missing required
  record; namespace sections alone cannot reconstruct that graph.
- **Variadic C functions as values.** A variadic C function can be called,
  but its name is not a function value at first.
- **Bundled inputs.** Whether a later release can bundle headers or a
  preprocessed C unit with HUC0, so that it compiles without the original
  inputs (section 8).
- **Default system C package.** How a default package of system headers is built
  and saved, which macros it fixes (such as `_GNU_SOURCE`), whether every
  program loads it automatically, and how it publishes macros as real entities,
  perhaps with a generator (section 5.2).
- **C++.** Interoperability with C++ is out of scope for this design.
