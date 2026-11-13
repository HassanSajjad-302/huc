# C Integration

Status: normative companion to the
[language specification](huc0-specification.md). These rules apply to the
complete language design; release 0.1 may implement a documented subset. This
is not a pending proposal.

This document defines how HUC code uses C libraries and how C code calls HUC.
[Specification section 9](huc0-specification.md#9-foreign-interfaces)
gives the short form of these rules. The design builds on the LLVM-first
backend of the [implementation plan](../implementation-plan.md) and adds a Clang
library embedded in the HUC compiler. C++ interoperability is out of scope.

Core HUC0 keeps preprocessing inside C blocks. [Full HUC0](preprocessing.md)
adds preprocessing across the source file. Both use the same C integration.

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
4. Only C-representable values cross the boundary by value: scalars, pointers,
   and C types. HUC ownership never crosses implicitly.
5. HUC's internal calling convention stays private and unfrozen. Only foreign
   calls and explicit exports follow the C calling convention.
6. Correctness never depends on inlining.
7. A program has one C namespace, `c::`, as C has one global namespace at link
   time.
8. A macro is not a C entity, so HUC code cannot read one through `c::`.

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

A C block has no name. Its declarations are reached through `c::`, from any
module in the program, except `static` ones, which belong to their module
(section 3.3). A macro is not a C entity (section 5.2); only full HUC0 expands macros in
HUC text. A single foreign function is a block with one declaration.

A C block may contain:

- `#include` directives and preprocessor definitions;
- C declarations;
- small C helper definitions, for C constructs that HUC cannot use directly
  (section 5.3).

A C block may not contain `#import` or `#pragma clang module import`. Only
`#include` brings in other C text, and only HUC's own `import` brings in
modules. Clang accepts both forms, so HUC rejects them itself, during
preprocessing. Afterward they are gone: in a test, preprocessing replaced an
`#import` with the header's text, and the output no longer showed the directive.
The preprocessor still knows each directive's spelling and where it was written,
so HUC rejects the ones written in the HUC file itself. Inside headers,
`#import` is allowed, but loading a module is not (section 2.2). In a test, none
of 113 system headers used these forms, but some use `#include_next`, which must
keep working.

All C blocks use strict C23 (`-std=c23`). In C23, `bool` and `true` are
keywords, so `<stdbool.h>` defines no macros for them. Strict mode
also does not define `linux` or `unix`. It does hide POSIX names such as
`fileno`, until a C block defines `_GNU_SOURCE` or `_POSIX_C_SOURCE` above the
header.

A C block appears only at module scope. In core HUC0, use `#if` inside the
block to select C code. In full HUC0, preprocessing can also select whole
C blocks; [Preprocessing](preprocessing.md) defines the order.

```huc
extern "C" {
    #if defined(__linux__)
    #include <sys/epoll.h>
    #endif
}
```

After any full-source preprocessing, the compiler finds the end of a block by
scanning its text as C tokens. It
skips C comments, strings, and character constants, and it counts braces. It
does not itself evaluate `#if`. In core HUC0, braces must balance across all
raw branches. This valid C is therefore an error in a core C block; move it
into a header:

```c
#ifdef A
struct s {
#else
struct t {
#endif
    int x;
};
```

A quoted `#include` resolves relative to the source file that contains the
block. Flattened HUC0 merges modules from different folders, so the dependency
record keeps each module's directory (section 8).

### 2.1 C blocks are read first

Before checking HUC code, the compiler finds the C blocks in every loaded
module. For full HUC0, it first preprocesses each module after loading its
imports. Clang then parses C units in import order, each starting from its
imported C declarations and macros (section 2.2). Import cycles are errors.

All C blocks in a module form one C translation unit, in source order. Clang
parses it for the build's target, include paths, and preprocessor definitions.
Macros defined in an earlier block are visible in later blocks of the same
module, as in a C file with several includes. They reach other modules' C text
only through imports (section 2.2).

A C name means what it means at the end of its C unit. So `c::name` works in
any module, at any position, and does not depend on import order:

```huc
// app/io.huc0
module app.io;

extern "C" {
    #include <stdio.h>
}
```

```huc
// app/logger.huc0: no C block, and no import of app.io
module app.logger;

pub fn log(text: c8*) -> void {
    c::puts(text);
}
```

The cost is that `app.logger` depends on something it cannot see. It breaks if
the program stops loading `app.io`, or if `app.io` stops including `<stdio.h>`.
A module should include what it uses, but the compiler does not require it.

Program-wide lookup makes the loaded C units build inputs even for modules
without a direct import. The static-ownership exception still applies.

Declarations that HUC code never uses need not be imported or lowered into HUC,
though Clang still preprocesses and parses them. A C construct that HUC cannot
yet represent is diagnosed only when HUC code uses it, so including a large
header such as `<stdio.h>` never fails merely because some declaration in it is
unsupported.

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
  import passes on neither, as with other HUC names (HUC0 specification section 2.1). C++ header units have no private imports, so this is HUC's own rule.

Macros and declarations travel together, because include guards are macros.
After `import std.c;`, your own `#include <stdio.h>` is skipped by its guard,
and your C block still sees `FILE`.

So a feature macro must be set early. `#define _GNU_SOURCE` after an import has
no effect on headers that import already included. The result is an undeclared
name, not wrong code. Set it in the module that first includes the header, or in
the build settings.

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

### 3.1 One `c::` namespace

There is no `module::c::name`. C blocks take no `pub`: their external
declarations are already visible to the whole program, and `static` ones belong
to their module (section 3.3). `pub` still applies to HUC declarations. `c` is
reserved as a namespace name, so `import app.c;` needs another alias.

`c::name` looks in two places, in this order:

1. **This module's C blocks, including what they import (section 2.2).** So
   `c::name` first means what `name` means in C from this module. C's own rules
   apply here, and each name has one meaning in a module's scope (section 3.2).
2. **C declarations from the whole program.** C has no such step, because a C
   file sees only what it includes.

Step 1 is how C itself tells names apart: by file. Two C files can define
`LIMIT` with different types, because an enumeration constant does not exist in
the compiled program. In a test, the object files held no symbol named `LIMIT`.
One C file that sees both definitions is an error, and so is a module that
imports both. That error comes at the import, even if nothing uses the name.

Step 1 also means another module cannot break a module's own names:

```c
static inline int helper(void) { return 1; } // library A
static inline int helper(void) { return 2; } // library B
```

Each library's own `c::helper()` means its own function.

Step 2 is where C units can disagree:

- **Types** count as one entity when all their complete definitions agree:
  compatible under C's rule for types in different translation units, with the
  same layout from Clang. A declaration with no body, such as `struct node;`,
  joins that entity only if every complete definition of the name agrees.
  Otherwise it matches none of them, and mixing it with one of them is a
  compile-time error.
- **External functions and globals** count as one entity when they have the
  same link name and compatible types.
- **Enumeration constants** count as one entity when they have the same value
  and the same C type.
- **`static` functions and globals** are never found this way. Each belongs to
  one module, and naming it from another module is an error (section 3.3).
- Anything that disagrees is ambiguous, and using the name is a compile-time
  error. Inside a module's scope, a disagreement is already an error at the
  import. A module that imports neither definition has no import to report, so
  it gets the error where it uses the name.

Comparing text would be wrong in both directions. On x86-64 Linux,
`_FILE_OFFSET_BITS=64` changes the text of `struct stat` while its size stays
144 bytes, and identical text can give different layouts under `#pragma pack`.
Clang has a public check for structural equivalence
(`StructuralEquivalenceContext`), and the layout check comes on top of it.

An ambiguous name is resolved by giving it a unique name in a C block, which
still sees its own definitions:

```huc
extern "C" {
    #include "library_a.h" // defines struct node

    typedef struct node a_node;
}
```

Another module can then use `c::a_node` (section 4.3). A conflicting function is
renamed with a helper (section 5.3), or wrapped in a HUC function.

### 3.2 One meaning per name in a module's scope

A module's scope, meaning its C blocks and what they import, must not hold two
different C declarations of one name. This covers `static` functions and
globals, enumeration constants, types, and external functions and globals. It is
a compile-time error even if nothing uses the name, as in one C file:

- Declaring one that an import already brings is a redefinition error.
- Importing two modules that bring different ones is an error at the import
  that brings the second.

A module brings its own C declarations and those it passes on through
`pub import` (section 2.2). So if `W1` re-exports `X`, `W2` re-exports `Y`, and
`X` and `Y` define `struct node` differently, a module that imports both `W1`
and `W2` gets the error at its import of `W2`.

Two declarations are not different when they are one entity under step 2's
rules. So these do not clash:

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

HUC diagnoses only ambiguous `c::` names, when they are used. Separately, every
C unit and the linked program stay subject to C's rules. C allows the same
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

A field name that a macro defines is not a field. On glibc, `sa_handler` and
`st_atime` are macros, so `action.sa_handler` finds no field. Use the real
path, such as `action.__sigaction_handler.sa_handler`, or a helper
(section 5.3). The diagnostic should name the macro.

### 3.7 C constants

Clang evaluates enumeration constants. In HUC expressions, a foreign constant
acts like an unsuffixed numeric literal (HUC0 specification section 5.2.1): it takes its type
from context and must fit. Without context it has its C type, mapped to HUC.

```huc
extern "C" { enum { LIMIT = 4 }; }
let count: usize = c::LIMIT;
```

Array counts and integer attributes require literal tokens, so `c::LIMIT`
cannot be written in those positions. Full HUC0 can use a macro that expands
to a literal instead. Ordinary expressions may keep the enumeration name.
Section 5.2 explains how to publish a macro value as an enumeration constant.

## 4. How C declarations appear in HUC

| C construct | HUC view | Lowering |
|---|---|---|
| External function | Foreign function | Direct call using Clang's lowering of the signature |
| `static inline` function | Foreign function | Clang emits the body because HUC code uses it; direct call; only the module that owns it can name it (sections 3.3 and 7.2) |
| Non-returning function | Foreign function returning `never` | Direct call with no normal successor (HUC0 specification section 9) |
| Variadic function | Foreign variadic function | Direct call with C's default argument promotions (section 5.1) |
| Enumeration constant | Foreign constant | Evaluated by Clang; acts like an unsuffixed numeric literal (section 3.7) |
| Macro | No C entity; expands as text only in full HUC0 | Otherwise publish its value or write a helper (sections 5.2 and 5.3) |
| Structure | Foreign Basic type | Layout from Clang; fields accessible by name |
| Bit-field | Foreign field | HUC's `bits` lowering with Clang's layout; `&` is rejected (section 4.4) |
| Union | Foreign Basic type | Members accessible at Clang's offsets |
| Enumeration type | Alias of an integer type | The integer type Clang chose for it |
| Incomplete type | Opaque foreign type | Usable only behind pointers |
| Global variable | Foreign place | Accessed through its address; `volatile` is kept by name (section 4.2) |
| Function-pointer type | Foreign function-pointer type | Can be stored, passed, compared, and called (section 6.3) |

HUC never recomputes a C layout. Sizes, alignments, field offsets, and
bit-field positions always come from Clang.

### 4.1 Type mapping rules

- C integer types map to HUC's exact-width types for the target. For example,
  `int` becomes `i32`; `long` becomes `i64` on LP64 targets and `i32` on
  Windows; `size_t` becomes `usize`; and `char` becomes `c8`.
- `c8` has the size and signedness of the target's C `char`, which is signed
  on x86-64 Linux and unsigned on arm64 Linux.
- A pointer to `const T` becomes `T*`. A pointer to non-`const T` becomes
  `mut T*`.
- `volatile` disappears from pointer types. `volatile T*` becomes `mut T*`, and
  `const volatile T*` becomes `T*`. No conversion is involved (section 4.2).
- `void*` becomes `mut u8*`, and `const void*` becomes `u8*`. HUC0 specification section 5.3
  lets `u8*` view any object. Other pointers convert explicitly with `ptr_as`.
- A string literal converts to `c8*`. It is read-only, and it always has a zero
  byte after its last byte, so it is a valid C string. Adjacent literals
  concatenate first. To pass a literal to a C function that declares `char*`
  but does not write through it, use `ptr_as<mut c8*>`.
- A fixed C array field maps recursively to `T[N]`. C's `float m[3][4]` becomes
  HUC `f32[4][3]`: both have three rows of four, indexed `[row][column]`.
  Translate the nested type, not the printed suffix order. Clang still owns the
  enclosing foreign record's layout.
- Arrays do not decay in HUC. Pass `&a[0]` to a C element-pointer parameter,
  or `&a` to a matching pointer-to-array parameter. A C array parameter is
  imported after C's adjustment to pointer type. C functions cannot pass or
  return arrays by value; records containing them are allowed.
- C types are Basic in HUC. They have no `drop`, and copying one is a bitwise
  copy, exactly as in C. They are never `[norelocate]`; when a foreign object
  must stay at one address, such as a `pthread_mutex_t`, keep it in a HUC
  structure marked `[norelocate]`.

Two kinds of type need a rule, because HUC must be able to write every type
down.

**A writable pointer inside a pointer.** A type's `mut` applies to the pointee
of its last `*` (HUC0 specification section 4.7.1). A pointer to a pointer raises two
questions, and one `mut` cannot answer both, so HUC adds parentheses:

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

**C types with no name.** HUC has no syntax for an unnamed C function pointer
or an unnamed nested record, so code cannot write such a type down. A `typedef`
in the C block gives it a name. Clang supplies the real type:

```huc
extern "C" {
    #include <signal.h>

    typedef void (*handler_fn)(int);
    enum { my_sigint = SIGINT };
}

let old: c::handler_fn = c::signal(c::my_sigint, on_interrupt);
```

Use an existing typedef when one is available. Otherwise, declaring a local
requires adding a typedef in the C block; HUC0 has no inferred local type.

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
  through any pointer. They are compiler-known intrinsics, like `construct_at`,
  and they infer `T` from the pointer. They take scalars at first.

```huc
let p: mut u32* = &c::status;
volatile_store(p, 1);
while (volatile_load(p) == 0) { }
```

The cost is that the programmer must remember to use them, because plain `*p`
stays legal.

**Properties that cannot go through a pointer.** Under-aligned fields of packed
records (HUC0 specification section 4.9.5) and bit-fields (section 4.4) can only be read and
written by name. `&` is a compile-time error. A C pointer to under-aligned data
has no HUC type, so using one is a compile-time error at first; use a helper
(section 5.3). `_Atomic` types are also unsupported at first.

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
(section 3.2), and in a module that sees neither, `c::struct_node` is
ambiguous.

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

Foreign types cannot be `impl` targets. Wrap one in a HUC structure to add
methods. Wrapper modules are not needed to share a type, but can save parsing:
a header in a wrapper is parsed once, and an importer's later include is
skipped by its guard (section 2.2).

### 4.4 Bit-fields

A foreign bit-field uses the same lowering as a HUC `bits` field (HUC0 specification section
4.9.6), with the layout Clang computes for the real C record. Its reads,
writes, and compound assignments follow that section. A C `char` bit-field
becomes `i8` or `u8`, following the signedness of the target's `char`, because
that section rejects character types. Applying `&` to a bit-field is a
compile-time error in HUC as in C.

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

A variadic call has two additional rules:

- Only Basic scalars and pointers may be passed as variadic arguments. C's
  default argument promotions apply: `float` is passed as `double`, and
  integers narrower than `int` are passed as `int`. A `c8` widens according to
  the signedness of the target's `char`.
- The call records how many of its arguments are fixed. Some targets pass
  variadic arguments differently from fixed ones; on Apple's arm64 targets,
  variadic arguments always go on the stack.

### 5.2 Macros

**A macro is not a C entity.** `c::` names only real C entities: functions,
types, globals, and enumeration constants. In core HUC0, a macro cannot be
read from HUC code, so `c::EOF` is an unknown name. The compiler knows the macro table, so the error
can say more:

```text
error: unknown C entity 'EOF'
note: 'EOF' is a C macro, which HUC code can't read; publish it from a C block
```

[Full HUC0](preprocessing.md) expands macros as text before parsing HUC code,
including after `c::`. `c::EOF` then usually becomes invalid `c::(-1)`. The
remaining examples in this section describe core HUC0 unless stated otherwise.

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

C has no destructors and no destructive moves. Only C-representable values
cross the boundary by value (principle 4). A Basic HUC structure does not
qualify merely because it is Basic: it has no defined C representation, even
when its layout matches a C structure (HUC0 specification section 9). An Advanced HUC value
can reach C only by pointer, or through an export designed for it
(section 6.2).

Resources returned by C arrive as raw pointers or handles. Wrap them in
concrete HUC structures whose `drop` methods release the resources. The
[value-semantics guide](value-semantics.md) shows resource-owning structures.

### 6.2 Exports

HUC functions are callable from C only when explicitly exported. An export has
a stable C symbol name and a C-representable signature. Advanced types cross as
opaque pointers, with exported functions for destroying and copying them where
needed.

Each export documents who owns each value. A C caller that passes a value to a
HUC function that consumes it must treat its own copy as gone, because C does
not mark it inactive. The export syntax is still to be decided.

### 6.3 Callbacks and function pointers

A HUC function can be passed by name to a C parameter of function-pointer
type. The integration layer generates an entry point with the C signature and
passes its address. The HUC function's signature must be C-representable.

```huc
fn compare(left: u8*, right: u8*) -> i32 {
    let a: i32 = *ptr_as<i32*>(left);
    let b: i32 = *ptr_as<i32*>(right);
    return a < b ? -1 : (a > b ? 1 : 0);
}

c::qsort(ptr_as<mut u8*>(&items[0]), count, size_of<i32>(), compare);
```

Each pair of a HUC function and a C function type has one entry point, which
lasts for the whole program. So repeated conversions give the same address,
and C can store it and compare it.

Function-pointer values that come from C keep their C type. HUC code may store,
pass, compare, and call them; a call is lowered using Clang's description of
the signature. General HUC function types are a separate design.

### 6.4 Non-local exits

HUC has no exceptions, so nothing unwinds across the boundary. A `panic` inside
a callback terminates the process.

C's `longjmp` is different: it can jump over HUC frames and skip their `drop`
calls. A `longjmp` that crosses a HUC frame is undefined behavior.

HUC code cannot call a C function that returns twice, such as `setjmp`. Clang
reports this property, and such a call is a compile-time error. A C library
that reports errors by `longjmp`, such as libpng, needs a helper that calls
`setjmp` and the library function, then returns normally.

## 7. Pipeline

```text
HUC0 root and imports, plus explicit build inputs
    -> full-source preprocessing when --full is selected
    -> parse each C unit with embedded Clang
    -> check and lower HUC0; compile each C unit
    -> HUC LLVM module + one LLVM module per C unit
    -> link IR, optimize, emit an object
    -> link the configured C libraries and objects
```

### 7.1 Source and module context

C blocks remain C text. A root file can hold several namespace sections;
blocks in one module form that module's C unit. Each `c::` use is resolved in
its section's C context. Types, layouts, qualifiers, and link names come from
Clang, never from an unverified reconstruction of a C signature.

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
   `__asm__` label does. A `static` function or global comes from the C unit of
   the module that owns it (section 3.3).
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

Clang supplies:

- declarations, types, and record layouts, including bit-field positions;
- the LLVM symbol for each foreign function and global, with its link name and
  attributes;
- the lowering of each foreign signature to LLVM parameters, results, and
  attributes;
- LLVM IR for `static inline` functions and helper definitions.

The final module is optimized as one unit, so C helpers can be inlined into
HUC code and the reverse. That is an opportunity; correctness does not rely on
it.

## 8. Dependency record and determinism

A C unit's meaning depends on more than its own text. The HUC0 file holds the C
text, and the dependency record holds the rest:

- the path and content hash of every header each C unit includes, transitively;
- the preprocessor definitions and include paths;
- each module's source directory, which quoted includes in its C blocks resolve
  against;
- each module's imports, which decide what its C unit starts from (section 2.2),
  because flattened HUC0 has no imports;
- the fixed time used for `__DATE__`, `__TIME__`, and
  `__TIMESTAMP__`;
- the target triple and calling-convention options;
- the identity and version of the embedded Clang and LLVM.

`huc lower` takes the record as an explicit input. Hand-written HUC0 with no
record takes these settings from the command line, and its imports are in its
own text.

The record lists no Clang module files, because HUC builds its own from these
inputs and loads no others (section 2.2).

Hashes identify the inputs; they do not supply them. So compiling HUC0 on its
own needs the recorded inputs to remain available. The HUC0 translator runs
Clang on them and compares what it read with the record. A changed hash, or a
header that now resolves to a different path, stops compilation with an error.
This prevents silently changing the meaning of a previously recorded input.

Without a fixed time, `__DATE__` and `__TIME__` could change between compilations
even when no source text changed. Clang's `SOURCE_DATE_EPOCH` support is one
way to fix the time.

Rebuild these units from the recorded inputs on each compilation; HUC 0.1 has
no compiler or build-artifact caching. The toolchain version is pinned, because
Clang's C++ interfaces are not stable across releases.

In an informal test on Linux, 12 common headers took
about 22 ms to parse, on top of starting Clang. After 0.1, a default system C
package could save its parsed result and reuse it. Clang's precompiled and
module files can do this: loading one added at most a few milliseconds, and
inline function bodies were still emitted from it. Reuse must still check the
dependency record. Clang itself rejected a changed header and a wrong target
for a precompiled file, but it silently accepted a `-D_GNU_SOURCE` that was
absent when the file was built.

## 9. Linking and toolchain

Headers describe interfaces; they do not supply implementations. The build
names the libraries and object files to link.

The same embedded Clang can compile ordinary `.c` files into IR alongside HUC
modules. A complete cross-compilation toolchain needs more than headers: target
C libraries, startup code, compiler runtime libraries, and a linker. That is
later work.

## 10. Validation plan

Each case is built, run, and its output checked, at both `-O0` and `-O2`, on
each target below. The last row is checked at compile time. The C side of each
call case is compiled separately into its own object file, by another C
compiler where one is available, such as GCC on Linux or MSVC on Windows. That
way, inlining cannot hide an ABI mistake, and Clang's view is checked against
the platform's compiler.

| Case | What it checks |
|---|---|
| Structure passed and returned by value | Small (at most 16 bytes) and large structures, in both directions |
| `static inline` function from a header | Clang emits the body when only HUC code calls it; direct call in the final module |
| Same name in two C units | `c::name` means this module's own first; matching declarations count as one entity, which needs the same value and C type for enumeration constants; a disagreement is an error at the import in a module that imports both, and when used in a module that sees neither; a renaming `typedef` or helper resolves it; a declaration with no body never joins two disagreeing complete definitions, tested with distinct typedef names |
| `static` functions and globals | HUC code can name one only in the module whose own C blocks contain it; naming one that arrives through an import is an error; including the header again after such an import does not make the module its owner; the module's HUC code and C code share its copy; a `pub` HUC wrapper in the owning module shares its copy; a C function in the caller's own C block uses the caller's own copy; the diagnostic names the module that supplied the function; C code can still use imported `static` helpers; one header under two macro settings gives two definitions, which clash at the import |
| Reading C blocks first | `c::name` works at any position and under any import order, including from a module with no C block |
| Link name | A function whose `__asm__` link name differs from its C name; two C units that give one C name different `__asm__` link names call two different functions |
| Variadic call | Promotion of `float`, `char`, and `short`; `c8` follows the target's `char` signedness; the fixed-argument count |
| C callback into HUC | `qsort` with a HUC comparison function; one address across repeated conversions; C stores the pointer and calls it later; calling a C function pointer from HUC |
| Helpers | `errno` read and written through an address-returning helper; `FD_SET` through a `void` helper with a pointer parameter |
| Constants | An enumeration constant in a `usize` context; literal-only array counts; a value that does not fit is an error; a macro published as an enumeration constant, including `SIZE_MAX` |
| Foreign places | `volatile` globals and fields stay volatile by name, including through a plain pointer; packed fields use unaligned accesses; `volatile_load` and `volatile_store` survive `-O2` |
| Bit-fields and unions | C writes and HUC reads; HUC writes and C reads; updating one bit-field preserves its neighbors; a store never touches a plain field; signed bit-fields sign-extend; union members at the right offsets |
| Header-unit imports | Macros and declarations reach the importer's C blocks; the importer's macros do not reach the module; `pub import` passes on macros and C declarations, and a private import passes on neither; a clash brought through `pub import` is an error at the import; an `#include` after an import is skipped by its guard; an ordinary `#include` loads no Clang module |
| Export | C calls a HUC function by its C name, with documented ownership |
| Required errors | `c::EOF` for a macro; an ambiguous C name when HUC code uses it; two imports that define a macro differently, when it is used; redefining an imported macro without `#undef`; calling `setjmp`; a changed header at the HUC0 stage; a C name declared where an import already brings a different one; two imports that bring different C declarations of one name, at the import, including two separate `static` definitions with the same text; mixing a declaration with no body with one of two disagreeing complete definitions; `#import` or `#pragma clang module import` in a C block; naming a `static` C function or global that arrives through an import; a header that loads a Clang module, including one that HUC built; an external C function that reaches another module's section where its link name or type differs |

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

- **Remaining syntax.** Names for unnamed nested records, exports, and the
  dependency record's format and command-line option. C blocks and the current
  `struct_stat` tag spelling are adopted.
- **Imported static identity.** Section 3.2 accepts a common header through
  two imports, but rejects separate static definitions even when their text
  matches. The exact identity test between these cases needs specification,
  including how it relates to each C unit's separate runtime copy.
- **Preprocessing records.** Full HUC0 can include HUC source outside C blocks.
  The input-record design must cover those files and the preprocessing mode,
  not only the C headers listed in section 8.
- **Missing records.** A flattened file can retain C blocks but omit the
  original C-import graph. Decide how lowering diagnoses a missing required
  record; namespace sections alone cannot reconstruct that graph.
- **Function types.** Whether HUC gains general function types beyond foreign
  function pointers.
- **Bundled inputs.** Whether a later release can bundle headers or a
  preprocessed C unit with HUC0, so that it compiles without the original
  inputs (section 8).
- **Default system C package.** How a default package of system headers is built
  and saved, which macros it fixes (such as `_GNU_SOURCE`), whether every
  program loads it automatically, and how it publishes macros as real entities,
  perhaps with a generator (section 5.2).
- **C++.** Interoperability with C++ is out of scope for this design.
