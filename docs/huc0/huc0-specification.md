# HUC0 Language Specification

Status: design draft

Revision: evolving design draft; separate from implementation release 0.1

Target audience: compiler implementers, library authors, and language reviewers

> **Document roles:** this specification and the [HUC0 grammar](huc0.ebnf)
> define HUC0, the runtime language of HUC, with detailed value rules in the
> [value-semantics specification](value-semantics.md) and the C boundary in
> [C integration](c-integration.md). The
> [implementation plan](../implementation-plan.md) controls release scope,
> backend choices, and sequencing; it is not a different set of language
> semantics. Proposed features remain separate until their rules are adopted.

## 1. Purpose and scope

HUC is an unchecked, ahead-of-time systems programming language. It is intended
to offer C and C++ levels of control and runtime cost through a smaller and more
regular language model. This specification defines HUC0, the runtime language
of HUC. HUC0 is a complete language: a person can write it directly, and tools
can generate it. Where this document says HUC, it means HUC0.

HUC0's defining mechanism is a small value model: it copies Basic values and
transfers Advanced values, with deterministic cleanup and unchecked observation
through `T*`.

HUC is not a memory-safe language. In particular, HUC does not have a borrow
checker, lifetime parameters, mandatory bounds checks, or automatic data-race
prevention.

The goal is to specify the language as completely as possible, independently
of how much the first compiler release implements. Release 0.1 may implement
only a documented subset. Specifying a feature does not promise its inclusion
in that release; missing implementation support does not change its semantics.
The [implementation plan](../implementation-plan.md) records scope and sequencing.

Version 0.1 names the implementation release, not a second set of language
rules. Features still marked deferred or proposed remain unspecified until
their designs are adopted. The completeness goal does not silently enable them.
Exceptions, coroutines, a stable native ABI, arbitrary user-defined implicit
conversions, and general operator overloading still require separate design
work.

### 1.1 How to read the rules

The words **must**, **must not**, **shall**, **shall not**, and **undefined
behavior** state language requirements. “May” gives the implementation a
choice. “Diagnostic” means the implementation must reject the program and
report the relevant source location.

Other recurring terms:

- A **place** or **slot** is a storage location, such as a local or field.
- An **inline** value is a `T` stored directly, rather than a `T*`
  holding its address.
- A **pointee** is the object a pointer points to.
- **Reseating** a pointer means replacing the address stored in its slot.
- A **binding** gives a value to a destination, such as a local or parameter.
- An **active** slot holds a live value. An **inactive** slot must be
  reinitialized before it can be used as a value again. Attempting to destroy
  an inactive value is invalid; section 6.4 explains who prevents that cleanup.

### 1.2 Design promises

The current HUC design makes these promises:

- `T*` is pointer-sized and has no ownership or lifetime tracking.
- Relocating an Advanced value transfers its representation and makes the
  whole source inactive, without source cleanup or required byte clearing.
- Destruction is deterministic and occurs at statically defined scope exits.
- A directly tracked local or parameter that may have been relocated cannot
  be used again until it is reinitialized; the compiler rejects such uses.
- Function arguments and subexpressions evaluate from left to right.
- An Advanced transfer is fixed, compiler-defined destructive relocation,
  never an overload-selected user call.
- Inheritance costs nothing that the program did not ask for: an object has
  no hidden pointer unless its structure is virtual, and destruction is
  dispatched only for a virtual `drop` (section 4.10).

HUC does not promise:

- prevention of dangling pointers, null access, invalid casts, buffer
  overflows, access to relocated storage through raw pointers or untyped
  addresses, or data races;
- runtime performance better than equivalent optimized C or C++;
- source or binary compatibility with C++.

## 2. Program structure

A HUC0 source file has the extension `.huc0`. Source starts with a module
declaration, followed by imports and declarations. A root file and its imported
sources form one translation unit. Each source file is a module: it has its own
namespace, its own name lookup, and its own private declarations. Modules are
not compiled separately.

```huc
module app.main;

import std.io;
import app.widget;

fn main() -> i32 {
    return 0;
}
```

Import processing is inclusion-like: process an imported source at its first
import, then resume the importing source. Unlike literal text substitution,
the imported source keeps its own namespace and lexical name lookup.
HUC0 source is never preprocessed. Use `import` to load another HUC0 module.
C preprocessor directives such as `#include`, `#define`, and `#if` are valid
only in C text (section 9). A directive outside a C block is an error.

### 2.1 Modules

- A module name is a dot-separated sequence of identifiers.
- A source file starts with `module name;`. That declaration names the file's
  module and selects its namespace for the following declarations. Another
  `module name;` starts a new section. A later section may reopen the file's
  own namespace only in an imported file. The root file passed to `huc lower`
  may open any namespace. A section does not start another translation unit.
  Ordinary authored files normally need only one section.
- All imports form one block directly after the file's first `module`
  declaration. An import after any other declaration, or after a later
  `module` line, is a diagnostic. The imports apply to the whole file,
  including its later sections.
- `import a.b;` binds the imported module under its last component, `b`.
- `import a.b as x;` binds the module to `x`. `as _` binds no alias, but
  still loads the module and permits its canonical name.
- `pub import a.b;` imports the module and also re-exports it: files that
  import this module may name `a::b` too.
- Importing one module twice in one file is a diagnostic, even with different
  aliases or import forms. Compare resolved module identities, not spellings.
- Unqualified wildcard imports do not exist.
- A file may name only its **visible modules**: its own module, its direct
  imports, and the modules reached from those imports by following
  `pub import` edges. The root can also name namespaces it opens. A full
  canonical name uses `::`, for example
  `app::widget::Widget`; an import alias provides the shorter spelling. A
  module that is loaded but not visible cannot be named, even by its full
  canonical name.
- A top-level declaration is private to its file unless it is marked `pub`.
  Other files may name only `pub` declarations of their visible modules. This
  covers functions, structures, type aliases, and `let`. C blocks take no `pub`
  (section 9). Structure members stay public (section 4.6).
- Resolve source imports with the configured module-to-file search paths.
  Process each imported source once per translation unit, in depth-first import
  order. A later import of an already processed module, from another file,
  refers to the same module; it repeats no declarations. On return, restore the
  importer's namespace and lexical context. Conflicting aliases are
  diagnostics.
- Import cycles are a diagnostic.

An imported function resolves unqualified names in its own lexical context,
not in the caller's locals. Dependencies cannot acquire HUC names or
declarations from importing siblings.

A re-export belongs to the module named by the first declaration in the file.
It exports the canonical module name, not the file-local alias. Namespace
switches do not reset imports, aliases, or the duplicate-import check. HUC0
has no re-export of individual declarations.

A flattened program holds several namespaces in one root file, using repeated
`module name;` sections and canonical qualified names. It is ordinary HUC0: no
input flag disables privacy or import checks. Privacy is per file, so sections
of that file can use its private declarations. A section changes the current
namespace, not file identity. Imports, if present, are followed normally. The
root can open and name any namespace it declares; imported files may reopen
only their own. Duplicate definitions are still errors. Sections 2.1.1 to
2.1.3 give the identity, loading, and shared-definition rules.

An imported member is named with `::`:

```huc
import std.io as io;
io::println("hello");
```

The configured root module of an executable contains exactly one runtime entry
point with this bootstrap signature:

```huc
fn main() -> i32;
```

`main` needs no `pub`: the driver finds it in the root module.

Program arguments will be exposed through an opaque standard-library value, not
through a C-style pointer representation. Its API and any alternate entry-point
signature belong to the separate standard-library design.

#### 2.1.1 Load each source once

For a diamond such as `main -> parser -> common` and
`main -> renderer -> common`, `common` is processed once. The second branch
uses the existing declarations and runtime objects.

| Module state | Action when imported |
|---|---|
| Unseen | Create a record and process the source |
| Loading | Diagnose a cycle, showing the import chain |
| Loaded | Use the existing record and bind the requested alias |
| Failed | Report the dependency failure; do not build a partial second copy |

The resolver must preserve source identity:

- Aliases do not change identity.
- Equivalent paths, including resolved symbolic links where supported, do not
  load one provider twice.
- One logical module cannot resolve to two providers or configurations in one
  compilation. Diagnose the conflict.
- Distinct files do not become one module merely because their bytes match.

Search roots and their order are explicit build inputs. Resolution must be
consistent throughout the compilation. Imports are processed depth first, in
source order, restoring the importer's lexical environment on return.

#### 2.1.2 Direct imports and re-export chains

A direct import is valid when a dependency already loaded the same module
indirectly. The duplicate-import check is per file:

```huc
module app.main;
import app.parser; // parser privately imports app.common
import app.common; // main's first direct import of common: valid
```

Visibility follows only public edges after the first import:

```text
main imports A; A re-exports B; B re-exports C -> main sees B and C
main imports A; A re-exports B; B imports C    -> main sees B, not C
main imports A; A imports B; B re-exports C    -> main sees neither B nor C
```

Re-exports never copy declarations or allocate another runtime object.

#### 2.1.3 Shared definitions and root files

Each runtime entity has one definition in the translation unit. A repeated
import does not define it again. Two definitions of the same variable or
function are errors; forward declarations are not extra definitions. Variables
named `t` in different namespaces are different objects. Runtime calls still
run every time they are executed; loading a defining module once does not
memoize its functions.

`huc lower` uses the same rules for hand-written and generated roots. A
flattened program is just a root file with several namespace sections,
normally no imports, and canonical names:

```huc
module app.main;

module library.math;
fn answer() -> i32 { return 42; }

module app.main;
fn main() -> i32 { return library::math::answer(); }
```

This is valid without a special flag. `answer` is declared before use and is
private to the same file. Privacy is not switched off. An imported file could
not open `library.math` unless that were its own module.

Namespace sections do not reconstruct earlier source-file boundaries. A C
dependency record can retain original C-unit inputs and imports; it is an
explicit compilation input, not an exemption from HUC0 checking. Its format
and command-line spelling remain open in [C integration](c-integration.md).

### 2.2 Declaration order

Every name must be declared before use, including functions, globals,
types, and members. There is no argument-dependent lookup. Layout checks may
wait for type completion, but name lookup does not wait for future
declarations. An inline method sees members declared above it. Code after
the structure body sees all members that body declares. A method added only
by an `impl` is visible from its header onward.

A `c::` name must likewise have an earlier declaration in a C block, or one
supplied by this module's imports. HUC code sees a C entity as C code at that
position would. A function needs only an earlier declaration, but a C structure
is complete only when its definition is above the use (section 9).

Structure and function forwards permit mutual recursion. Definitions must
follow in the same file; an undefined structure may remain opaque. Forward
declarations carry no attributes except function `callconv` and `export`;
visibility and signatures must agree. Sections 2.2.1 and 4.6.2 give the
complete rules.

HUC0 runtime globals are
restricted to drop-free Basic scalars and raw pointers. A fixed global requires
a constant initializer; an omitted initializer is allowed only for mutable
storage and produces zero or null. Advanced globals, structure globals,
runtime initialization code, and program-exit global destruction are deferred.

#### 2.2.1 Function forward declarations

A module-scope function with no body is a forward declaration:

```huc
fn compute() -> i32;

fn report() -> i32 {
    return compute();
}

fn compute() -> i32 {
    return 42;
}
```

Its definition must follow in the same file with the same signature. A forward
may repeat; every declaration has the same visibility. Missing definitions are
errors. Foreign functions are declared in C blocks, not with a body-less `fn`.

Function and parameter attributes go on the definition. The exceptions are
`callconv` and `export`, which are part of the signature and must appear on
every declaration. Callers need `callconv` before the definition; a
`gpu_kernel` cannot be called directly.

## 3. Lexical structure

Source text is UTF-8. The bootstrap compiler accepts ASCII identifiers:

```text
identifier := [_A-Za-z][_A-Za-z0-9]*
```

Later revisions may adopt Unicode identifier classes without changing program
semantics.

A lone `_` is not a usable name. It marks a place where no name is bound:
`import a.b as _;` (section 2.1) and an unnamed padding field (section 4.9.6).
It can never be referred to, so one scope may contain several of them.

Whitespace separates tokens but is otherwise insignificant. A line comment
starts with `//`. A block comment starts with `/*` and ends at the next `*/`;
block comments do not nest.

Indentation, line width, and spacing around operators are not compiler-enforced
style rules. For example, `a + b`, `a+b`, and `a+ b` have the same meaning.
Whitespace must still separate tokens where needed; changing string contents
or the extent of a line comment is not a formatting-only change. The
[default formatting guide](../formatting.md) is a convention, not extra grammar.

### 3.1 Keywords

`impl` and `self` are reserved keywords. `this` remains reserved for a
migration diagnostic; it is not a runtime expression.

`if1`, `for1`, `while1`, `let1`, `import1`, and `specialize` are reserved
words with no HUC0 production. Using them is a diagnostic.

There is no `var` keyword. Variables use `let name: Type`.

`in` is an ordinary identifier, not a reserved keyword. `for` has no
range-based form; it uses a three-part, semicolon-separated header.

`take` is a reserved unary keyword, like `copy`. It copies a Basic value
without changing its source, or extracts an Advanced value and constructs a
replacement in the source slot (section 6.6.1).

`drop` and `forget` are reserved statement keywords (section 7.6). `copy` and
`drop` are also lifecycle method names, so the declarations `fn copy(&self)` and
`fn drop(&mut self)` have their own grammar forms, like `fn init`.

### 3.2 Literals

HUC has:

- decimal, binary (`0b`), octal (a leading `0` or `0o`), and hexadecimal
  (`0x`) integer literals;
- decimal and hexadecimal floating-point literals;
- `true` and `false`;
- UTF-8 string literals;
- byte/character literals;
- `null`.

A multi-digit integer beginning with `0`, without another base prefix, is
octal: `0100` and `0o100` both mean 64; `089` is an error. This does not change
decimal floating-point literals such as `0.89`.

Integer suffixes select a type, for example `12u32` or `0xffu8`. Unsuffixed
numeric literals take their type from context (section 5.2.1). Without context,
integers default to the first of `i32`, `i64`, or `u64` that holds the value,
and floating literals default to `f64`. Suffixed literals are already typed.

A numeric literal may contain a single `_` between adjacent digits valid for
that digit sequence's base. Separators are optional and do not change the
value or type. No group size is required. This rule applies to integer,
fractional, and exponent digit sequences; exponent digits are decimal.

```huc
let plain: i32 = 1000000;
let grouped: i32 = 1_000_000; // same value and type as plain
let mask: u32 = 0xDEAD_BEEFu32;
let bits: u8 = 0b1010_0011u8;
let fraction: f64 = 1_234.56_78;
let scaled: f64 = 1.0e1_0;
```

A separator cannot touch a base prefix, decimal point, exponent marker or
sign, or type suffix. Within a numeric literal, leading, trailing, or repeated
separators are errors: `0x_FF`, `1_`, `1__000`, `1_.0`, `1._0`, `1e_3`,
`1e+_3`, and `1_u32` are invalid numeric spellings. An identifier such as
`_count` remains an identifier, not a malformed number.

Adjacent string literals separated only by whitespace or comments concatenate
in source order into one compile-time string value. This is lexical
concatenation and performs no runtime allocation.

A string literal converts to `c8*`. Its bytes are read-only, and a zero byte
always follows its last byte, so it is a valid C string.

### 3.3 List punctuation

Comma-separated parameter, argument, constructor-initializer, and loop-update
lists permit one optional comma after the last item. The rule is the same on
one line or several lines:

```huc
fn add(left: i32, right: i32,) -> i32 {
    return left + right;
}

let first: i32 = add(1, 2);
let second: i32 = add(1, 2,);
```

An empty list has no comma: use `()`, not `(,)`. A trailing comma does not
create another argument or an omitted item. Conditions, grouped expressions,
subscripts, and the single type operands in casts and type queries
are not comma-separated lists. Semicolons remain required where the grammar
uses them; line breaks do not replace them.

### 3.4 Core intrinsic names

HUC intrinsics use unqualified compiler-known names, not `std::` names.
`construct_at(pointer, value)` and `destruct_at(pointer)`
use ordinary call syntax but cannot be overloaded or used as first-class
function values. Semantic analysis checks their operands and argument counts.
`as<T>` and `ptr_as<Target>` retain their explicit type operands. `ptr_as`
converts between raw-pointer types or between a raw pointer and `usize`.
`size_of<T>()` and `align_of<T>()` are target-layout queries with one type
operand and no value operands.
These names cannot be overloaded or used as function values.

`volatile_load(pointer)` and `volatile_store(pointer, value)` perform volatile
accesses through any pointer ([C integration](c-integration.md), section 4.2).
They infer `T` from the pointer and take scalars at first. They cannot be
overloaded or used as function values.

`source_file()`, `source_line()`, `staged_file()`, and `staged_line()` report
the position of their own call (section 3.5). They take no operands, and they
cannot be overloaded or used as function values.

Address-taking uses unary `&`, not a named intrinsic call. Section 6.7 specifies
the manual-storage lifetime operations `construct_at` and `destruct_at`.

### 3.5 Source location

Four intrinsics tell code where it is written. Messages from checks, logs, and
failures use them:

```huc
module app.main;

extern "C" {
    #include <stdio.h>
}

fn fail(file: c8*, line: u32) -> void {
    c::printf("failed at %s:%u\n", file, line);
}

fn main() -> i32 {
    fail(source_file(), source_line()); // failed at app/main.huc0:12
    return 0;
}
```

| Intrinsic | Result |
|---|---|
| `source_line()`, `staged_line()` | The line of the call, as a `u32` constant |
| `source_file()`, `staged_file()` | The name of the file that holds the call, used as a string literal is |

Each one reports the position of its own call, in the file that the compiler
reads.

**The line.** The value is the number of the line that holds the first
character of the intrinsic's name. Lines are counted from 1, and a line ends at
each line feed. The result is a constant, like the result of `size_of<T>()`
(section 6.7.4), so it may initialize a fixed global. It is not a literal
token, so it cannot be an array count or an integer attribute argument
(sections 4.7.1 and 4.9.2).

**The file.** The result converts to `c8*`. Its bytes are read-only, and a zero
byte follows the last one, as for a string literal (section 3.2). It is not a
token either: a string literal written next to it does not join it. Two calls
in one file give equal text, but they need not give the same address.

**The file's name.** The name comes from the module that the file's first
`module` declaration names. Each `.` in the module name becomes `/`, and the
file's extension is added:

| First `module` declaration | File name |
|---|---|
| `module hello;` | `"hello.huc0"` |
| `module app.main;` | `"app/main.huc0"` |

The name does not depend on where the file is stored, on the search roots, or
on the machine. So a program holds no local path, and moving the source tree
does not change the program. Each source file is one module (section 2), so
the name still identifies the file. A file with several `module` sections has
one name: a section changes the namespace, not the file.

**Shared rules.** The four intrinsics take no arguments and have no type
operand. They evaluate nothing and start or end no lifetime, and finding the
position takes no work at run time. A result is not a place: taking its address
or assigning to it is an error. The names follow section 3.4.

**Two pairs.** `source_file()` and `source_line()` name the place where the
author wrote the call. `staged_file()` and `staged_line()` name the place of
the call in the file that is lowered. In a file that a person wrote, these are
the same place, and both pairs give the same result. They differ when a tool
copies HUC code into another file, such as a flattened program (section 2.1).
To keep the two meanings, the tool replaces each `source_*` call by a literal
and leaves each `staged_*` call as it is. So a producer can report both
positions:

```huc
report("app/main.txt", 12u32, staged_file(), staged_line());
```

HUC0 needs no origin map and no special input mode to compile this.

**C blocks.** C code keeps `__FILE__` and `__LINE__`
([C integration](c-integration.md), section 2). An included header or a C
`#line` directive changes what C code sees. Neither changes the result of a HUC
call: `source_line()` below a C block still counts the lines of the HUC file.

**The caller's position.** A function that reports a failure usually wants the
position of its caller. The intrinsics give only the place where they are
written, and there is no implicit capture of the caller. Pass
`source_file(), source_line()` as arguments at the call, as the example does.
Moving those calls into `fail` would report a line inside `fail`.

## 4. Type system

HUC checks types at compile time. Structure types are nominal: two separate
structure declarations define different types even if their fields match.
The core types are:

```text
bool
c8
i8 i16 i32 i64 isize
u8 u16 u32 u64 usize
f32 f64
void
never
T
T*
mut T*
T[N]
```

`usize` and `isize` have the target pointer width. Integer widths are exact.
`c8` has the size and signedness of the target's C `char`.

### 4.1 Plain values

A plain `T` is stored inline wherever its containing object is stored. HUC does
not force ordinary values onto the heap.

Every value type is Basic or Advanced:

- **Basic**: binding from an existing value copies it, leaves the source
  live, and transfers no cleanup obligation.
- **Advanced**: ordinary binding never implicitly copies. Binding from an
  eligible existing value destructively relocates it: the source becomes
  inactive without cleanup. If the type is non-relocatable, the binding is
  an error, even if the type supports explicit copying.

A direct constructor or factory result initializes its destination without
relocating from an intermediate object. So does an explicit Advanced `copy`
when supported (section 6.2). This works for non-relocatable values too.
Advanced assignment prepares inputs, cleans up a still-live old destination,
then initializes its replacement (section 6.3). Basic and Advanced are not
source keywords.

Built-in scalars and raw pointers are Basic. A structure is Basic when every
field is Basic, it declares neither a `copy` method nor `drop`, and it is
marked neither `[nocopy]` nor `[norelocate]`. Otherwise it is Advanced. A
base part counts as a field (section 4.10.11).
Having `init()` alone does not make it Advanced. `T*` remains Basic
regardless of the pointee's category. An array `T[N]` has the category of `T`
(section 4.7). A byte array is Basic even when it provides manually managed
storage for Advanced values (section 6.7.5).

```huc
struct Point {
    let x: i32;
    let y: i32;
}

struct [nocopy] Buffer {
    let mut data: mut u8*;
    let size: usize;

    fn drop(&mut self) -> void {
        probable_free(self.data);
        self.data = null;
    }
}
```

The compiler derives copying for Basic types field by field. Declaring a
`copy` method makes the type Advanced so an ordinary fieldwise copy cannot
bypass custom logical-copy behavior.

An Advanced value may be duplicated only by the explicit `copy` expression,
when its type supports copying (section 6.6).

### 4.2 Raw pointers: `T*`

`T*` is a nullable, non-owning, unchecked raw pointer.

- Copying it copies one address.
- Destroying it does nothing.
- It may alias any number of other pointers.
- It may outlive the object to which it points.
- Pointer arithmetic is permitted when the pointee type is complete.
- Dereferencing null, dangling, misaligned, one-past-the-end, or otherwise
  invalid pointers is undefined behavior.

`T*` prohibits mutation of `T` through that pointer. `mut T*` permits mutation.
Neither form extends the pointee lifetime or implies exclusive access.

### 4.3 Values and observation

HUC has no C++-style lvalue or rvalue reference type. A value is stored inline;
a raw pointer observes a separately stored value. Forming or copying a raw
pointer does not transfer the pointee or take over its cleanup.

Resource-managing structures use the ordinary Advanced-value rules and
`drop`. A raw-pointer field receives no automatic pointee cleanup.

### 4.4 Pointer layering

HUC accepts any number of `*` suffixes on a pointer type. For example,
`Widget*`, `Widget**`, and `Widget***` are nullable, non-owning raw-pointer
types. Each additional suffix points to the storage of the preceding pointer
type; it does not add ownership or lifetime tracking. Pointer dereferencing is
unchecked at every level.

A type's `mut` applies to the pointee of its last `*`. Parentheses give an inner
pointer its own `mut`: `(mut c8*)*` points to a pointer to writable `c8`, and
`mut (mut c8*)*` also lets the inner pointer be replaced
([C integration](c-integration.md), section 4.1).

The non-overloadable unary operator `&place` returns `T*` for a fixed inline
`T` place and `mut T*` for a writable inline `T` place. For a pointer slot it
adds one pointer level, so taking the address of a `Widget*` place produces
`Widget**`, or `mut Widget**` when the pointer slot is writable. Its operand
must be an addressable data place. It evaluates the place once without
copying, relocating, destroying, or extending the lifetime of its value. It
does not allocate or create a temporary, or change activation or cleanup state.
Literals, non-place results, types, and function symbols are not valid operands.

Forming a place through an invalid pointer is not made valid by taking its
address. Binary `&` remains bitwise AND; `&&` remains logical AND. The parser
distinguishes prefix and binary `&` by expression position, not by whitespace.

```huc
let value: Widget = Widget(7);
let observer: Widget* = &value;
let mut writable: Widget = Widget(9);
let writable_observer: mut Widget* = &writable;
```

`&` accepts addressable locals, parameters, fields, elements, and dereferenced
data storage, including raw-pointer slots. `&pointer` addresses the pointer
slot, not its pointee. If an integer address is needed, write
`ptr_as<usize>(&place)` (section 5.5). This still evaluates the place once
and applies the normal address-taking checks before casting the pointer.

In particular, taking the address of a named Advanced root, or a field path
through it, requires its tracked state to be Active (section 6.12). To manually
reuse storage after a direct transfer, retain its pointer before the transfer,
or use a byte array. Neither obtaining nor casting an address creates a live
value, extends storage lifetime, or changes automatic cleanup state.

Each `mut` keeps its own meaning inside a structure. A fixed structure
prevents assignment to its fields and mutation of values stored inline in
them. A `mut T*` field still allows mutation of the separate
object it points to. A read-only method may therefore mutate that pointee but
may not replace the address stored in the field.

### 4.5 Nullability

`T*` may contain null. It has a contextual conversion to `bool` in a
condition:

```huc
if (pointer) {
    pointer->run();
}
```

Nullability is intentionally not tracked in the type system.

### 4.6 Structures

`struct` declares a nominal runtime type. Fields are laid out in declaration
order, subject to target ABI alignment and padding and to the layout
attributes `align`, `pack`, and `bits` (section 4.9).

```huc
struct Pair {
    let first: i32;
    let second: i32;

    fn sum(&self) -> i32 {
        return self.first + self.second;
    }
}
```

All structure members are public; HUC has no member-visibility labels. A
structure may have one base, and it may have virtual methods (section 4.10).

Construction selects an `fn init(...)`. A constructor expression
`T(arguments)` constructs directly in the destination when it directly
initializes a local, a constructor field entry, a by-value parameter, or a
`return` result, is the value operand of `construct_at`, or supplies the
replacement in Advanced assignment. No temporary `T` exists and no destructive
relocation occurs between that constructor and its destination. This guaranteed
destination construction lets `init` observe the final `&self` address; it is
not optional backend copy elision. Direct calls and Advanced `copy` results
also use the final result slot, as do array literals and the selected arms of
`?:`, as specified in section 6.2. Advanced assignment
prepares inputs and destroys the old value first (section 6.3). The LLVM backend
may use explicit destination pointers to preserve these guarantees.

`init` declares the receiver `&mut self`. Constructor initializer entries
and default initialization establish every field before the body begins; the
body may then mutate fields declared with `mut` before their names. Fixed
fields are initialized by their declaration or initializer entry and cannot
be assigned in the body.

An omitted mutable scalar initializes to zero, a mutable raw pointer
to null, and a mutable structure through its zero-argument constructor. Fixed
fields without declaration initializers must be initialized by each constructor.
A mutable array default-initializes its elements in increasing index order.
The `[nozero]` attribute skips omitted scalar zero/null defaults, including
in arrays of scalars (section 4.9.8).

**Initialization terms.** Default initialization is initialization when no
value is supplied. Zero initialization is the scalar default: zero for a
number or character, false for `bool`, and null for a pointer. An explicit
`= 0` is ordinary initialization from a value. A structure's default
initialization invokes `T()`; an array applies the defaults to each element.
Fixed fields and locals require explicit initialization. Mutable globals
have the separate restrictions of section 2.2.

**Constructor entries.** Write `field = expression` in an initializer list:

```huc
struct Request {
    let id: u64;
    let mut body: Buffer;
    fn init(&mut self, id: u64, size: usize) : id = id, body = Buffer(size, 0) {
    }
}
```

Each entry initializes the field as if by `let field: T = expression`,
using the field's storage as the destination. The name before `=` names a
field; the expression uses ordinary name lookup. Entries follow field
declaration order and evaluate left to right. An omitted entry uses the
field's declaration initializer or, for a mutable field, default initialization.

**Generated inits.** A structure with no declared `init` gets a generated
memberwise init. It has one parameter per named field without a declaration
initializer and without `[nozero]`, in declaration order, with that field's
name and type. Advanced parameters are `mut` bindings so they can relocate
into the fields. Other fields use their declaration initializers or remain
unwritten when `[nozero]` applies. An initializer always takes precedence
over `[nozero]`. Unnamed padding fields are not parameters. Fixed-field
initialization requirements still apply. A memberwise init is not generated
when it would relocate a `[norelocate]` field (section 6.13).

It also gets a generated default init, with no arguments, if every named field
has a declaration initializer or is mutable and can be default-initialized.
Fields with declaration initializers use them; other fields use their defaults.
The two generated inits overload by arity. If the memberwise init has no
parameters, they are one function. Declaring any `init` suppresses both. A
structure with a base gets no memberwise init (section 4.10.9).

```huc
struct Point {
    let x: i32;
    let y: i32;
}
let point: Point = Point(1, 2); // generated memberwise init; no Point()

struct Options {
    let limit: i32 = 8;
    let mut used: i32;
}
let mut options: Options; // generated default init: limit = 8, used = 0
```

Methods and static functions may be defined inline or in `impl` blocks.
Sections 4.6.2 to 4.6.4 define completion, member declarations, and receivers.

#### 4.6.1 Lifecycle method

An Advanced structure may declare exactly one lifecycle method:

```huc
fn drop(&mut self) -> void {
    // release non-field resources
}
```

`drop` must be an ordinary method with receiver `&mut self`, no ordinary
parameters, and result `void`. It cannot be called directly; the compiler
invokes it during destruction. Its explicit receiver is borrowed writable
storage. The body runs before fields are destroyed in reverse order. HUC has no
user-defined move constructor, relocation constructor, assignment operator, or
C++-style destructor overload. Explicit logical copying is customized only by
the `copy` method (section 6.6).

Declaring `drop` makes the structure Advanced. The `drop` statement
(section 7.6) runs this cleanup early for a local; it is not a call to the
method.

In a virtual `[base]` structure, `drop` may be marked `[virtual]`. Destruction
through a pointer then finds the object's real type (section 4.10.10).

#### 4.6.2 Incomplete and complete types

A structure has one identity from its first declaration. It is incomplete until
its body has been processed and all types held inline are complete. Pointer
fields do not require complete pointees. Method bodies, including later `impl`
bodies, do not determine completion.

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

Before completion, pointers, pointer chains, aliases, and function declarations
taking or returning the type are allowed. A containing inline field or array
waits for its element type to complete. A type containing itself inline,
directly or through arrays or other structures, never completes and is an error.

Names still follow declaration order. Facts needing a complete type can be
checked later: layout, construction, copying, relocation, destruction, pointer
arithmetic, `size_of`, and `align_of`. They are errors if the required type
never completes. An inline method can therefore construct or copy its own type.
A pointer's size and alignment do not depend on the pointee's completeness.

A structure forward declaration may repeat. It has no attributes and no base
clause, and every declaration of the type has the same visibility. Its
definition, if any, is in the same file. An undefined structure remains opaque
and can be used only where an incomplete type suffices, such as behind a
pointer.

#### 4.6.3 Methods and `impl`

Methods can be defined inline or in later `impl` blocks in the same file and
namespace as the structure's definition:

```huc
struct Parser {
    let mut depth: u32;
    fn parse_term(&mut self) -> i32;

    fn parse_expression(&mut self) -> i32 {
        return self.parse_term();
    }
}

impl Parser {
    fn parse_term(&mut self) -> i32 {
        if (self.depth == 0) { return 0; }
        self.depth -= 1;
        return self.parse_expression();
    }
}
```

An `impl` targets a directly named HUC structure, not an alias or foreign type.
It takes no `pub`: all members are public. Several blocks may target the same
structure, sharing one member namespace with its inline members.

The structure must declare `init`, `copy`, and `drop` itself. Those declarations
determine the type's category, copying support, and generated constructors.
An `impl` can supply their bodies, but cannot add a previously undeclared
lifecycle member. Ordinary methods and static functions may instead be both
declared and defined in an `impl`. A virtual method is declared in the
structure too; an `impl` cannot add one (section 4.10.4).

A body-less member declaration needs exactly one definition in an `impl` with
the same signature, unless it is marked `[abstract]`. An abstract declaration
is complete as written: it must not have a body, inline or in an `impl`. An
`[override]` method in a derived structure is a separate declaration with its
own body. `impl` blocks contain definitions, not body-less declarations,
fields, or type attributes. Constructor entries and function attributes go on
the definition; the declaration repeats only `callconv`, and `virtual` or
`override` on a virtual method.

Items are read sequentially. To call a later method, declare it in the
structure. The compiler does not scan ahead for `impl` blocks. Changing a
method's location does not change its runtime semantics. Parameter-to-field
forwarding is not part of this design: passing an Advanced value into an
ordinary by-value parameter and then into a field still relocates it.

#### 4.6.4 Receivers and static functions

A method declares its receiver first, without a type:

| Receiver | Meaning | Parameter-like behavior |
|---|---|---|
| `&self` | Read the caller's object | `T*` |
| `&mut self` | Modify the caller's object | `mut T*` |
| `self` | Own a fixed value | `value: T` |
| `mut self` | Own a mutable value | `mut value: T` |

In every form, `self` names the object, not a pointer. `&self` takes its
address; it gives `mut T*` only with a mutable receiver. `copy self` requests a
copy. Calls such as `object.method()` and `pointer->method()` bind this
receiver.

Borrowed receivers transfer nothing and receive no cleanup on return. They are
not tracked locals. Extracting an Advanced field through `&mut self` is
unchecked pointer extraction; the method must restore the slot or otherwise
arrange valid later use and cleanup. `drop self;` and `forget self;` are errors
for borrowed receivers. Read-only access covers the object's fields, not objects
reached through a writable pointer field: `*self.target = 5` may be valid even
when `self.target = null` is not.

Owned receivers copy existing Basic values and relocate eligible existing
Advanced values. An existing non-relocatable receiver is rejected. A named
Advanced source needs binding `mut`. The parameter has ordinary tracked
cleanup. Explicit `drop`, `forget`, and onward Advanced relocation need
`mut self`; fixed `self` cannot be consumed again.

The receiver binds before ordinary arguments. `x.consume(x.field)` therefore
uses an inactive root in the later argument when the receiver relocates `x`.
A direct-result receiver builds in the parameter's final slot, including for
`[norelocate]`. An existing non-relocatable object cannot transfer into it.
In `x = x.transform()`, an owned receiver transfers `x` during assignment
preparation, so no old value remains to destroy.

Both `p->finish()` and `(*p).finish()` may bind an owned receiver. Basic objects
copy. Relocatable Advanced objects require writable storage and relocate into
the parameter, leaving the source inactive. This is unchecked extraction, not
a tracked transfer of the caller's root. Field and element receivers follow
the same rule. The caller must restore the slot or prevent its later cleanup.
No runtime check is added.

A member function without a receiver is static. It is called as `Type::make()`
and cannot name `self`. Static functions cannot be called through objects;
methods cannot be called through types. They follow the same declaration and
definition rules as other ordinary members. One member name cannot be both a
method and a static function.

Lifecycle members always borrow: `fn init(&mut self, ...)`,
`fn copy(&self) -> T`, and `fn drop(&mut self) -> void`. They cannot be static
or take an owned receiver. `this` stays reserved for a diagnostic suggesting
`self` or `&self`; it is not an expression.

### 4.7 Arrays

#### 4.7.1 Syntax

An array type is a type followed by `[N]`. Array and pointer suffixes can be
mixed, and they read left to right, as `*` does today:

```huc
let mut counts: i32[8];          // 8 i32 values
let mut names: c8*[4];           // 4 pointers to c8
let table: i32[8]* = &counts;    // a pointer to an array of 8 i32 values
let mut grid: f32[4][3];         // 3 arrays, each of 4 f32 values
```

`mut` keeps its current meaning: it applies to the pointee of the last `*` in
the type. So `mut i32*[4]` is an array of four `mut i32*` pointers, and
`mut i32[4]*` is a writable pointer to an array. Parentheses give an inner
pointer its own `mut` (section 4.4).

**Nesting order.** Because suffixes read left to right, `f32[4][3]` is three
rows of four. Indexing still goes outer first: `grid[row][column]`, with
`row < 3` and `column < 4`. The numbers in the type and the index order are
therefore reversed, unlike C's `float grid[3][4]`. This is the cost of keeping
one reading direction for every suffix.

**Count.** `N` is a positive integer literal. Zero is an error, and the
whole layout must fit the target. Layout queries remain ordinary expressions;
they are not allowed in an array count or an attribute argument.

The [grammar](huc0.ebnf) defines array suffixes and array literals. Attribute
lists start after keywords, so an array literal starting with `[` is
unambiguous.

#### 4.7.2 Layout

`T[N]` stores `N` values of `T` with no gaps beyond `T`'s own padding:

- `size_of<T[N]>()` is `N * size_of<T>()`;
- `align_of<T[N]>()` is `align_of<T>()`.

`T` must be a complete runtime object type. The total size must fit `usize`
and the target object-size limits; invalid or recursive layouts are errors.

#### 4.7.3 Category

`T[N]` is Basic when `T` is Basic, and Advanced when `T` is Advanced.

#### 4.7.4 Indexing and addresses

`a[i]` on an array place is the place of element `i`. The index may have any
integer type. Indexing is unchecked: `i` must be at least `0` and less than
`N`, so `a[N]` is undefined behavior. Use `&a[0] + N` for a one-past-the-end
pointer. An array does not convert to a pointer implicitly: `&a` is a
`T[N]*`, and `&a[0]` is a `T*`.

A constant index that is out of range, such as `a[5]` on an `i32[4]`, should
get a warning. It is not a required error.

#### 4.7.5 Array literals

```huc
let primes: i32[4] = [2, 3, 5, 7];
let mut files: File[2] = [File(first), File(second)];
```

An array literal is nonempty and lists every element, with an optional
trailing comma. It is contextual with a default type,
like a numeric literal (section 5.2.1):

- **With a destination of array type**, the literal takes that type, and the
  count must equal `N`. The destination can be anything that gives a numeric
  literal its type: an initialization, assignment, argument, `return`,
  `construct_at` value, or an element of an enclosing literal.
- **Without one**, the literal takes its own type, `T[N]`, where `N` is the
  number of elements. `T` comes from the elements as if they were the
  operands of one operator (section 5.2.1, rule 1): typed elements must have
  the same type, or numeric types with a common type (section 5.2.1), and
  literal elements take that type. If every element is literal-only, they
  get the numeric default. A nested literal gets its own type first. With a
  known destination, its element type supplies context recursively, including
  through `?:`.

```huc
let a: u8[3] = [1, 2, 3];          // destination: u8[3]
let b: i32[3] = [1, 2, 3];
let c: u16[2] = [x, 1];           // x: u16
let d: i32[2][2] = [[1, 2], [3, 4]];
let e: File[2] = [File(p), File(q)];
```

The same context also reaches the arms of `?:`.
There is no `T[N](...)` form and no fill form such as `[0; 1024]`. A
non-array destination, wrong element count, incompatible element initializer,
or lack of a common element type is a diagnostic.

Once its type is known, element `i` is initialized as if by
`let element: T = expression`, with slot `i` of the literal's storage as its
storage. In a direct-result position, that storage is the destination.

- **Initialization** builds each element directly in its slot, left to right,
  wherever `T(arguments)` already builds directly in its destination.
- **Advanced assignment** follows destroy-first assignment (section 6.3) with
  the whole array as the destination: prepare the inputs of every element left
  to right, destroy the old elements in decreasing index order, then build the
  new elements directly in their slots in increasing index order. Separate
  passes let the right-hand side see the old array, while destruction stays
  the reverse of construction.
- **Basic assignment** is ordinary Basic assignment: the whole replacement is
  evaluated before it is stored, so `a = [a[1], a[0]]` swaps two `i32` values.

#### 4.7.6 Default construction

Default-initializing `T[N]` default-initializes each element in increasing
index order. It is valid when the element type can be default-initialized. An
omitted mutable array uses it, and wherever the spec requires `T()`, an array
type meets that requirement through it. No source spelling such as
`File[2]()` is added.

#### 4.7.7 Destruction and `copy`

- An Advanced array destroys its elements in decreasing index order.
- `copy a` on an Advanced array requires each element to support `copy` and
  copies each element directly into the destination's matching slot, in
  increasing index order. In `b = copy a`, the old elements of `b` are
  destroyed in decreasing order first, as for literal assignment.

Everything else follows from the array's category, and element places follow
the existing rules for direct moves and `take` (section 6.4, section 6.6.1).

#### 4.7.8 Layout attributes

The explicit alignment of the element type counts toward a `pack` check
(section 4.9.5). An under-aligned array field makes its elements under-aligned
too.

#### 4.7.9 C interop

- A fixed C array field maps to `T[N]`. Map nested types recursively: C
  `float m[3][4]` has HUC type `f32[4][3]`, with the same three rows of four
  and `[row][column]` indexing.
- C never passes arrays by value, and HUC arrays do not decay. Pass `&a[0]` to
  a C element-pointer parameter, or `&a` to a matching pointer-to-array
  parameter ([C integration](c-integration.md), section 4.1).

Raw-pointer indexing remains unchecked. Slices, growable containers, and
additional matrix or multidimensional-view operations remain library designs.

### 4.8 Type aliases

```huc
type Size = usize;
```

An alias is another name for the same type, not a new type.

### 4.9 Attributes

An attribute tells the compiler something about a declaration or a statement:
its layout, how to optimize it, or how to call it. Attributes use one syntax
everywhere. Only the built-in attributes of section 4.9.4 exist; HUC has no
user-defined attributes (section 11).

#### 4.9.1 Syntax

An attribute list is written in brackets directly after a declaration or
statement keyword:

```huc
struct [align(64)] Cat { ... }
struct [pack(1)] Header { ... }
pub struct [align(64)] Slot { ... }         // pub stays first

fn [inline] add(a: i32, b: i32) -> i32 { ... }
fn [cold] fail(code: i32) -> never { ... }
fn [callconv(gpu_kernel), launch_bounds(256)] saxpy(...) -> void { ... }

let [align(64)] mut counter: u64;           // a global, field, or local

if [unlikely] (err != 0) { ... } else { ... }
while [likely] (more) { ... }
for [unroll(4)] (let mut i: usize = 0; i < n; i += 1) { ... }
```

These keywords take a list: `struct`, `fn`, and `let` for declarations, and
`if`, `else`, `while`, and `for` for statements. A constructor takes it after
`fn`: `fn [inline] init(...)`. A C declaration is C text, so it takes no HUC
attribute list; Clang supplies its C attributes (section 9).

A parameter has no keyword, so its list comes before the parameter:

```huc
fn copy_bytes([noalias] dst: mut u8*, [noalias] src: u8*, count: usize) -> void {
    for (let mut index: usize = 0; index < count; index += 1) {
        dst[index] = src[index];
    }
}
```

`module`, `import`, `type`, and `return` take no list.

An attribute is a name, such as `inline`, or a name with arguments, such as
`align(64)`. The list is never empty. Attribute names form their own small
namespace and are recognized only inside an attribute list, so a function
named `inline` or `cold` does not clash with them.

The list sits after the keyword so that every attribute has one position, and
the keyword already says what kind of declaration or statement it modifies.
Brackets keep it apart from the parentheses of a condition or a parameter list.

#### 4.9.2 Arguments

Each attribute defines the kind of each argument:

- **Integer.** The argument is an integer literal.
- **Option.** The argument is one name from a fixed list that the attribute
  defines, such as `gpu_kernel` in `callconv(gpu_kernel)`. It is not looked up
  as a variable or type.

An integer argument may have any integer type. Its value is checked against
the attribute's range, in HUC, before anything reaches LLVM. A value outside
the range is a diagnostic:

| Attribute | Valid values |
|---|---|
| `align(N)` | A power of two, at least the natural alignment, and at most the target's largest supported alignment |
| `pack(N)` | A power of two, at least 1; a value at or above every field's alignment has no effect |
| `bits(N)` | For a named integer field, 1 through the field type's width in bits; for a named `bool` field, exactly 1; for an unnamed field, 0 through the field type's width |
| `unroll(N)` | At least 1, and at most `2^32 - 1`; `unroll(1)` means "do not unroll" |
| `launch_bounds(N, M, K)` | `N` at least 1, and at most the target's largest GPU block size; `M` and `K` 0 or more, where 0 means no hint, as if the argument were left out. `launch_bounds(256, 0, 4)` sets only `N` and `K`. |

#### 4.9.3 Rules

- **Unknown names are errors.** A misspelled attribute is a diagnostic. It is
  never ignored.
- **Placement is checked.** Each attribute states what it may apply to.
  `if [align(8)] (x)` is a diagnostic.
- **Conflicts are checked.** `fn [inline, noinline]` is a diagnostic, and so is
  the same attribute given twice.
- **Hints are hints.** `cold`, `likely`, `unlikely`, and `unroll` never change
  what a program means. `align`, `pack`, `bits`, `callconv`, `export`,
  `nocopy`, `norelocate`, `base`, `virtual`, `abstract`, and `override` do,
  so they are part of the declaration's type or signature.

#### 4.9.4 Built-in attributes

| Attribute | Applies to | Meaning | LLVM mapping |
|---|---|---|---|
| `nozero` | Scalar or scalar-array `let` | Leave omitted scalar defaults unwritten (section 4.9.8) | Omit default stores |
| `nocopy` | `struct` | Forbid `copy`; the type is Advanced (section 6.6) | None |
| `norelocate` | `struct` | Forbid relocation; the type is Advanced (section 6.13) | None |
| `base` | `struct` | Other structures can derive from it (section 4.10.1) | None |
| `virtual` | `struct` with no base | Start a virtual hierarchy: a hidden pointer, and virtual methods (section 4.10.1) | A pointer at offset 0, and one read-only table for each structure |
| `virtual`, `abstract`, `override` | Method of a virtual structure | Add a virtual method, add one with no body, or replace an inherited one (section 4.10.4) | A table entry |
| `virtual` | `drop` of a virtual `[base]` structure | Make destruction through a pointer dynamic (section 4.10.10) | A table entry for the whole-object cleanup |
| `align(N)` | `struct`, `let` | Raise alignment to `N` (section 4.9.5) | Type layout; `align` on globals, allocas, and fields |
| `pack(N)` | `struct` | Cap field alignment at `N`, like C's `#pragma pack(N)` (section 4.9.5) | Explicit field offsets in a packed struct type |
| `bits(N)` | Field | Store an integer field in `N` bits, like C's `: N` (section 4.9.6) | Shifts and masks on the bytes of its run of bit-fields |
| `inline` | `fn` | Inline every direct call (section 4.9.7) | `alwaysinline` |
| `noinline` | `fn` | Never inline | `noinline` |
| `cold` | `fn` | Rarely called | `cold` |
| `likely`, `unlikely` | `if`, `else`, `while`, `for` | Branch probability | `llvm.expect` or branch weights |
| `unroll(N)` | `while`, `for` | Unroll the loop `N` times | `llvm.loop.unroll.count` |
| `noalias` | Pointer parameter | Memory reached through the pointer is not reached through other pointers during the call (section 4.9.7) | `noalias` |
| `callconv(option)` | `fn` | Calling convention: `c` or `gpu_kernel` (section 4.9.7) | The target's C ABI; `ptx_kernel` or `amdgpu_kernel` |
| `export` | `fn` with `callconv(c)` | Give the function its declared name as a C name (section 4.9.7) | External linkage under the C symbol |
| `launch_bounds(N)`, `launch_bounds(N, M)`, `launch_bounds(N, M, K)` | `fn` with `callconv(gpu_kernel)` | As in CUDA's `__launch_bounds__` (section 4.9.7) | NVPTX `maxntid`, `minctasm`, `maxclusterrank`; AMDGPU `amdgpu-flat-work-group-size` of `1,N` |

`if [likely] (c)` means `c` is expected to be true, and `if [unlikely] (c)`
means it is expected to be false. A hint on the other branch is written on
`else`: `else [likely] { ... }`. For `while` and `for`, the hint applies to the
loop condition.

A function without `callconv` uses HUC's own convention. `callconv(c)` gives a
function the target's C ABI, so that C can call it through a function pointer.
`export` also gives it a C name. The compiler generates no adapters
([C integration](c-integration.md), sections 6.2 to 6.4).

#### 4.9.5 Alignment and packing

**`align(N)`.** `N` must not be smaller than the natural alignment; `align`
never lowers alignment.

- On a `struct`, it changes the type. Every value of the type is aligned to
  `N`, wherever it is stored, and the type's size is rounded up to a multiple
  of `N`. `align_of` and `size_of` report the new values.
- On a `let` global or local, it changes only that variable's storage. The
  type does not change.
- On a field, it changes only that field's offset. Because the field's
  alignment rises, the containing struct's alignment rises with it.

**`pack(N)`.** A field's *required alignment* is the larger of its type's
alignment and the field's own `align` value, if it has one. Its alignment in
the packed struct is the smaller of its required alignment and `N`. Fields are
laid out in declaration order using those alignments. The struct's alignment
is the largest field alignment after the cap, and its size is rounded up to
that. In `struct [pack(8)] R { let tag: u8; let [align(8)] value: u8; }`,
`value` is at offset 8. When `pack` and `align` both appear on a struct, the
cap is applied first, and then `align` raises the struct's own alignment.

`pack` never lowers an alignment that `align` asked for, even through nesting.
A type's *explicit alignment* is the largest of:

- the `align` value on the type itself;
- the `align` value on any of its fields;
- the explicit alignment of the type of any inline field, including the
  element type of an array.

Pointer fields do not count, because the pointee is not stored inline. If a
field's own `align` value or its type's explicit alignment is larger than `N`,
that is a diagnostic:

```huc
struct [align(64)] Value {
    let number: u64;
}

struct Wrapper {
    let value: Value;     // Wrapper's explicit alignment is 64
}

struct [pack(1)] Record {
    let tag: u8;
    let direct: Value;    // diagnostic: Value would sit at offset 1
    let wrapped: Wrapper; // diagnostic: the Value inside would too
}
```

Ordinary natural alignment is not protected. A plain `u64` field in a
`pack(1)` struct is allowed and becomes under-aligned.

A field is *under-aligned* when its alignment after the cap is smaller than its
type's alignment. Reading and writing an under-aligned field by name is
allowed; the compiler emits unaligned loads and stores. Forming its address is
a diagnostic. That includes `&` on the field or on anything inside it, and
calling a method on it. Copy the value into a local first.

The compiler would also need the field's address to run a constructor or a
destructor on it, so two more rules apply:

- **The field's type must be Basic.** An Advanced type is a diagnostic. A Basic
  type has no `drop`, so no destructor needs the field's address.
- **No `init` may run on the field.** Guaranteed destination construction
  (section 4.6) lets `init` observe its final `&self` address, and an
  under-aligned field cannot provide an aligned one. Any construction of the
  field that runs an `init` is a diagnostic. That includes a constructor
  expression in its initializer entry, default initialization that calls
  `init`, and an `init` of any struct nested inside the field. Construct the
  value in an aligned local, then copy it in:

```huc
struct [pack(1)] Record {
    let tag: u8;
    let point: Point;              // under-aligned; Point has an init

    fn init(&mut self, tag: u8, point: Point) : tag = tag, point = point {}
}

fn make_record() -> Record {
    let p: Point = Point(1, 2);    // init runs at an aligned address
    return Record(7, p);           // plain field-by-field copy into point
}
```

`pack` is a diagnostic on a structure that is a base or has one
(section 4.10.1).

There is no file-wide packing setting. Each struct states its own `pack`.

#### 4.9.6 Bit-fields

`bits(N)` applies to a field. The field stores only `N` bits, and neighboring
bit-fields share storage units, as in C:

```huc
struct Flags {
    let [bits(3)] mut mode: u32;
    let [bits(1)] mut ready: bool;
    let [bits(4)] _: u32;          // unnamed padding
    let [bits(6)] mut count: i32;
}
```

- **Types.** The field's type must be a built-in signed or unsigned integer
  type, or `bool`. Character types, pointers, floating-point types, and
  structures are diagnostics. The field's type stays `u32`; `bits` does not
  create a 3-bit type.
- **Unnamed fields.** A field named `_` is padding. It introduces no name and
  is never initialized, read, or assigned, so a fixed `_` field needs no
  initializer. Its bits have no promised value. One structure may have several
  `_` fields (section 3). `[bits(0)] _` moves the next field to a new storage
  unit, using the target's C rule for where that unit starts.
- **Reading.** A read produces a value of the field's type. An unsigned field
  is zero-extended, and a signed field is sign-extended.
- **Writing.** The value must first be valid for the field's type under the
  normal assignment rules. Then its low `N` bits are stored. Storing `10` in an
  unsigned 3-bit field gives `2`; storing `7` in a signed 3-bit field gives
  `-1`. C++ leaves this result implementation-defined; HUC defines it, and it
  matches what GCC and Clang do. Compound assignment computes in the field's
  type, then stores the low `N` bits. Constructors and default initialization
  use the same store rule.
- **No address.** `&flags->mode` is a diagnostic, even when `N` equals the
  type's full width. Copy the value into a local, pass the local's address, and
  write the result back. The compiler never inserts that copy silently.
- **Not atomic.** A *run* is a sequence of adjacent bit-fields with no plain
  field or `[bits(0)] _` between them. An access touches only the bytes that
  hold part of its run. A store keeps the other bit-fields there and never
  touches a plain field. Two threads that write different bit-fields in the
  same run race (section 8.3). Bit-fields are not a safe way to access device
  registers.
- **Other attributes.** `align` on a bit-field is a diagnostic, as `alignas` on
  a bit-field is in C++.
- **Layout.** Bit-fields are placed in storage units by the target's C rules,
  including in structures with `pack`. A HUC structure with bit-fields can
  therefore mirror a C structure on the same target. The layout is not a
  portable wire format: it depends on the target and its byte order.

The compiler does not reimplement each target's bit-field rules. For a
structure with any `bits` field, it builds a layout-only record in Clang and
reads Clang's record layout. A bit-field uses its corresponding C integer
type, because that type affects placement. Other built-in fields use their
corresponding target C types where available. Concrete HUC structures and
arrays use record or array descriptions of their layout; their methods,
construction, and cleanup are not translated to C.

These descriptions must preserve natural type alignment separately from
explicit alignment on types and fields, including through nested records.
Replacing every ordinary field with an explicitly aligned byte array is not
valid: on the Microsoft ABI, explicit alignment can survive a packing cap
that would lower natural alignment. Matching a field's size and alignment
before packing is therefore not enough.

Apply `pack(N)` as Clang's maximum field alignment, and add an explicit
alignment only where the HUC layout has one. The record description must
preserve field offsets, bit positions, size, alignment, and the way the type
is aligned when nested in another record. An implementation that cannot
represent a layout exactly must diagnose that unsupported case, not silently
approximate it. Structures without `bits` use section 4.9.5. Reusing Clang
does not bypass HUC's alignment and under-aligned-field checks.

#### 4.9.7 Function and parameter attributes

**`inline`.** Every direct call to the function is inlined. A call that cannot
be inlined is a diagnostic, not a silent fallback. Examples are a call cycle
made only of `inline` functions and a declaration with no body.

**`noalias`.** Applies to a pointer parameter. While the call runs, memory that
is read or written through this parameter, or through a pointer derived from
it, is not also accessed through a pointer that was not derived from it. The
rule covers only memory that is modified during the call, by any means; memory
that nothing modifies may be read through any pointer. Breaking the rule is
undefined behavior. This is LLVM's `noalias` rule, and it is close to C's
`restrict`.

**`callconv(c)`.** The function uses the target's C ABI. C can call it through
a matching function pointer, and HUC code calls it directly. It applies to a
module-scope free function other than `main`, with the small signature set of
[C integration](c-integration.md), section 6.2. Naming an unmarked function
where C expects a function pointer is a diagnostic.

**`export`.** Gives a `callconv(c)` function external linkage under its
declared name, as a C name, so that C can call it by name. The name must be
unique in the whole program and must not be a C keyword. Without `export`, a
`callconv(c)` function has no C name (C integration section 6.4).

**`callconv(gpu_kernel)`.** A function without `callconv` uses HUC's own calling
convention. `gpu_kernel` marks a GPU entry point. It lowers to `ptx_kernel` on
NVPTX and `amdgpu_kernel` on AMDGPU, and it is a diagnostic on any other
target. A `gpu_kernel` function returns `void` and cannot be called directly
from HUC code; it is started through the GPU library's launch call.

**`launch_bounds`.** Its arguments follow CUDA's `__launch_bounds__` and are of
two kinds:

- **`N` and `K` are limits.** The compiler may optimize on the promise that no
  launch uses more than `N` threads per block, or more than `K` blocks per
  thread-block cluster. A launch that breaks either limit fails, and the GPU
  library reports the error.
- **`M` is a hint.** It asks the compiler to allow at least `M` blocks to run
  at once on each multiprocessor, which guides NVIDIA's register allocation.
  AMDGPU has no equivalent, so it has no effect there.

Thread-block clusters exist only on NVIDIA Hopper (`sm_90`) and later. On a
target without clusters, no launch can exceed `K`, so a positive `K` has no
effect. LLVM's `maxclusterrank` is emitted only for targets with clusters.

#### 4.9.8 Skipping scalar defaults

`[nozero]` applies to a `let` of scalar type or an array of scalars,
including nested arrays. Scalars are integers, floating types, `bool`,
`c8`, and raw pointers. Other types are a diagnostic. It does not change
the type or its Basic/Advanced category.

When an initializer is omitted where omission is allowed, leave the scalar
bytes unwritten instead of zero-initializing them. Explicit declaration or
constructor-entry initializers still run normally. This attribute does not
remove a fixed binding's obligation to be initialized. It does not suppress
any user-written constructor.

```huc
let [nozero] mut buffer: u8[65536];
let count: isize = read(descriptor, &buffer[0], 65536);

struct Packet {
    let mut length: usize;
    let [nozero] mut payload: u8[1500];
    fn init(&mut self) {
        // length is zero-initialized; payload remains unwritten.
    }
}
```

Reading an unwritten scalar value is undefined behavior. Copying or relocating
a structure or array as a whole may carry unwritten bytes without reading
them as scalar values; a half-filled buffer may therefore be transferred.

### 4.10 Inheritance and virtual methods

A structure may have one base, and it may have virtual methods. The aim is
most of the benefit of C++ inheritance for a small part of its rules. Whatever
is complicated in C++ and rarely needed is left out (section 4.10.12).

```huc
module shapes;

extern "C" {
    #include <stdio.h>
}

struct [virtual] Shape {
    let name: c8*;

    fn [abstract] area(&self) -> f64;

    fn [virtual] describe(&self) -> void {
        c::printf("%s with area %f\n", self.name, self.area());
    }
}

struct Circle : Shape {
    let radius: f64;

    fn init(&mut self, radius: f64) : base = Shape("circle"), radius = radius {
    }

    fn [override] area(&self) -> f64 {
        return 3.14159 * self.radius * self.radius;
    }
}

fn report(shape: Shape*) -> void {
    shape->describe(); // Reaches Circle's area through the object's table.
}

fn main() -> i32 {
    let circle: Circle = Circle(2.0);
    report(&circle);   // Circle* converts to Shape*.
    return 0;
}
```

The design has nine rules:

1. **One base.** `struct Circle : Shape` gives `Circle` every member of
   `Shape`. A structure has at most one base.
2. **Bases are marked.** Only a structure marked `[base]` or `[virtual]` can
   be a base. Every other structure is a leaf: nothing can derive from it.
3. **The base is the first part.** A derived object starts with its base part.
   That part is the member `base`.
4. **Virtual structures are marked.** `struct [virtual] Shape` gives `Shape` a
   hidden pointer, and it lets `Shape` and the structures derived from it
   have virtual methods. A hierarchy without the mark is plain: it has no
   hidden pointer and no virtual methods, and it costs nothing.
5. **Virtual methods are marked.** `[virtual]` adds a virtual method,
   `[abstract]` adds one with no body, and `[override]` replaces an inherited
   one. Other methods are not virtual.
6. **Pointers convert up by themselves; values need a cast.** A pointer to a
   derived structure converts to a pointer to its base, at no cost. A value
   is converted with `as<Base>(value)`: a Basic value is copied, and an
   Advanced object is used up after its derived part is cleaned up.
7. **Slicing is allowed and unchecked.** A whole-value operation through a
   pointer to a `[base]` structure acts on the base part. The compiler does
   not check whether the object is a derived one. That is the programmer's
   job, as with other pointer hazards in HUC.
8. **Destruction is dynamic only on request.** `destruct_at` through a base
   pointer destroys the base part. When a virtual structure marks its `drop`
   as `[virtual]` too, it destroys the whole object.
9. **Construction goes base first, and destruction goes derived first.** While
   a structure's `init` or `drop` runs, virtual calls reach that structure's
   own methods.

**Cost.** Nothing is paid for unless the program asks for it:

- **A plain hierarchy pays nothing.** It has no hidden pointer and no table.
  Deriving only adds fields.
- **A virtual structure holds one hidden pointer** and has one read-only
  table. The structures derived from it share that pointer (section 4.10.3).
- A dispatched call costs two loads and an indirect call. A call on an object
  whose type is known exactly is a direct call (section 4.10.5).
- Converting a pointer up costs nothing.
- **Destruction through a pointer is a direct call**, in a virtual hierarchy
  too. It is a dispatched call only where a `drop` was marked `[virtual]`
  (section 4.10.10).
- In a virtual hierarchy, taking a base value out of a derived object can
  need one store, to set the value's hidden pointer. Replacing a live base
  part can need one load and one store, to keep the object's hidden pointer
  (section 4.10.7).
- Converting a value up copies the base part, and stores one pointer when the
  base is virtual. For an Advanced value it also runs the cleanup of the
  derived part, which a correct program has to run anyway (section 4.10.8).

#### 4.10.1 `[base]` and `[virtual]`

Two structure attributes mark a base:

| Attribute | Meaning | Cost |
|---|---|---|
| `[base]` | Other structures can derive from this one | None |
| `[virtual]` | The same, and the structure starts a virtual hierarchy | One hidden pointer in each object |

- **`[base]` adds nothing.** It gives no hidden pointer and no table, and it
  does not change how the structure is destroyed.
- **`[virtual]` implies `[base]`.** It also gives the structure a hidden
  pointer (section 4.10.3), and it lets the structure and every structure
  derived from it declare virtual methods (section 4.10.4). Writing both
  attributes is a diagnostic, like the same attribute given twice.
- **The first structure of a chain decides.** `[virtual]` is written only on
  a structure with no base. A structure derived from a virtual structure is
  virtual too, and it shares the hidden pointer. A structure derived from a
  plain structure is plain, and it cannot be marked `[virtual]`.

Section 4.10 uses three terms for them:

- A *virtual structure* is one marked `[virtual]`, or derived from one.
- Every other structure is *plain*.
- A *`[base]` structure* is any structure that can be a base, whether it is
  marked `[base]` or `[virtual]`.

A structure with neither attribute is a *leaf*. Nothing can derive from a
leaf, so a pointer to a leaf always points to exactly that type. A structure
without a base and without these attributes is a plain leaf, and nothing in
section 4.10 changes it.

A derived structure is a leaf too, unless it is marked `[base]`:

```huc
struct [base] Point2 { ... }          // a plain base
struct Point3 : Point2 { ... }        // a plain leaf

struct [virtual] Shape { ... }        // a virtual base
struct [base] Polygon : Shape { ... } // virtual, and a base for others
struct Square : Polygon { ... }       // a virtual leaf
```

**Two differences from C++.**

- In C++, every class can be a base unless it is marked `final`. HUC marks
  bases instead. An ordinary structure can then never be sliced
  (section 4.10.7), and calls through a pointer to a leaf stay direct.
- In C++, a class becomes virtual without a mark, when it declares its first
  virtual function. HUC asks for the mark, so the first line of a structure
  tells whether its objects hold a hidden pointer.

**Why the first structure decides.** A plain base under a virtual structure
is left out at first:

- The hidden pointer could not be first in the object. C++ allows this case
  and puts the pointer first, so it moves the base part: converting such a
  pointer up changes the address. Without this case, the hidden pointer and
  the base part are both at offset 0.
- A pointer to the plain base could not find the object's real type. It
  would always act on the plain part only.
- Allowing it later breaks no program (section 4.10.12).

When virtual structures must derive from a base, make that base virtual. They
share its pointer, so they pay nothing extra. Its other derived structures
then carry the pointer too. Another way is to hold the plain structure as a
field.

**`pack` is not allowed in a hierarchy at first.** It is a diagnostic on a
structure marked `[base]` or `[virtual]`, and on a structure with a base,
including a leaf. A derived object must always satisfy its base's alignment:
converting its pointer up must give a usable pointer, not just the same
address. A packed plain base, and a chain in which every structure is packed
alike, would satisfy that too. They are left for later (section 4.10.12).

#### 4.10.2 The base clause and inherited members

Write the base after the structure's name: `struct Circle : Shape { ... }`.

- The base must be a complete structure marked `[base]` or `[virtual]`. It is
  declared earlier, and it is visible in this file. A type alias of such a
  structure is allowed.
- A structure has at most one base, and it cannot derive from itself, directly
  or through other structures.
- A base from another module must be `pub`, like any name used from another
  file.
- A forward declaration has no base clause and no attributes: `struct Circle;`.
  Converting `Circle*` to `Shape*` needs the complete `Circle`.
- A C type cannot be a base. A derived structure has no C representation, like
  every HUC structure.

**Members.** A derived structure has all fields, methods, and static functions
of its base, as if they were its own: `circle.name` and `circle.describe()`.
Inside a method they are reached through `self` as usual: `self.name`.

One kind of method is an exception: a method with an owned receiver, `self` or
`mut self`. It takes a whole value of the structure that declares it, so a
call on a derived object needs a conversion: `as<Base>(derived).consume()`
(section 4.10.8). A base method that only reads its object should take
`&self`. It then works on every derived object, with no cast and no copy.

Names cannot be hidden. Declaring a member with the name of an inherited member
is an error. The one exception is a method marked `[override]`
(section 4.10.4). C++ allows hiding, which is a common source of mistakes.

`init`, `copy`, and `drop` are not inherited. Each structure has its own
(sections 4.10.9 to 4.10.11).

**The `base` member.** The base part itself is the member `base`:
`circle.base` is the `Shape` part of `circle`. It has four uses:

- the `base` entry of an `init` (section 4.10.9);
- a call to the base's own version of a method (section 4.10.5);
- `&circle.base`, which is the same pointer as `&circle` converted to `Shape*`;
- reading or writing the base part as a whole value, which slices
  (section 4.10.7).

A `[base]` structure and a structure with a base cannot declare a member named
`base`.

#### 4.10.3 Layout

A derived structure is laid out as if its base were its first field. So the
base part is at offset 0, and the structure's own fields follow under the usual
rules.

A plain hierarchy has no hidden pointer anywhere:

```huc
struct [base] Point2 {
    let x: f32;
    let y: f32;
}

struct Point3 : Point2 {
    let z: f32;
}
```

`Point2` takes 8 bytes and `Point3` takes 12, exactly as if `Point3` held a
`Point2` as its first field. Both are Basic. No table exists, and no code runs
for them that would not run for structures without a base.

A structure marked `[virtual]` starts with one hidden pointer, before its
first field. The structures derived from it share that pointer and add none.
So in a virtual hierarchy the hidden pointer is always at offset 0. It points
to the table of the object's structure, and code cannot name it or the table.

`size_of` and `align_of` include the hidden pointer. On a 64-bit target, a
virtual structure with one pointer field takes 16 bytes, and a derived
structure that adds an `f64` takes 24. C++ lays out the matching classes in
the same way.

#### 4.10.4 Virtual methods

| Attribute | Meaning | Body |
|---|---|---|
| `[virtual]` | Adds a new virtual method | Required |
| `[abstract]` | Adds a new virtual method that this structure does not implement | None |
| `[override]` | Replaces an inherited virtual method | Required |

- A method without one of these attributes is not virtual, as in C++. A call to
  it never dispatches.
- All three are allowed only in a virtual structure (section 4.10.1). In a
  plain structure they are errors: it has no table.
- `[virtual]` and `[abstract]` also need a `[base]` structure. In a leaf they
  would be useless, because nothing can override them.
- `[override]` is required to override. The method must have the same name,
  receiver, parameter types, and result type as an inherited virtual method.
  Result types are not covariant. An `[override]` that matches nothing is an
  error. So is a method that has the name of an inherited virtual method but no
  `[override]`.
- A method that overrides stays virtual in further derived structures.
- A virtual method takes `&self` or `&mut self`. It cannot take an owned
  receiver, and it cannot be a static function, `init`, or `copy`.
- `drop` is a special case. It may be marked `[virtual]`, which makes
  destruction through a pointer dynamic (section 4.10.10). It is never
  `[abstract]` or `[override]`.

**Abstract structures.** A structure is *abstract* when it has an abstract
method that it has not overridden, whether its own or an inherited one. An
abstract structure:

- must be a `[base]` structure. So a leaf that forgets to override an abstract
  method is an error at its own definition;
- cannot be the type of a local, parameter, result, field, or array element;
- cannot be constructed with `Shape(...)`, except in the `base` entry of a
  derived structure's `init` (section 4.10.9);
- can be pointed to, and `size_of<Shape>()` works.

**Declarations and `impl`.** The structure body alone decides the table of
virtual methods, as it alone decides `init`, `copy`, and `drop`
(section 4.6.3). The hidden pointer does not depend on the body: the
structure's `[virtual]` attribute decides it.

- Every `[virtual]`, `[abstract]`, and `[override]` method is declared in the
  structure body. An `impl` cannot add one.
- The body of a `[virtual]` or `[override]` method may be inline, or in an
  `impl` in the same file. Its definition in the `impl` repeats the attribute,
  as for `callconv`. The same holds for a `drop` marked `[virtual]`. An
  `[abstract]` method has no such definition (section 4.6.3).

#### 4.10.5 Which calls dispatch

A call to a virtual method dispatches only when the object's type is not known
exactly. A place is *exact* when its dynamic type must equal its declared type:

- a local, parameter, field, or array element whose declared type is a
  structure;
- a temporary, such as a call result;
- `*p`, `p->`, and `p[i]` when `p` points to a leaf structure;
- `self` in a method of a leaf structure, and an owned `self` in any method.

These places are *inexact*, because the object may be a derived one:

- `*p`, `p->`, and `p[i]` when `p` points to a `[base]` structure;
- a borrowed `self` in a method of a `[base]` structure.

A virtual call on an exact place is a direct call. A virtual call on an inexact
place goes through the object's table. Both reach the same method; the rule
only says when the indirect call is skipped. Because leaves are the default,
most calls through pointers stay direct. An implementation may also turn a
dispatched call into a direct call when it can prove the dynamic type. That
changes no behavior.

A field is exact even when its object is not: in `shape->origin.length()`, the
field `origin` is exactly its declared type.

**Calling the base's own version.** `self.base.describe()` calls `Shape`'s own
`describe`, with no dispatch. An overriding method uses it to extend what it
inherited:

```huc
struct Circle : Shape {
    // ...
    fn [override] describe(&self) -> void {
        self.base.describe(); // Shape's version.
        c::printf("radius %f\n", self.radius);
    }
}
```

A call through `base` always binds to the base structure's own version of the
method, or to the nearest version that the base inherited. If the method is
abstract there, the call is an error. This is `Shape::describe()` in C++ and
`base.describe()` in C#.

By contrast, `(&self.base)->describe()` is an ordinary call through a `Shape*`,
so it dispatches.

#### 4.10.6 Converting pointers

The examples in sections 4.10.6 to 4.10.8 use a virtual base that is not
abstract:

```huc
struct [virtual] Account {
    let mut balance: i64;

    fn [virtual] fee(&self) -> i64 { return 0; }
}

struct Savings : Account {
    let rate: i64;

    fn init(&mut self, balance: i64, rate: i64)
        : base = Account(balance), rate = rate {
    }

    fn [override] fee(&self) -> i64 { return 1; }
}
```

**Converting up.** A pointer to a derived structure converts implicitly to a
pointer to any of its bases:

| From | To |
|---|---|
| `Savings*` | `Account*` |
| `mut Savings*` | `mut Account*` or `Account*` |

- It applies wherever a pointer is bound to a destination with a declared type:
  initialization, assignment, argument passing, return, and a method receiver.
  `==` and `!=` may also compare a pointer with a pointer to one of its bases.
- It never adds `mut`.
- It costs nothing. The base part is at offset 0, so the address does not
  change, and null stays null.
- It applies to one pointer level only. `Savings**` does not convert to
  `Account**`: storing an `Account*` through the result would make the first
  pointer wrong.
- It is for pointers only. To make a base value from a whole derived value,
  write `as<Base>(value)` (section 4.10.8).
- Among constructor overloads, it ranks with the permission-dropping pointer
  conversion (section 7.5). A tie is a diagnostic.

**Converting down.** `ptr_as<mut Savings*>(account)` converts a base pointer
to a derived pointer. Like every `ptr_as`, it is unchecked: if the object is
not a `Savings`, using the result is undefined behavior. The address does not
change.

There is no checked conversion and no run-time type information
(section 4.10.12). A program that must ask an object for its type adds a
virtual method:

```huc
let savings_kind: i32 = 1;

struct [virtual] Account {
    // ...
    fn [virtual] kind(&self) -> i32 { return 0; }
}

fn rate_of(account: Account*) -> i64 {
    if (account->kind() == savings_kind) {
        return ptr_as<Savings*>(account)->rate;
    }
    return 0;
}
```

**Arrays and pointer arithmetic.** `Account[4]` holds four objects that are
exactly `Account`. Pointer arithmetic on an `Account*` uses
`size_of<Account>()`, so it is valid only inside an array of exact `Account`
objects. Stepping an `Account*` through an array of `Savings` is undefined
behavior, as in C++. Each element of a `Savings` array can still be converted
up on its own: `&items[2]` converts to `Account*`.

#### 4.10.7 Slicing

Slicing means treating a derived object as if it were only its base part. HUC
allows it and does not check it, for two reasons:

- **HUC is unchecked by design.** A pointer may already be null or dangling,
  and moving a field out of an object through a pointer is already the
  programmer's responsibility. A well-typed program is not rejected for such a
  hazard (section 6.4).
- **A compile-time rule would reject correct code.** A pointer to a `[base]`
  structure often points to exactly that structure: an element of
  `Account[4]`, or an element that a container moves.

**What a whole-value operation does.** On an inexact place (section 4.10.5),
and on a `base` part, a whole-value operation acts on the base part of the
object: the `Account` fields. In a virtual hierarchy, two rules say what
happens to the hidden pointer:

- **Building a value sets the hidden pointer of the structure being built.**
- **Assigning to a live base part keeps the hidden pointer of the object.**

The second rule describes the object when the operation has finished. While an
`init` or a `drop` runs inside the operation, virtual calls follow sections
4.10.9 and 4.10.10.

- **Reading gives exactly an `Account`.** A value that is copied or relocated
  out has a hidden pointer to `Account`'s table, whatever the object was. This
  covers binding, passing by value, returning, the result of `take`, and an
  owned receiver.
- **Assignment updates a live base part.** A Basic assignment copies the base
  fields. An Advanced assignment cleans up the old base part with the base's
  own cleanup, which is never dispatched here, and builds the replacement in
  place. The derived fields are not touched, and the object keeps its dynamic
  type.
- **`construct_at` builds exactly its pointee type.** For `p: mut Account*`,
  `construct_at(p, Account(5))` sets the hidden pointer to `Account`'s table.
  It does not read the old hidden pointer, and it runs no old cleanup, whether
  the slot is fresh, inactive, or live (section 6.7.1). When `p` points to the
  base part of a `Savings`, the result at `p` is an `Account`. It is not a
  repaired `Savings`.
- **`take` uses the declared type.** For a Basic base it copies the base value
  and leaves the object unchanged. For an Advanced base it needs a writable
  live place and a zero-argument `init` (section 6.6.1). It moves the base
  value out, builds a default base part in its place, and then sets the
  object's hidden pointer back. The object stays what it was.
- **`copy` is not virtual.** `copy *account` gives exactly an `Account`. A
  Basic `Account` is copied as usual. An Advanced `Account` uses its own
  written or generated `copy` method (section 4.10.11).
- **Destruction follows the same rule.** `destruct_at(account)` cleans up the
  `Account` part only. A `drop` marked `[virtual]` changes that: it then
  destroys the whole object (section 4.10.10).

So a whole value is always exactly its declared type, and a named object stays
exact as section 4.10.5 says. A sliced copy can never run a derived method on
an object that is only as large as the base.

```huc
fn examples(account: mut Account*, savings: mut Savings*) -> void {
    let a: Savings = *savings;      // A leaf: always the whole object.
    let b: Account = *account;      // The Account part; exactly an Account.
    let c: Account = savings->base; // The same slice, written with `base`.
    let fee: i64 = b.fee();         // Account's fee, whatever *account is.
    *account = Account(5);          // Replaces the part; a Savings stays one.
    destruct_at(account);           // The Account part only (4.10.10).
}
```

**What the programmer must watch.** When the object is in fact a derived one:

- A sliced copy has lost the derived part. `b.fee()` above is `Account`'s
  method.
- After an assignment, the object holds new base fields beside its old derived
  fields. Nothing checks that they still fit together.
- Moving an Advanced base part out leaves that part inactive, and it leaves
  the derived fields behind (section 6.4). The next paragraphs say how to go
  on from there.
- A method with an owned receiver, called on a place whose type is the
  structure that declares the method, receives only that structure's part.
  For an Advanced structure this needs writable access, and it moves the part
  out in the same way. On a place of a derived type, the call needs a
  conversion instead (section 4.10.8).
- `destruct_at` through a base pointer cleans up only the base part, unless
  `drop` is virtual. The derived `drop` and the derived fields are skipped,
  so whatever they own leaks (section 4.10.10).

**A moved-out base part cannot be repaired in a virtual hierarchy.** In a
plain hierarchy the base part is repaired like a field: build a new value
there with `construct_at` before the object is used or destroyed again
(section 6.4). In a virtual hierarchy the same code does something else:

```huc
// Base is Advanced, and `object` is a local of a structure derived from it.
let old: Base = object.base;         // Moves the base part out.
construct_at(&object.base, Base(5));
// Plain hierarchy: object is repaired.
// Virtual hierarchy: object is no longer of its derived structure.
```

`construct_at` cannot know that its storage is part of a larger object. It
sets the hidden pointer to `Base`'s table, as it does in fresh storage.
Three things follow:

- **Use `take` to keep the object.** `take object.base` moves the base value
  out and leaves a default one, and the object stays what it was. It needs a
  zero-argument `init` in the base. An object whose base has none cannot give
  up its base part and stay the same object.
- **`*p = value` and `construct_at(p, value)` differ**, for a Basic base too.
  The assignment keeps the object's hidden pointer. `construct_at` sets it to
  the table of the pointee type.
- **A helper that moves a value out through a `mut T*` and builds it back
  with `construct_at`** treats its objects as exactly `T`. It must not be
  given base pointers to derived objects.

**What is left after `construct_at` built only a base.** The old object is no
longer an object of its derived structure:

- Its derived fields stay live. The program may still read, assign, move out,
  or destroy them one by one.
- The new base value is a whole object of exactly the base structure. It needs
  its own cleanup.
- Calling a method on the old object as its derived structure is undefined
  behavior. So are a whole-value operation on it and destroying it whole.
  That includes its automatic cleanup as a local or as a part of an enclosing
  object.
- That cleanup can be cancelled with `forget`, on the mutable local or
  by-value parameter that is the old object or that contains it
  (section 7.6). `forget` cleans up nothing: not the new base, and not the
  fields left behind. The other way is to build a whole derived object again.
- A whole derived object is built again with `construct_at` through a pointer
  to the derived structure. That ends the fields left behind without cleanup
  (section 6.7.1), so clean them up first.

Implementations are encouraged to warn when `construct_at` is given the
address of the `base` part of a virtual structure, as in `&object.base`
(section 8.4).

**Exact objects need no care.** When the object is exactly an `Account`, these
operations do what they do for any structure. So a container that moves its
elements through pointers can hold a `[base]` structure by value. It then
holds objects of exactly that structure. To hold objects of different derived
structures, it holds pointers.

**Limits.** An abstract structure has no whole values (section 4.10.4), so
there is nothing to slice. The C++ Core Guidelines advise against copying a
class that has virtual methods (rule C.67). HUC leaves that choice to the
programmer.

**When the compiler sees the derived part.** The rules above cover an object
whose derived part the compiler cannot see, and a `base` part that the
program names. Converting a whole Advanced derived value with `as` is
different: the compiler cleans up the derived part itself (section 4.10.8).

#### 4.10.8 Converting a value up

A derived value never converts to a base value by itself. Write
`as<Base>(value)`. It converts a whole derived value to a value of any of its
bases that is not abstract, and the result is exactly that base. The cast is
required for Basic and Advanced values alike:

- Initialization, assignment, argument passing, return, and `construct_at`
  never convert a value up. Overload resolution does not either: an `init`
  that takes a base value does not match a derived argument (section 7.5).
- Both arms of `?:` must have one type. Convert an arm with `as` if needed.
- Inherited methods with a borrowed receiver work with no cast. An inherited
  method with an owned receiver takes a whole base value, so write
  `as<Base>(d).consume()`, not `d.consume()`.
- An abstract structure has no whole values, so it cannot be the target
  (section 4.10.4).

**Why a cast.** An Advanced conversion runs the derived `drop`, which is user
code, and it ends a part of an object. An ordinary transfer never runs user
code (section 1.2), so this operation is written out. The cast costs nothing
at run time.

**A Basic value** is copied, as always. Only the base part is copied, and the
copy is exactly an `Account`: its hidden pointer points to `Account`'s table.
The source is unchanged:

```huc
let savings: Savings = Savings(100, 2);
let account: Account = as<Account>(savings); // Copies only the Account part.
let rate: i64 = savings.rate;                // savings is still whole.
```

**An Advanced value** is never copied by an ordinary binding. It is
transferred, so the conversion uses up the whole source:

```huc
struct [base, nocopy] Handle {
    let fd: i32;

    fn drop(&mut self) -> void {
        c::close(self.fd);
    }
}

struct Log : Handle {
    let mut pending: Buffer; // An Advanced field.

    fn init(&mut self, fd: i32) : base = Handle(fd) {
    }

    fn drop(&mut self) -> void {
        // Writes `pending` to `self.fd`, a field of the base part.
    }
}

fn to_handle(mut log: Log) -> Handle {
    return as<Handle>(log);
}
```

`as<Handle>(log)` does three things, in this order:

1. **The derived part is destroyed in place.** `Log`'s `drop` body runs, and
   then `Log`'s own fields are destroyed in reverse order. The base part is
   still whole meanwhile, so the `drop` body may use `self.fd`.
2. **The base part is relocated to the destination.** The result is exactly a
   `Handle`. In a virtual hierarchy, its hidden pointer is set to the base's
   own table here (section 4.10.7).
3. **The source is inactive**, as after any transfer. `log` gets no cleanup
   at the end of its scope. `Handle`'s own `drop` runs once, later, when the
   result is destroyed.

Over several levels, each derived part is destroyed in turn, the most derived
first. So nothing is left half-moved, nothing leaks, and nothing is destroyed
twice. The conversion adds no undefined behavior.

The source follows the usual rules for a transfer (section 6.4):

| Source | Afterward |
|---|---|
| A named object | Inactive, and tracked by the compiler. It needs binding `mut`. |
| A temporary, such as a call result | Used up. It is not destroyed again. |
| `*p`, a field, or an element | The whole slot is inactive. As after any extraction, the programmer keeps cleanup away from it. |

More rules:

- Unlike a plain relocation, the conversion can run user code: the derived
  `drop`.
- A `[norelocate]` structure cannot be converted, because the base part is
  relocated (section 6.13).
- A converted value is not a direct result. `return as<Handle>(Log(3));`
  builds the `Log` in a temporary before it converts it. In an assignment, the
  conversion finishes before the old destination is destroyed, as `take` does
  (section 6.3).
- When the source is an inexact place, section 4.10.7 applies first: the
  compiler sees an object of exactly the declared type.
- When the derived structure supports copying, `as<Base>(copy derived)` copies
  the whole object first and then converts the copy. To copy only the base
  part, write `copy derived.base`.

**Converting, or naming `base`.** For an Advanced value, the two differ:

| Written | Meaning |
|---|---|
| `let handle: Handle = as<Handle>(log);` | Gives up the whole object. The compiler cleans up the `Log` part. |
| `let handle: Handle = log.base;` | Moves out only the base part. The programmer is responsible for what remains (section 4.10.7). |

#### 4.10.9 Construction

**The `base` entry.** A derived structure's `init` builds its base part with
an entry named `base`. The entry uses the existing form, `field = expression`
(section 4.6):

```huc
fn init(&mut self, radius: f64) : base = Shape("circle"), radius = radius {
}
```

- The `base` entry comes first, because the base part is first.
- The expression builds the base part in place, as a field entry does. It is
  usually a constructor expression. For an abstract base it must be one,
  because no other value of that type can exist.
- Without a `base` entry, the base part is default-initialized with its
  zero-argument `init`. If the base has none, the entry is required.

**Order, and the dynamic type during `init`.** Construction order is: the base
part, then the structure's own fields in declaration order, then the `init`
body. This is the usual order for a first field.

While a structure's `init` runs, the object's dynamic type is that structure:

1. The `base` entry runs. During it, the object is a `Shape`, and a virtual
   call reaches `Shape`'s method.
2. The object becomes a `Circle`. Its own fields are initialized, and the body
   runs.

C++ has the same rule. It is the safe choice, because the derived fields do
not exist yet while the base's `init` runs.

If the method is abstract in that structure, there is nothing to call. A direct
call to it from that structure's own `init` or `drop` is a compile-time error.
Reaching it indirectly, through another method, is a `panic`.

**Generated inits.**

- A `[base]` structure with no base keeps its generated inits (section 4.6).
  For an abstract structure, they are usable only in a `base` entry.
- A structure with a base gets no generated memberwise init. It gets the
  generated default init when its base part and its own fields can all be
  default-initialized. For the base part, a zero-argument `init` is enough,
  also when the base is abstract: building the part makes no separate base
  value.
- `init` is not inherited. `Circle(...)` uses only the inits that `Circle`
  declares or generates.

#### 4.10.10 Destruction

Destroying an object as a structure runs, in this order: that structure's
`drop` body, if any; its own fields, in reverse order; then the same for its
base, and so on upward. This is again the order for a first field: the base
part is destroyed last. C++ uses the same order.

- **Exact places are destroyed directly.** This covers locals, fields, array
  elements, and the `drop` statement. Such an object is always destroyed
  whole.
- **`destruct_at(p)` uses the declared type of `*p`.** It is a direct call.
  When `p` points to a `[base]` structure and the object is a derived one,
  only the base part is cleaned up. This is slicing (section 4.10.7): the
  derived `drop` and the derived fields are skipped, and whatever they own
  leaks.
- **A `drop` marked `[virtual]` makes `destruct_at` dynamic.** It then finds
  the object's dynamic type and destroys the whole object:

```huc
struct [virtual] Shape {
    let name: c8*;
    // ...

    fn [virtual] drop(&mut self) -> void {
    }
}

fn delete_shape(shape: mut Shape*) -> void {
    destruct_at(shape); // Runs the cleanup of the object's real type.
    c::free(ptr_as<mut u8*>(shape));
}
```

The rules for a virtual `drop`:

- Only a virtual structure can have one, and it must be a `[base]` structure
  (section 4.10.4). A plain structure has no table to find the real type with.
  The body may be empty.
- It covers `Shape` and every `[base]` structure derived from it:
  `destruct_at` through a pointer to any of them is dynamic. A pointer to a
  leaf is exact, so its destruction stays a direct call.
- It does not reach upward. If `Polygon` marked its `drop` and `Shape` did
  not, `destruct_at` through a `Shape*` would still clean up only the `Shape`
  part.
- Derived structures write their `drop` as usual, with no attribute. A derived
  structure with no `drop` is covered too. Marking `drop` again below a
  virtual `drop` is an error.
- A virtual `drop` is a `drop`, so the structure is Advanced
  (section 4.10.11).
- The pointer to free is the base pointer, because the base part is at
  offset 0.

**Why a virtual structure does not get this automatically.** It already holds
the hidden pointer, so automatic dynamic destruction would cost no memory. It
would still cost time in one case: `destruct_at` through a pointer to a
`[base]` structure, when the object is exactly that structure. A container
that holds such a structure by value would pay one call through the table for
each element it destroys. HUC charges nothing that the program did not ask
for, so the program asks, with `[virtual]` on `drop`. C++ has the same rule: a
destructor is virtual only when the class says so.

**The mistake to watch.** Without a virtual `drop`, destroying a derived
object through a base pointer skips the derived cleanup. In C++, `delete`
through such a pointer is undefined behavior. In HUC the result is defined:
the base part is destroyed, and the rest leaks. Implementations are encouraged
to warn when `destruct_at` is used through a pointer to a virtual `[base]`
structure that has no virtual `drop` (section 8.4).

A plain hierarchy cannot ask for dynamic destruction. If objects of different
structures are destroyed through one base pointer, make the hierarchy virtual.

**The dynamic type steps down during destruction.** While a structure's `drop`
runs, and afterward, the object's dynamic type is that structure. A virtual
call from `Shape`'s `drop` reaches `Shape`'s method, because the `Circle` part
is already gone.

#### 4.10.11 Category, copying, and relocation

For the category rules (section 4.1), the base part counts as a field. A
derived structure is Advanced when its base is Advanced, when one of its
fields is, when it declares `copy` or `drop`, or when it is marked `[nocopy]`
or `[norelocate]`. Having a base, or being virtual, does not by itself make a
structure Advanced. A virtual `drop` does, because it is a `drop`.

- **Relocation stays bitwise.** Between exact places, the hidden pointer moves
  with the object. A value read from an inexact place or a `base` part has a
  hidden pointer to its own structure's table instead (section 4.10.7). So
  does a converted value (section 4.10.8).
- **The hidden pointer of a source is not a field to copy.** The structure
  being built decides the hidden pointer of the result, also when the source
  is the base part of a derived object. This is a rule about the result. It
  does not say which bytes to skip: a Basic copy between exact objects of one
  type may copy the whole representation.
- **A generated `copy` method** copies the base part first, and then the
  structure's own fields in declaration order (section 6.6). No `init` is
  called.
  - A base that is not abstract must support copying. Its part is copied as a
    field of that type would be.
  - An abstract base cannot declare `copy`, because the method would return a
    whole value of it. Its part is copied in place instead. A Basic part is
    simply copied. An Advanced part must meet the four conditions for a
    generated `copy` method in section 6.6, as if it were not abstract, and
    it is then copied field by field. Its own base part is tested in the same
    way.
  - This in-place copy never makes an abstract value, and it never goes
    around `[nocopy]`. A written `drop`, also a virtual one, does not prevent
    it. For example, an abstract base may declare an empty virtual `drop` only
    to make destruction dynamic. A derived structure that is not abstract can
    still get a generated `copy`, if its base part and its fields can be
    copied.
  - In a virtual hierarchy each level sets its own hidden pointer after its
    base part is copied and before its own fields are. So a copy of a derived
    object dispatches to its own overrides, also through a pointer to its
    base.
- **`copy` is not virtual.** It returns its own type by value, and a whole
  value is always exact. To copy the whole object through a base pointer, and
  not only its base part, declare a virtual method for it, as C++ programs do:
  `fn [abstract] clone(&self) -> mut Shape*;`.
- **`[nocopy]` and `[norelocate]`** on a base apply to its derived structures,
  as they would for a field.

#### 4.10.12 What is left out

| C++ feature | Here | Why, or what to do instead |
|---|---|---|
| Multiple inheritance, virtual bases | Left out | They need pointer adjustments and several hidden pointers in one object. This is most of the complexity of C++ inheritance. One base keeps conversion free. |
| Interfaces: several abstract bases | Left out for now | The largest loss. Use the one base, or keep a pointer to a helper object. |
| `dynamic_cast` and `typeid` | Left out | Add a virtual method that reports the kind, then use `ptr_as` (section 4.10.6). |
| `protected` and `private` | Left out | HUC has no member visibility at all. |
| Hiding and overloading inherited names | An error | It removes a class of C++ mistakes (section 4.10.2). |
| Covariant result types | Left out | Return the base pointer. |
| A virtual destructor | `fn [virtual] drop` | As in C++, destruction through a base pointer is dynamic only when the base asks for it (section 4.10.10). |
| Slicing | Allowed and unchecked, as in C++ | Section 4.10.7. |
| A whole derived value given where a base value is wanted | Needs `as<Base>(value)` | C++ converts it silently. Here a Basic source is unchanged, and an Advanced source is used up after its derived part is cleaned up (section 4.10.8). |
| `final` | Not needed for structures; not provided for methods | A leaf is already final. |
| A base with no hidden pointer | A plain `[base]` structure | Only a virtual structure has the pointer (section 4.10.1). |
| A class that becomes virtual without a mark | Left out | The structure is marked `[virtual]`, so its first line tells its layout (section 4.10.1). |
| A plain base under a virtual class | Left out at first | Section 4.10.1. |
| Pointers to members | Left out | |
| Inherited constructors | Left out | Write an `init`. |
| Virtual calls during construction | The same rule as C++ | Section 4.10.9. |

These may be added later. Each needs its own design:

- **Interfaces.** Whether a structure can implement several abstract
  interfaces. One option keeps this layout and passes an interface as a pair of
  pointers, so that objects need no second hidden pointer.
- **A checked type test.** Comparing an object's hidden pointer with a
  structure's table tests for one exact type at almost no cost. A parent link
  in each table would also allow an "is a" test.
- **`final` for methods.** It would let calls through an intermediate base stay
  direct.
- **A virtual structure with a plain base.** Whether a structure derived from
  a plain base can be marked `[virtual]` (section 4.10.1). The hidden pointer
  would then sit after the base part, and a pointer to the plain base would
  still act on the plain part only.
- **`pack` in a hierarchy.** A packed plain base, and a chain in which every
  structure is packed alike, keep every base part aligned (section 4.10.1).
  Wire-format headers are that case.
- **Rebuilding a base part.** In a virtual hierarchy a moved-out base part
  cannot be repaired, and `take` needs a zero-argument `init`
  (section 4.10.7). An operation that builds a base part and keeps the
  object's hidden pointer would fill that gap.
- **Direct destruction.** A container that holds a `[base]` structure with a
  virtual `drop` by value pays an indirect call for each element it destroys,
  as in C++. A form of `destruct_at` that skips the dispatch would remove
  that cost.
- **Freeing by size.** An allocator that needs the object's size cannot get it
  from a base pointer. The table could hold the size and alignment.
- **Generated memberwise inits** for derived structures.

## 5. Expressions and execution order

HUC uses C-family operators and precedence. The grammar appendix is normative
where this prose is silent.

From lowest to highest precedence:

| Level | Operators/forms | Associativity |
|---|---|---|
| Assignment | `=`, `+=`, `-=`, `*=`, `/=`, `%=` and bit/shift assignments | Right |
| Conditional | `?:` | Right |
| Logical OR / AND | `||`, then `&&` | Left at each level |
| Bitwise | `|`, then `^`, then binary `&` | Left at each level |
| Equality | `==`, `!=` | Left |
| Relational | `<`, `>`, `<=`, `>=` | Left |
| Shift | `<<`, `>>` | Left |
| Additive | `+`, `-` | Left |
| Multiplicative | `*`, `/`, `%` | Left |
| Unary | unary `+`, `-`, `!`, `~`, dereference `*`, address-taking `&`, `copy`, and `take` | Right |
| Postfix | call, index, `.`, and `->` | Left |

There are no increment or decrement operators. Write `x += 1` or `x -= 1`.

Unary `&` has the same precedence as dereference `*`. Postfix operations bind
more tightly: `&value.field` means `&(value.field)`. Binary `&` retains the
bitwise precedence shown above. Address-taking never creates a reference type.

### 5.1 Left-to-right evaluation

Operands, function arguments, constructor arguments, and initializer elements
are evaluated from left to right. Side effects of an earlier operand are
complete before evaluation of the next operand begins.

Assignment evaluates its destination first. For Advanced `=`, it then
prepares the RHS inputs, destroys the old value, and performs the outer
replacement operation as specified in section 6.3. It does not necessarily
evaluate the whole RHS before destruction. Basic and compound assignment
keep their ordinary evaluation rules.

For example, `combine(first(), second())` finishes evaluating and binding
`first()` before evaluating `second()`. Passing the same Advanced local by
value twice is therefore ill-formed. The first binding relocates the local,
so the second argument names an inactive value (section 6.12). For the same
reason, `f(x, x.size())` is ill-formed while `f(x.size(), x)` is valid.

`&&` and `||` short-circuit. Only the selected operand of `?:` is evaluated.
`?:` yields a value, not a place: an arm that names an Advanced local or
parameter relocates it into the result on that arm's path.

This also applies when the result is used only as a method receiver:

```huc
// a and b are live Advanced locals declared with binding mut.
(condition ? a : b).size(); // transfers the selected value, then observes it
// The result is destroyed at this semicolon. Both a and b are now MaybeActive.
```

To observe one of the existing values, select pointers or select the results
of the observations instead:

```huc
(condition ? &a : &b)->size(); // observes; neither value is transferred
condition ? a.size() : b.size(); // evaluates only the selected call
```

These are alternative examples with live inputs, not consecutive statements
after the consuming example. Fixed Advanced operands cannot be transferred.
Selecting a named Advanced value transfers it in every context. Direct-result
positions can instead construct the selected arm in their destination,
without an intermediate temporary (section 6.2). Elsewhere, a fresh selected
arm constructs directly in the conditional's temporary. section 8.4
recommends a warning for the consuming receiver form above.

### 5.2 Arithmetic

- Unsigned integer arithmetic wraps modulo \(2^N\).
- Signed integer overflow is undefined behavior.
- Division by zero is undefined behavior.
- A shift by a negative amount or by an amount not less than the left operand
  width is undefined behavior.
- Floating-point behavior follows the selected target's IEEE-754 support unless
  a compilation mode explicitly permits relaxed math. Without such a mode, each
  operation is rounded to its own type using round-to-nearest, ties-to-even,
  with gradual underflow: the backend must not fuse operations,
  for example into a multiply-add, or reassociate them.

The default floating-point contract assumes this fixed environment. Dynamic
rounding modes, observable floating-point exception flags, and enabled
floating-point traps are not supported by the current design. Foreign code
must restore the required environment before returning to HUC arithmetic.
Maintaining that environment across foreign calls is the programmer's
responsibility; no runtime check is required.
An implementation must diagnose an unsupported target/mode combination rather
than silently use excess precision, flush subnormals to zero, or relax the
specified operations.

#### 5.2.1 Contextual numeric literals

An unsuffixed numeric literal has no fixed type when it is written. It has a
kind, integer or floating, and its type is inferred from the expression it
appears in. A suffixed literal such as `255u8` already has its type and acts
as a typed operand. In this section, "literal-only" means made only of
unsuffixed literals.

1. **Typed operands decide.** The operands of parentheses, unary `+`, `-`,
   and `~`, the arithmetic, bitwise, and comparison operators, and both arms
   of `?:` share one type. If any of them has a type, the literal operands
   take it. In `x * 0.5` with `x: f32`, `0.5` is `f32`. When typed operands
   differ, they first widen to a common type (the mixed-operand rules below).
2. **The destination fills literal-only expressions.** An expression whose
   type depends only on literals takes the type of its destination: an
   initialization, assignment, compound assignment, argument, `return`,
   `construct_at` value, or array element. The destination never changes the
   type of an expression that has a typed operand. That result is converted
   to the destination by the ordinary rules: lossless promotion, or an error.
3. **Default.** When nothing fixes the type, the defaults apply: the first of
   `i32`, `i64`, or `u64` that holds an integer literal, and `f64` for a
   floating literal. This covers operands of `as<T>`, array indices, and pointer
   offsets.

```huc
let mut i: usize = 0;          // 0 is usize (rule 2)
i += 1;                        // 1 is usize (rule 1)
let half: f32 = x * 0.5;       // 0.5 is f32 (rule 1)
let small: u8 = 1 + 2;         // 1, 2, and the sum are u8 (rule 2)
let flag: bool = count > 10;   // 10 takes count's type (rule 1)
let n: i32 = as<i32>(5);       // cast operand defaults to i32 (rule 3)

let byte: u8 = 255;
let wide: u64 = byte + 1;      // u8 arithmetic wraps to 0, then promotes to u64
let sum: u64 = as<u64>(byte) + 1; // 256
```

**Limits:**

- **Kinds don't cross.** An integer literal only takes an integer type, and a
  floating literal only takes a floating type. `let x: f32 = 1;` and
  `x * 2` with `x: f32` are errors; write `1.0` and `2.0`. This keeps overload
  resolution unambiguous between integer and floating parameters.
- **The value must fit.** After inference, each literal must be representable
  in its type, or it is a compile error. `let x: u8 = 300;` is rejected. A
  floating literal rounds to the nearest value of its type, as a suffixed
  literal does today.
- **Literal-only arithmetic is exact.** The largest literal-only subexpression
  is evaluated as a whole at compile time, and only its result is checked
  against the inferred type. Integer `+`, `-`, `*`, `/`, `%`, and unary `-` are
  computed exactly, with no width limit; `/` and `%` truncate toward zero as at
  runtime. Intermediate values are never checked. Suffixed literals use ordinary
  typed arithmetic instead: `255u8 + 1u8` is `u8` arithmetic and wraps to `0`.
  So `let x: u8 = 200 + 100 - 50;` is `250` and valid, and `let y: i8 = -128;`
  is valid because `-128` is computed exactly before the fit check. The bit
  operators `~`, `&`, `|`, `^`, `<<`, and `>>` depend on a width, so they
  operate on the bits of the inferred type, and their operands must fit it.
  Division by zero, a negative shift amount, or a shift amount not less than the
  type's width is a compile error. Floating literal arithmetic is evaluated in
  the inferred floating type under the strict rules of section 5.2, even when a
  compilation mode permits relaxed math.

**Mixed typed operands.**

When the typed operands of one operator, or the two arms of `?:`, have
different types, they widen to a common type before the operation:

- **Integers:** the common type is the smallest integer type that both reach
  by lossless promotion. `u8 + u16` is `u16`, `u8 + i16` is `i16`, and
  `u32 + i32` is `i64`. If no such type exists, as for `u64 + i64`, the
  expression is an error; write an explicit `as<T>`.
- **Floats:** `f32` and `f64` widen to `f64`.
- **Integers and floats** don't mix. A runtime integer never converts to a
  floating type implicitly; write `as<T>`.
- **Shifts** are excluded, here and from rule 1 of this section. The result
  of `<<` and `>>` has the left operand's type, and the right operand is
  typed on its own.

**Comparisons are always mathematically correct.** `==`, `!=`, `<`, `<=`,
`>`, and `>=` between any two integer types compare their values, even when
no common type exists. In a comparison, a literal that doesn't fit the other
operand's type keeps its own default type instead of failing rule 1. So
`-1 < x` is true for every `x: u64`, and `x < 300` is true for every `x: u8`.

### 5.3 Pointer operations

Raw pointer arithmetic and comparison have C-like preconditions, with the
byte-storage-region rule in section 6.7.5. Pointers may
alias unless an API explicitly uses a future `restrict` facility. Accessing an
object through an incompatible pointer type is undefined except through `u8*`
or `c8*`. A pointer to a base of the object's structure is compatible
(section 4.10.6).

The compiler shall not infer non-aliasing merely because a structure manages
a resource; raw observers may exist.

### 5.4 Member access

`.` accesses a member of an inline value. `->` accesses a member through a raw
pointer. The declared receiver decides whether a method borrows or takes the
object (section 4.6). Static functions use `Type::name`, not object syntax.

A derived structure has the members of its base, and `base` names its base
part (section 4.10.2). A call to a virtual method goes through the object's
table when the object's type is not known exactly (section 4.10.5).

### 5.5 Casts

HUC provides explicit casts:

```huc
as<T>(value) // checked by static conversion rules
ptr_as<T*>(pointer_or_address) // raw pointer or usize address reinterpretation
ptr_as<usize>(pointer) // raw data pointer to target-sized integer address
```

`as<Base>(value)` converts a whole value of a derived structure to a value of
one of its bases. No binding does this by itself. For an Advanced value the
cast uses up the source and cleans up its derived part first
(section 4.10.8). `ptr_as` also converts a base pointer to a derived pointer,
unchecked (section 4.10.6).

`ptr_as<Target>(value)` takes one value operand and evaluates it once. When
`Target` is a raw-pointer type, it accepts a raw pointer or a `usize` data
address. The target can include pointer chains and spelled `mut` permissions.
When `Target` is `usize`, the source must be a raw data pointer. Other target
types and other source/target combinations are rejected.

An unchanged `usize` obtained from `ptr_as<usize>(pointer)` can be converted
back to the original pointer type to recover the same address while the
storage remains valid. Targets must support this data-address round trip.
An integer address is not a portable serialized address. Arbitrary integers
or arithmetic on an address do not by themselves establish valid storage or
access rights. Neither direction transfers a pointee or changes cleanup state.

`ptr_as` is unchecked: the cast does not validate alignment, lifetime,
representation, mutation permissions, or access-type compatibility. For
example, casting a pointer slot's address to `Widget*` does not make that slot
a `Widget`; its bytes represent a pointer, not the pointed-to object. Byte
views through `u8*` or `c8*` follow section 5.3. No function-address conversion
is provided by this rule. The integer carries no mutation permission or
lifetime metadata. Writing actually fixed storage remains undefined behavior,
even after casting to a writable pointer. Byte access does not construct a
value, destroy a replaced resource, or cancel automatic cleanup. Numeric
narrowing is explicit. Representation reinterpretation of values (`bit_as`)
is deferred pending a separate design.

## 6. Value transfer, copying, and destruction

### 6.1 Destructive-relocation contexts

Binding from an existing Advanced value requires **destructive relocation**,
not C++ move construction. These contexts can require relocation:

- local or field initialization;
- assignment;
- argument binding to a by-value parameter;
- return-value binding;
- manual-storage initialization with `construct_at`.

If the type is non-relocatable, binding from an existing value is an error;
use a direct result in these contexts instead (sections 6.2 and 6.13).

None of these contexts converts a derived value to a base value. That
conversion is written `as<Base>(value)`. For an Advanced value it is more
than a transfer: it destroys the derived part first (section 4.10.8).

Taking an address or calling a borrowed-receiver method does not transfer it. To
observe an inline value through a raw-pointer parameter, pass `&value`
explicitly.

Whenever relocation from a named root is otherwise permitted, its source
storage must be writable, expressed by `mut` before the binding name.
Relocation through `*pointer` instead requires `mut T*`; the pointer binding
itself need not be writable. section 6.4 defines the source cleanup rules and
the permissions for direct field and element sources. Fresh unnamed results
need no binding `mut`. Direct constructors, calls, Advanced `copy`, array
literals, and selected conditional results use the supplied final destination
under section 6.2; other temporary Advanced values are relocated into it.

### 6.2 Destructive-relocation initialization

For a relocatable Advanced `T` and an existing source:

```huc
let destination: T = source;
```

The source must be eligible under section 6.4. Its representation transfers
to the new destination, and the source becomes inactive without cleanup.
No user function is called by the transfer. The conversion `as<Base>(value)`
is a separate, written operation: it may run a `drop` (section 4.10.8).

#### Direct result construction

A same-type direct constructor, function/method call, Advanced `copy`, or array
literal initializer builds its result in the supplied final destination. A
`?:` forwards that destination to its selected arm, recursively. Parentheses
preserve this classification. This applies to local and field initialization,
by-value parameter initialization, direct return results, `construct_at`, and
the replacement phase of Advanced assignment. No intermediate result object
is introduced between that operation and its destination.

`return T(...)`, `return make(...)`, and `return copy source` forward the
caller's result slot through direct calls and copies. A constructor reached
through that chain observes the final destination address, even without
inlining or optimization. The language does not require a particular ABI.

An existing Advanced local is different: `return local` requires relocation.
Named return optimization is not guaranteed, and may only remove that transfer
when observable behavior is preserved. A selected `?:` arm that is a direct
constructor, call, `copy`, array literal, or nested `?:` uses the supplied
destination. An existing Advanced place requires relocation; a Basic
place is copied. Outside direct-result positions, `?:` still produces a
temporary value, never a place. That temporary is the selected arm's direct
destination for every type: a fresh arm builds in it without relocation, and
an existing place relocates or copies into it.
Source and argument temporaries retain their normal lifetimes (section 6.5.1).

### 6.3 Destroy-first Advanced assignment

For an Advanced `T`, `destination = expression`:

1. Evaluate the destination place once and retain its address.
2. Prepare the RHS inputs using the table below. Bind each argument before
   starting the next, in the ordinary left-to-right order.
3. Destroy the old destination if it is still active after preparation. The
   destination becomes inactive before the replacement operation begins.
4. Run the prepared constructor, call, or copy into the final destination,
   or relocate the retained source/prepared value there. Record a tracked
   source's transfer before recording the new destination state.
5. Mark the destination Active on normal completion, then perform the normal
   full-expression temporary cleanup.

When the destination is an inexact place or a `base` part, the assignment
replaces the base part only. Step 3 uses the base's own cleanup, and the
object keeps its hidden pointer (section 4.10.7).

Ignore parentheses around the RHS when selecting its form:

| RHS form | Preparation before destruction | Operation after destruction |
|---|---|---|
| `T(args)` | Evaluate and bind arguments | Construct in the destination |
| Call returning `T` | Evaluate callee/receiver and bind arguments | Run call into final slot |
| `copy expression` | Evaluate or retain the source; delay the copy itself | Copy into final slot |
| Eligible existing Advanced place | Retain source location, without transferring | Relocate into final slot |
| `condition ? a : b` | Evaluate condition once; recursively prepare only the selected arm by its own row | Complete that arm in the final slot |
| Array literal | Prepare every element's inputs left to right | Build elements in increasing index order |
| Other Advanced expression, including `take` | Evaluate completely | Relocate the prepared value |

This does not delay nested operations. `dst = identity(copy src)` copies
while binding `identity`'s parameter, then destroys `dst`, then runs `identity`.
`dst = flag ? copy a : copy b` prepares the selected source, destroys `dst`,
then copies into it. Nested conditionals prepare only their selected arms;
a selected `take` finishes completely before destruction. In
`dst = copy make_source()`, the factory first creates a separate
source that remains alive through the delayed copy. Inlining cannot change
these orders.

For an Advanced array destination, prepare all initializer inputs before
destroying any old element. Destroy old elements in decreasing index order,
then construct new elements in increasing index order. Array `copy` likewise
destroys the old destination before copying the source elements.

`dst = flag ? copy dst : copy other` is undefined behavior when `flag` is
true. The false path can be valid if `other` satisfies the ordinary source
requirements. A condition and the selected arm's argument expressions may
observe the old destination during preparation; the selected outer call or
copy must not use anything invalidated by its destruction.

An existing source place is retained, not snapshotted. If destination cleanup
legally modifies a distinct live source, the delayed operation observes the
changed source. Each operand is evaluated once.

A tracked Inactive destination skips destruction. A MaybeActive destination
uses its existing drop flag. A field's containing root must remain active
through RHS preparation. An indirect destination requires a live pointee and
does not discover cleanup state through aliases; use `construct_at` for an
inactive slot. The retained destination storage must remain valid and suitably
aligned throughout preparation and replacement.

A retained copy or relocation source must be live, distinct from the
destination, non-overlapping with it, and survive destination destruction.
The delayed operation and subsequent cleanup must not use values or resources
invalidated by that destruction. Violations are undefined behavior, whether
written directly or hidden through pointers or wrappers:

```huc
text = text;                  // Undefined behavior for Advanced Text.
text = copy text;             // Undefined behavior for Advanced Text.
*destination = copy *source;  // Undefined if both name the same Advanced object.
text = Text(text.view());     // Undefined if construction reads freed characters.
text = make_replacement(&text); // Must not read the old text after destruction.
text = text.rebuilt();        // Calls a method on the now-inactive receiver.
```

No assignment-specific diagnostic is required. Implementations may warn under
section 8.4, but must not reject an otherwise well-typed program solely for
these unchecked preconditions. There is no implicit identity check, no-op,
copy-first fallback, or required runtime trap. Optional sanitizers remain
separate from the language contract. Undefined behavior need not crash.

The usual source eligibility, mutation permissions, copy availability, and
section 6.12 checks remain. Source use is checked during preparation; its
survival through destination destruction is not an additional required check.
For bookkeeping, `text = text` records source transfer before destination
activation, leaving the tracked root Active. This does not make execution
defined or revive a source that was already inactive before preparation.

Inputs may observe the old value during preparation: `text = Text(text.size())`
can bind a scalar before destruction. A prepared pointer or structure result
is also permitted if its actual use and cleanup remain valid. In
`text = wrap(text)`, binding the by-value parameter transfers `text` first,
so no old destination remains to destroy. To finish a replacement while the
old value is alive, use a separate statement:

```huc
let mut replacement: Text = copy text;
text = replacement;
```

This also supports factories that need the old destination. Saving only an
observer does not preserve its pointee. Libraries that allow equal source
and destination slots must guard them explicitly if needed.

Basic assignment is unchanged, including self-assignment and aliases. It
evaluates its RHS value before storing; it does not gain destroy-first
semantics. Compound assignments are unchanged. Advanced assignment has type
`void` and cannot be overloaded. Named methods express specialized operations
such as buffer-reusing assignment, merge, or swap. If the delayed operation
terminates after destruction, no rollback is promised.

### 6.4 Bitwise relocation of Advanced values

Relocating an Advanced value performs a fixed representation transfer:

1. the whole value's representation transfers to the destination;
2. the source value's lifetime ends, and its storage and all field subobjects
   become **inactive**;
3. the destination receives the cleanup obligation, with no source cleanup.

This is bitwise relocation, not recursive invocation of the individual fields'
transfer operations. No source field remains an independently active value,
and no source bytes need to be cleared.
The rule applies whether a `copy` method, `drop`, `[nocopy]`, or an Advanced
field makes the type Advanced; ordinary binding of a Basic type still leaves
its source active. A `[norelocate]` type is never relocated (section 6.13).

Field fixedness restricts ordinary field assignment; it does not prevent the
compiler from relocating that field as part of a writable containing source.

Ending the source lifetime does not invoke its `drop` method and does not
destroy or otherwise clean up its source fields. Cleanup belongs to the
destination, which is now the one active value. The inactive bytes need not be
cleared or replaced with a valid “empty” value. Constructing a new value in
the source storage starts a new lifetime there. Ordinary assignment can do
this for a root tracked as inactive, but not for an inactive indirect slot.

Relocation assignment follows section 6.3: destroy the old active destination,
then transfer the retained source. Same-storage and overlapping assignment
are undefined behavior, with no implicit identity check.

This algorithm cannot be overloaded. HUC has no move constructor,
relocation constructor, relocation method, or move-assignment hook. Bitwise
relocation defines the behavior, not the machine instructions. It does not
require a memory-copy instruction or give padding bytes a defined meaning.
The backend may use bulk copies, loads and stores, or registers, or remove the
transfer entirely, as long as behavior, source inactivity, and cleanup stay
the same.

Using a local or parameter whose tracked state is Inactive or MaybeActive
is a compile-time error. Whole-value assignment does not read the old value
and is permitted subject to section 6.12. This check does
not track lifetime changes through raw-pointer aliases. Accessing inactive
storage outside the checked cases remains undefined behavior.

Relocation has two cleanup modes:

- A whole named local or parameter, or a fresh temporary or result. These
  are **root places**. The compiler tracks their active state and suppresses
  cleanup after a direct transfer. It may use static control-flow facts or
  separate drop flags at joins. Straight-line transfers require no flag.
- A dereference `*pointer` through `mut T*`, or a writable field or element
  place such as `value.field`, `pointer->field`, or `items[index]`. This
  transfers a live Advanced value and makes its old slot inactive. The
  programmer manages source cleanup: the operation does not find or update
  automatic cleanup state, including that of an enclosing local. No runtime
  ownership lookup, per-field state, or per-element flags are added.

In both cases, the whole source value and all its fields become inactive.
No source destructor runs, no source bytes are cleared or initialized to a
replacement, and the destination receives the cleanup obligation. A source
pointer is evaluated once and its address value is not changed by extraction.
The pointee must be live, correctly aligned, and writable; null or otherwise
invalid pointers do not become valid relocation sources.

For example, a container can extract its last element with
`let result: File = *element_pointer;` and reduce its initialized length so
that the old slot receives no later cleanup. This rule depends on who manages
cleanup, not whether the allocation is on the stack or heap.

Passing `&local` to a function that extracts through its pointer does not
cancel the caller's automatic cleanup of `local`. Allowing cleanup to reach
that inactive storage is undefined behavior. The same applies to an extracted
field when its enclosing object is later destroyed. Any such slot must have
a new live value before pending cleanup reaches it. Ordinary assignment
through a pointer assumes a live destination and cannot be used to construct
into an inactive slot: it would first destroy the old value. Assignment to a
named local whose cleanup state was not updated has the same problem.
Use `construct_at` to initialize inactive manual storage (section 6.7).

Direct field and element sources have exactly the extraction meaning of
`*(&place)`, including nested paths such as `a.b.c`, `p->a.b`, and
`items[i].field`. The selected place must be writable: `&place` must permit
`mut T*`. Binding `mut` on an enclosing root does not make a fixed field
writable. Through a pointer, pointee access matters, not the pointer binding's
fixedness. A directly named containing local or parameter must still be Active
under section 6.12. Evaluate the source place once.

HUC does not track partially inactive aggregates. A field move leaves its
root's tracked state and normal field cleanup unchanged. Before cleanup reaches
the old slot, construct a new live value there or arrange for cleanup to exclude
it. Ordinary assignment to the inactive slot would destroy it again; use
`construct_at`, or use `take place` to extract and refill in one operation.

```huc
// request.body is a writable Advanced field; the containing request is Active.
let mut body: Buffer = request.body;
construct_at(&request.body, Buffer()); // restore before request's cleanup
// body now owns the extracted value; request owns the replacement.
```

A base part follows the same rules, with one exception. In a virtual
hierarchy, `construct_at` cannot repair a moved-out base part; use `take`
(section 4.10.7). Through a pointer to a `[base]` structure, a relocation
moves only the base part of the object.

Reading an inactive slot, destroying it, or relocating/copying an enclosing
inline object that contains it is undefined behavior. Methods and user `drop`
bodies must likewise not access an inactive field. These unchecked
preconditions add no required diagnostic or runtime check, even for a directly
written field path. Implementations may warn under section 8.4, but must not
reject an otherwise well-typed runtime program solely for these lifetime
hazards. Existing type, mutation-permission, and whole-root checks remain.

Unused bytes in byte-array backing storage are not inactive ordinary fields.
Relocating an Advanced enclosing value may carry those bytes and any live
payload objects under section 6.7.5.

`copy place` remains valid for a live value that supports copying and leaves it
active. Basic fields, elements, and pointees are copied rather than extracted;
their source lifetimes and cleanup are unchanged.

Any eligible source may replace a valid indirect destination. Source
and destination must be distinct and non-overlapping; this is unchecked.
`construct_at` initializes supplied storage and `destruct_at` destroys a live
value there (section 6.7).
Pointer extraction uses ordinary dereference syntax and needs no separate
intrinsic.

This is an unchecked lifetime operation even when the surrounding expression
looks like an ordinary read. `let working: T = *p`, `return value.field`,
`consume(items[i])`, and `construct_at(q, p->field)` all extract Advanced
values in their value-binding contexts. The same expressions copy Basic values.
Calling `p->method()` borrows or consumes according to its receiver; `copy *p`
requests an independent logical copy when supported. A writable observer
parameter alone does not promise to preserve the pointee's lifetime: the
function's contract must state any extraction and the required source cleanup
or reconstruction.

Destructive relocation does not repair a self-pointer, an interior pointer
into the source, or an address registered with an external API. Mark a type
whose correctness depends on a stable address `[norelocate]`; then every
relocation of it is a compile-time error (section 6.13). Without the
attribute, a program that later relies on such stale addresses has undefined
behavior. HUC infers no such restriction and provides no custom relocation
hook.

### 6.5 Destruction order

Active automatic values are destroyed in reverse order of completed
initialization:

- on normal block exit;
- before a `return`;
- before `break` or `continue` leaves their scopes;
- when an initialized destination is overwritten.

Fields are destroyed in reverse declaration order after the user `drop` body
runs. A base part is destroyed last, after the structure's own fields
(section 4.10.10). Advanced arrays destroy their elements in decreasing index
order.
Function parameters are local values and follow the same rule: active
by-value parameters are destroyed before the call returns to its caller.
On return, the result is bound first, then return-expression temporaries are
cleaned up, then the function's remaining locals and parameters.

HUC has no exception unwinding. `panic` terminates the process after
implementation-defined diagnostic output; it need not run pending destructors.

#### 6.5.1 Temporary values

A temporary is an unnamed value created during expression evaluation, such
as a function result used as a method receiver or a discarded constructor
result. A temporary that has not been transferred elsewhere stays alive until
the end of its **full expression**. At that boundary, remaining active
temporaries are destroyed in reverse order of completed initialization.
Basic temporaries have no `drop`, but their lifetimes end at the same boundary.

A full expression includes its nested operands and argument evaluations.
Its boundary is defined by the enclosing construct:

| Construct | Temporary cleanup boundary |
|---|---|
| Expression statement, including assignment | After the whole expression finishes, including any destination replacement, before the next statement |
| Local declaration initializer, including a `for` header binding | After the declared value is fully initialized, before the next statement or first loop condition |
| `return expression;` | After binding the return value, before cleanup of the function's remaining locals and parameters |
| `if`, `while`, or `for` condition | After computing and retaining the condition result, before entering the chosen branch/body or leaving the loop |
| `for` initialization expression | After that expression finishes, before the first condition |
| Each expression in a `for` update list | After that expression finishes, before the next update or condition |
| Field initialization | After that field is initialized, before the next field initializer or the constructor body |

Each evaluation of a loop condition or individual update has its own boundary.
A header binding is not a temporary; its lifetime follows section 7.3. The field
rule covers both declaration initializers evaluated during construction and
explicit constructor initializer entries. The expression after `field =`
is one full expression, including any nested call arguments; the field itself
is not a temporary.
`construct_at` initializes its supplied destination, not an intermediate
temporary. Its helper temporaries belong to the enclosing full expression,
as for other call operands. The constructed value is not automatically
destroyed when that expression ends.

Parentheses, nested calls, individual arguments, and operands of `&&`, `||`,
and `?:` do not introduce earlier boundaries. Temporaries from evaluated
operands stay alive until the enclosing full expression ends. Unevaluated
operands create no values and require no cleanup. Calls made during an
expression have their own local and temporary cleanup inside the callee;
they do not end the lifetimes of the caller's unconsumed temporaries.

For example, assume `make_text()` returns an Advanced `Text`, `view()`
returns a non-owning `View` into it, and `print` uses the view only during
the call:

```huc
print(make_text().view()); // Text stays alive through print, then is destroyed

let view: View = make_text().view(); // Text is destroyed at this semicolon
print(view); // undefined behavior: accesses the destroyed Text's storage
```

Giving the owning value a name makes its lifetime explicit:

```huc
let text: Text = make_text();
let view: View = text.view();
print(view); // text is still alive
```

There is no lifetime extension for a pointer or view stored in a local,
returned, or passed to another function. The same applies to a view obtained
from a condition temporary: keeping that view does not keep its source alive
in the body. Raw-pointer lifetime mistakes remain unchecked.

This rule does not postpone destructive relocation. When an Advanced
temporary is transferred, its source becomes inactive immediately and
receives no cleanup at the full-expression boundary. The destination follows
its own lifetime. In particular, a value transferred into a by-value parameter
is destroyed by the callee unless transferred onward; returning an observer
of that parameter does not extend its lifetime.

Direct construction in a named local, field, parameter, or return result
creates no intermediate temporary. That destination follows its normal
lifetime, not the surrounding expression's temporary cleanup boundary.
An active discarded result, such as `make_text();`, is destroyed at the end
of that statement. The existing rules for `&` are unchanged: it does not
materialize a temporary or make `&make_text()` valid.

### 6.6 Explicit logical copying

`copy expression` requests a distinct logical value. An abstract structure
never supports whole-value copying, even if it is Basic. Copying an abstract
base part in place inside a derived object is a separate operation
(section 4.10.11).

Any other type **supports copying** if it is Basic, is an Advanced
structure with a written or generated `copy` method, or is an array whose
element type supports copying.

- For a Basic type, it performs the ordinary copy.
- For an Advanced structure, it calls the type's `copy` method, with the
  effective signature `fn copy(&self) -> T`. The method is written by the user
  or generated (below).
- For an Advanced array, it copies each element directly into the matching
  destination slot, in increasing index order; every element must support
  `copy` (section 4.7.7). The array needs no `copy` method.
- For a raw pointer, it copies the address and never copies the pointee;
  copying a null raw pointer is valid.

```huc
struct Text {
    let bytes: ByteArray; // probable concrete HUC0 library type

    fn init(&mut self, mut bytes: ByteArray) : bytes = bytes {
    }

    fn copy(&self) -> Text {
        return Text(copy self.bytes);
    }
}

let a: Text = make_text("hello");
let b: Text = copy a;
```

Declaring a `copy` method makes the type Advanced, even if all fields are
Basic. The explicit syntax exposes that logical copying may allocate or
execute arbitrary code. Source code cannot call the `copy` method directly or
take its address; it requests the operation with a `copy` expression.
Destructive relocation itself remains fixed, non-overloadable, and
non-failing. Full assignment, unchecked self-aliasing, and backend rules are
specified in [Value Semantics and Special Operations](value-semantics.md).

A valid `copy` method returns an independent logical duplicate: the original
and its copy must each be destructible without invalidating the other. Owned
resources must be duplicated or given another valid ownership share. This is
HUC's meaning of deep copying; it need not copy every reachable object.
Raw `T*` fields are non-owning and normally copy only their addresses.
Deliberately shared or interned state may remain shared.

A `copy` method must not modify the source object's inline storage or leave
it invalid. It may allocate and update external bookkeeping, such as a
reference count, through an explicitly writable observer. The compiler does
not prove that custom code follows these rules.

For `let b: T = copy a`, the copy result is built in `b` under section 6.2.
For Advanced `b = copy a`, retain the source, destroy old `b`, then copy into
its slot under section 6.3. Every valid evaluated Advanced `copy` calls the
`copy` method; there is no same-storage exception that skips it. Self-copy
assignment is undefined behavior, not an exception to the copy contract.

**Generated copy method.** The compiler generates a `copy` method for a
structure that is not abstract, and only when:

1. the structure is Advanced independently of the generated method;
2. it declares no `copy` method;
3. it is not marked `[nocopy]`, and not explicitly marked `[norelocate]`;
4. every named field supports copying, and its base part, if any, can be
   copied in place under section 4.10.11.

The generated method initializes the destination's named fields in
declaration order, after its base part, if any (section 4.10.11). Basic fields
copy; Advanced fields are copied directly into the matching destination
field. It does not call a constructor, rerun
declaration initializers, or copy into a temporary and then relocate.
Unwritten Basic storage follows the existing aggregate-copy rules, and unnamed
bit-field padding is not a separate field. A Basic structure stays Basic, and
a written `init` does not suppress generation.

```huc
struct Packet {
    let tag: i32;
    let payload: HeapText; // HeapText has a copy method
}

let duplicate: Packet = copy packet; // generated copy method
```

The type author is responsible for whether field-wise copying is correct. A
structure whose raw pointer refers into one of its own fields, such as a view
into an owned buffer, needs a written `copy` method or `[nocopy]`. The compiler
attempts no ownership or alias proof.

**`[nocopy]`.** `struct [nocopy] S` forbids copying `S`. The attribute takes
no arguments and applies only to structure declarations. The type is Advanced
even when all its fields are Basic. It is move-only if relocatable, and
otherwise can be built only in place. Neither a written nor a generated
`copy` is permitted; a `copy` expression on the type is rejected.
A structure containing a `[nocopy]` field gets no generated method because
that field does not support copying.

```huc
struct [nocopy] UniqueTicket {
    let value: u64;
}
```

A written `drop` does not by itself forbid a generated `copy`. For example, a
file descriptor held in an `i32` copies as an integer; that does not acquire
a second descriptor. Its owner must use `[nocopy]` or write a `copy` that
duplicates the resource. Implementations may warn about a generated copy of
a structure with such a `drop` (section 8.4). Adding or removing copy support
changes a public type's copying contract.

#### 6.6.1 Taking a value while keeping its source live

`take place` is a non-overloadable unary operation with the precedence of
`copy`. Its operand must be a place, not a literal or a fresh call result.
Its result is a value, not an alias to the source place.

For a Basic type, evaluate and read the place once using ordinary copy rules.
The source is unchanged. No constructor, destruction, address-taking, or
mutation permission is required beyond that needed to read the place. This
includes fixed Basic values, raw pointers (which are not nulled), bit-fields,
and under-aligned Basic fields. A Basic structure needs no zero-argument
constructor.

For an Advanced type `T`, require a writable, addressable place and a valid
zero-argument constructor expression `T()`. A named local or parameter needs
binding `mut`; fields and indirect places need the same writable access as
extraction in section 6.4. Existing named-root state checks apply. The source
must actually be live, valid, and suitably aligned; indirect lifetime and
pointer validity remain unchecked. Perform these steps in order:

1. Evaluate the source place once and retain its address.
2. Relocate its old value into a separate result, ending the old slot's lifetime
   without running its `drop` or clearing its bytes.
3. Construct `T()` directly in that slot. Its `init` sees the slot's address.
4. Yield the extracted result as a fresh value.

On normal completion the source contains a live replacement. No automatic
cleanup registration or per-field state changes. A tracked Active local stays
Active. The replacement receives the source slot's normal later cleanup; the
result follows ordinary value binding and temporary cleanup. If construction
panics, the program terminates without a rollback guarantee.

```huc
let previous: Buffer = take request.body; // request.body now holds Buffer()
let address: Buffer* = take pointer;     // Basic: pointer is unchanged
```

`take` is not a direct result initializer. In Advanced
`destination = take source`, finish extraction and source reconstruction before
destroying the old destination, then relocate the prepared result into it. Thus
`x = take x` can be valid: it drops the freshly constructed replacement, not the
extracted result. This does not create a same-storage exception for ordinary
`x = x`. A discarded Advanced `take` result is destroyed at the end of its full
expression.

The Advanced type's `T()` must leave a usable replacement for this operation;
it need not be cheap or empty. `take` preserves the slot's lifetime but does not
prove other invariants of its enclosing object. Without a suitable default,
extract directly and use `construct_at` with an explicit replacement, or
exclude the slot from cleanup. Generic code may use `take` for any Basic type
or an Advanced type with the required constructor and writable source.

On an inexact place or a `base` part, `take` acts on the base part and keeps
the object's hidden pointer. In a virtual hierarchy it is the only way to
move a base part out and keep the object: `construct_at` cannot put a
replacement back (section 4.10.7).

### 6.7 Manually managed storage

Allocation and deallocation are explicit library or external operations.
Copying a raw pointer does not create cleanup responsibility. Structures that
manage resources must release them in `drop`; raw-pointer fields do not
destroy or deallocate their pointees.

An Advanced value can be extracted with `*pointer` through `mut T*`, under
the programmer-managed cleanup rules in section 6.4. The old slot is inactive,
not an empty live value, and must be excluded from destruction until a new
value is constructed there. This operation does not deallocate the storage.

Two non-overloadable HUC0 intrinsics manage these lifetimes:

| Expression | Required state of the destination/pointee | Result |
|---|---|---|
| `construct_at(pointer, value)` | Writable storage suitable for `T`, live or inactive | `void`; a new live `T` occupies the slot |
| `destruct_at(pointer)` | A live `T` | `void`; the slot becomes inactive |

Both infer `T` from a first operand of type `mut T*`. The pointer binding
itself may be fixed. `T` must be a complete runtime object type, not `void`
or `never`. Pointer slots are valid destinations when the supplied pointer has
the appropriate pointer-chain type. There is no additional type operand,
untyped-address overload, or `std::` spelling.

The pointer must be non-null and designate valid, writable storage of
sufficient size and alignment for `T`, within its allocation's lifetime.
A cast alone does not establish these conditions or end a previous value's
lifetime. Neither intrinsic allocates or deallocates the destination storage,
changes the pointer address, or adds automatic cleanup registration. A
constructor or `drop` body may of course manage resources of its own.

#### 6.7.1 Construction in supplied storage

`construct_at(pointer, value)` has exactly two operands. It evaluates the
pointer expression once, then initializes the designated slot from the value
expression, evaluated once. The second operand is an **initializer**, not an
ordinary by-value parameter that would first receive its own `T`.

Type checking and initialization follow the same rules as
`let local: T = value`:

- a Basic value is copied and its source remains active;
- an eligible Advanced source is relocated, with the usual `mut` and source
  cleanup rules; `copy source` explicitly requests copying into the slot;
- a direct `T(arguments)` expression constructs in the supplied slot, so
  `init` observes its final address. A direct function-result initializer
  likewise uses that slot as its result destination under section 6.2,
  including through nested direct return calls or copies without inlining.

The intrinsic evaluates the destination pointer once, prepares initializer
inputs using the Advanced-assignment rules of section 6.3 (including array
literals and selected conditional arms), then ends any old lifetime in the
slot without cleanup. No old `drop` or field cleanup runs. Enclosing objects,
such as a containing structure or backing byte array, remain alive. It then
constructs, calls, copies, or relocates into the slot and returns
`void`. The slot is live on normal completion.

`construct_at` builds exactly its pointee type. Building a base over the base
part of a virtual derived object is the one case in which the enclosing
object does not stay what it was (section 4.10.7).

`construct_at(&item, Item(item.id))` reads the scalar argument before ending
the old lifetime. In `construct_at(&item, make(&item))`, the outer call runs
afterward and must not read the old value. No implicit runtime check or
cleanup-state registration is added. Leaking old resources is the caller's
responsibility. Helper temporaries retain their normal full-expression
lifetimes; no extra expression boundary is introduced.

Examples, each assuming `slot` is inactive before the call:

```huc
construct_at(slot, File(handle)); // direct construction in slot
construct_at(slot, existing); // Advanced transfer; existing requires binding mut
construct_at(slot, copy existing); // explicit copy into new storage
construct_at(number_slot, 42); // Basic initialization; number_slot is mut i32*
```

Use an explicit initializer: `construct_at(slot, T())` for a default
structure constructor, or a value such as `0` for a scalar. There is no
one-operand default-construction form or constructor-argument pack overload.

Constructing over a live value is allowed but skips its cleanup. A retained
copy or relocation source must remain live through the old lifetime ending,
and be distinct and non-overlapping with the destination. Neither construction
nor Advanced assignment has a self-alias no-op. These are unchecked
preconditions, not required runtime checks.

#### 6.7.2 Destruction without deallocation

`destruct_at(pointer)` has exactly one operand and evaluates it once. It
performs the same destruction as automatic cleanup: run `T.drop`, if any,
then destroy inline fields in reverse declaration order, or array elements
in decreasing index order. The slot becomes
inactive after destruction completes normally. Destroying a Basic value
invokes no user code but still ends that value's lifetime.

Through a pointer to a `[base]` structure, `destruct_at` uses the declared
type: it destroys the base part only. When the structure has a virtual `drop`,
it destroys the whole object instead (section 4.10.10).

This is not a direct source-language call to `drop`; direct calls to that
method remain rejected. The intrinsic performs the complete cleanup,
including fields. It neither frees the slot's storage nor promises to clear
its bytes or null the supplied pointer. It returns `void`.

Destroying a null, uninitialized, already destroyed, or extracted slot is
undefined behavior. Repeated destruction is not a no-op. `construct_at` can
start a new lifetime in that slot before a later destruction.

#### 6.7.3 Automatic cleanup and unchecked aliases

Both intrinsics operate through raw pointers. Neither changes an aliased
local's tracked state or the automatic cleanup of an enclosing object,
even for a directly written `&local`. This is the same boundary as pointer
extraction; inlining does not change it.

- After `destruct_at(&local)`, the caller must construct a new live value
  before automatic cleanup or any other value access reaches that slot.
  Ordinary assignment still tries to destroy the old value and is not a
  substitute for `construct_at` here.
- Constructing through a pointer into a root already tracked as Inactive
  does not reactivate that root for named use or automatic cleanup. The
  programmer must manage the constructed value through pointers and destroy
  or extract it before releasing the storage.
- Destruction or extraction of an inline field, including a direct field move,
  does not cancel automatic field cleanup. Restore that field before
  enclosing-object use or cleanup requires it to be live.

`take place` (section 6.6.1) performs extraction and reconstruction together
for an Advanced value. Unlike plain extraction, it leaves a live source for
normal cleanup. For a Basic value it simply copies without changing the source.

In contrast, an Advanced value transferred from a directly named local into
`construct_at` updates that **source** local's tracked state normally. The
ordinary relocation-state checks and direct receiver/address-argument checks
also apply to the intrinsic operands; they do not establish the destination's
lifetime preconditions.

For example, the pointer remains usable as a storage address across this pair:

```huc
// slot points to one live, manually managed File.
destruct_at(slot); // close its resource; keep the backing storage
construct_at(slot, File(new_handle)); // create a new File in that storage
```

Unlike assignment, this explicit pair destroys the old value before even
preparing the initializer's inputs in the second statement. HUC has no
exception unwinding; a terminating panic need not perform pending cleanup.

Incorrect runtime lifetime, alignment, and storage conditions are unchecked
preconditions, not mandatory runtime tests. Static errors such as a read-only
pointer, wrong arity, incompatible initializer, or ineligible Advanced source
require diagnostics. Allocation APIs remain library choices; HUC0 has no
built-in allocating constructor expression.

#### 6.7.4 Target layout queries

`size_of<T>()` and `align_of<T>()` return `usize` constants for the selected
runtime target, never the compiler host. `T` must be a complete runtime object
type; `void`, `never`, and types with recursive inline layout
are rejected. Pointer types, including pointer chains, are complete even when
their ultimate pointee's layout is not yet known.

Size includes padding and is the stride of contiguous `T` slots. Alignment is
the byte alignment required for a `T` address. Both include the effect of
layout attributes on `T` (section 4.9.5). Both queries take no runtime
arguments, evaluate no values, and start or end no lifetimes. A pointer's size
is its own representation size, not its pointee's size. Layout arithmetic for
allocations must be checked for overflow before allocation or pointer use.

#### 6.7.5 Byte arrays as object storage

A `u8[N]` or `c8[N]` array may provide storage for objects of any runtime
object type. Use `construct_at` at an address aligned for `T`, with the
whole object inside the byte array. Type casts alone do not create objects.
The ordinary incompatible-type rules still apply to other typed storage.

```huc
// Example target: File has size 8 and alignment 8. Reserve four slots.
let [align(8), nozero] mut storage: u8[32];
let slots: mut File* = ptr_as<mut File*>(&storage[0]);
construct_at(slots, File(handle)); // only slot 0 holds a File
let file: File = *slots; // extraction: slot 0 no longer holds a live File
// file has automatic cleanup; storage never closes Files by itself.
```

Arithmetic on a typed pointer into the byte array may use its whole region,
including a one-past address, whether or not objects of that type are live
there. Each access or destruction still requires a valid live object; each
construction requires suitable alignment, size, and writable storage.

The byte array remains Basic. Copying its bytes does not transfer or create
any payload objects. Relocating an enclosing Advanced value, however,
transfers the live payload objects at the same offsets into the destination
and ends their source lifetimes without cleanup. Unwritten bytes may travel
with the representation. No runtime payload map, clearing, or scan is needed.
Pointers into the old storage are not updated. Relocating an enclosing object
that carries a live payload of a `[norelocate]` type is undefined behavior
(section 6.13).

Byte-array cleanup does not destroy payload objects. Ending its lifetime ends
any remaining payload lifetimes without cleanup, potentially leaking resources.
The owning container must destroy or extract the live elements before that
happens. A length or tag is a library responsibility. Its `drop` normally
handles this and makes the containing type Advanced. That does not prevent
a generated copy from duplicating its bytes. Such an owner must mark itself
`[nocopy]` or write a `copy` that constructs the live elements in fresh storage.

One aligned slot plus a presence flag supports an inline optional. Separate
byte arrays plus a tag support sum types without overlapping alternatives.
Overlapping unions remain separate design work. None of these rules suppress
automatic cleanup for ordinary typed fields or array elements.

#### 6.7.6 Allocated storage and container bookkeeping

Dynamic containers obtain suitably aligned, sufficiently large storage from
an allocator library. The allocator contract must permit constructing the
chosen `T` values there. `size_of<T>()` and `align_of<T>()` supply its layout
requirements; no allocation intrinsic is required. For a contiguous allocation,
the library establishes capacity for whole `T` slots before using element
pointer arithmetic. Zero capacity may use a null pointer; it permits no
dereference or pointer arithmetic on that null pointer.

A vector maintains `0 <= length <= capacity`; `[0, length)` is its published
live range. Basic values outside that range may remain live after a pop.
Push constructs at `data + length` before increasing length. Pop extracts an
Advanced last element or copies a Basic one, then removes that slot from the
live range. A copied Basic source remains live, but `construct_at` may reuse
its storage without a preceding `destruct_at`. Advanced sources become
inactive on transfer. The old allocation can be freed without destroying
already-transferred Advanced elements; ending the allocation also ends any
remaining Basic lifetimes.

Clear destroys each live element exactly once and sets length to zero. The
library must not publish an unconstructed element or let cleanup reach an
extracted one, including on early returns. An ordinary inline-storage field
containing live `T` objects would receive automatic field cleanup; a
byte-array backing field deliberately does not. No hidden array of drop flags
is needed in either inline or allocated storage.

### 6.8 Raw-pointer binding

Initialization, assignment, argument passing, and return of a compatible raw
pointer copy its address. The source stays unchanged, including when null.
Binding may drop pointee mutation permission but cannot add it. No allocation,
pointee copy, pointee destruction, or resource transfer occurs. A pointer to
a derived structure also converts to a pointer to one of its bases, at the
same address (section 4.10.6).

### 6.9 Function parameters

The parameter type communicates whether a function observes or receives a value:

```huc
fn inspect(widget: Widget*) -> void; // read-only observation
fn mutate(widget: mut Widget*) -> void; // writable observation
fn receive(widget: Widget) -> void; // copies Basic or consumes Advanced Widget
```

Pass `&widget` to observe an inline value. An Advanced by-value parameter
receives the transferred value and its cleanup obligation. An ordinary
`mut Widget*` can also let a function replace a caller's writable value,
subject to the usual source, destination, and lifetime rules.
It can also extract the pointee. Such a function must document that it leaves
the slot inactive and requires the caller to manage source cleanup; the
pointer parameter does not carry the caller's automatic cleanup state.

A direct constructor, call, or Advanced `copy` argument uses the parameter's
storage as its final result slot (section 6.2). Parameter binding is completed
before evaluation of the next argument begins.

An owned receiver is the first by-value parameter. Bind it before ordinary
arguments; a borrowed receiver instead binds an observer first. Owned `self`
is fixed, `mut self` mutable. Direct-result receivers use the parameter's
final slot. For `x = x.transform()`, transferring named Advanced `x` into an
owned receiver happens during assignment preparation, so the old destination
is already Inactive and its destruction is skipped.

### 6.10 Return values

Returning an existing Advanced local requires relocation into the caller's
result location; it makes the source inactive. If the type cannot relocate,
the return is an error. Direct constructors, calls,
and Advanced `copy` results instead forward the caller's result slot through
the chain of direct returns (section 6.2). This guarantee needs no inlining;
it does not apply to an explicitly created named local. Returning a Basic value
copies it. Returning `T*` never transfers or extends the pointee's lifetime.
The return value is bound before return-expression temporaries and active
locals are destroyed (section 6.5.1). Returning an observer into either does
not keep its source alive for the caller.

### 6.11 Value and pointer conversions

Values and pointers do not implicitly convert to each other. Use `&value`
to observe addressable inline storage and `*pointer` to access a live
pointee. Binding from `*pointer` copies a Basic value or requires relocation
of an Advanced value. Advanced extraction requires `mut T*`; the programmer
manages source cleanup (section 6.4). Explicit `copy *pointer` may copy a
copyable pointee without making it inactive.

A derived value does not implicitly convert to a base value either. Write
`as<Base>(value)` (section 4.10.8). Only pointers convert up by themselves.

### 6.12 Checked use of relocated roots

Before an Advanced local or by-value parameter is used, its tracked state
must be Active. The same holds for a Basic one after a `drop` or `forget`
statement names it (section 7.6). This is a required compile-time check in
every compilation mode, not an optional warning. It follows direct transfers
and control flow; it does not track lifetime changes through raw-pointer
aliases.

#### Tracked state

The compiler tracks the state of every Advanced local and by-value parameter,
and of every Basic one that a `drop` or `forget` statement names, at each
point of a runtime function. For a constructor, this includes its
initializer entries, which run in field declaration order before the block.
Borrowed `self` is caller storage and is not a tracked root; relocating it or
its fields is unchecked extraction (section 6.4). Owned `self` is tracked as a
by-value parameter; explicit transfer or lifetime-ending requires `mut self`.
Based on the transfers it tracks, the analysis assigns
one of these states:

- **Active**: the value is live on every path considered;
- **Inactive**: the value has been transferred away, or ended by `drop` or
  `forget`, on every path considered;
- **MaybeActive**: some paths leave the value live and others transfer or end
  it.

Initialization, parameter binding, and assignment of a whole new value make
the place Active. Direct relocation from the place makes it Inactive, including
when its destination is indirect: a possible alias no longer adds a defined
no-op path. A `drop` or `forget` statement also makes it Inactive. Where
control-flow paths with different states meet, the place is MaybeActive.
During assignment, source transfer is recorded before destination
activation. Thus `x = x` leaves the tracked root Active, although its execution
is undefined for an Advanced value; `x = copy x` likewise ends with Active
bookkeeping without making its execution valid.

The analysis follows the evaluation order of section 5.1, including inside
expressions. Operands and arguments are processed left to right, and a
method receiver is processed before the arguments. Each by-value parameter
is bound before the next argument starts. An assignment evaluates its
destination first, prepares its RHS inputs, and replaces the value in the
order specified by section 6.3. In this section, a *call* is a function,
method, or intrinsic call, or a constructor expression `T(arguments)`.
An initializer entry `field = expression` follows ordinary initialization;
calls inside its expression undergo the same checks.

#### Control flow

The checker follows the operations inside runtime conditions, including any
transfers, but does not predict whether a condition is true or false. Both
outcomes of every `if`, loop condition, `&&`, `||`, and `?:` are considered
possible, even for a constant condition. States are combined where paths meet.
An arm of `?:` that names an Advanced local or parameter transfers it only on
that arm's path. Short-circuit operands are likewise checked on the paths
that evaluate them.

Loops use the same rule, including paths back to an earlier point:

- The loop head combines entry state, after any `for` initializer, with the
  state returning from the body and from each `continue`. In a `for`, both
  returning paths run the update list, in order, before reaching the head.
- The condition is checked at the head. Its resulting state feeds the body
  and the condition-false exit. A `for` without a condition has no
  condition-false exit, but can still be left with `break` or `return`.
- After the loop, the state combines the condition-false exit, if present,
  with every `break` that leaves that loop.

The analysis repeats around loop back edges until the states stop changing,
then checks uses against those states. A path ends at `return`, after its
operand is evaluated, or at a call whose result type is `never`, including
`panic`. Code unreachable by this analysis is not subject to this
relocation-state check; ordinary parsing, name resolution, and type checking
still apply.

#### Uses and reinitialization

A use of a tracked place whose state is Inactive or MaybeActive is
ill-formed, and the compiler must issue a diagnostic. A use is any operation
that reads or observes the value: relocating it, `copy`, calling a method on
it, selecting a field, or applying `&` to it or to a field path of it.
Storing into a field is checked twice. Selecting the field is a use when the
destination is evaluated, and the containing root must still be Active after
RHS preparation, before field replacement. So
`x.count = consume_and_count(x)` is ill-formed.

The following are not uses and are permitted in any state:

- assigning a whole new value to the place. After RHS preparation, the old
  value is destroyed if it is still live, using a drop flag when the state
  is MaybeActive, and the place becomes Active. Uses on the right-hand side
  are still checked.
  `x = rebuild(x)` is valid when `x` starts Active: parameter binding
  transfers `x`, and the delayed call reactivates it without an old-value drop;
- compiler-inserted destruction at scope exit, which likewise destroys only a
  live value.

`ptr_as<usize>(&x)` still uses `x` through `&` and does not bypass this check.
A pointer saved before a transfer remains an address, but accessing an inactive
pointee through it is undefined behavior. It may be used to construct a new
value in suitable inactive storage; this does not reactivate the original
name or register automatic cleanup (section 6.7.3).

Fixed locals and parameters cannot be relocation sources (section 6.1), so
their tracked state stays Active after initialization. This does not prove
that unchecked pointer operations have preserved the actual value.

In the following examples, `Widget` and `Job` are Advanced types, for example
because they declare `drop`:

```huc
let mut widget: Widget = Widget();

if (condition) {
    receive(widget);
}

inspect(&widget); // error: widget is MaybeActive here
```

Reinitialize the value on the path that transferred it, or keep the use on
paths where the value is still live:

```huc
if (condition) {
    receive(widget);
    widget = Widget(); // Active again on this path
}

inspect(&widget); // valid: Active on every path
```

A transfer inside a loop is checked by the same rules. Here the next
iteration could try to submit a value that was already transferred:

```huc
let mut job: Job = Job(1);

while (more_work()) {
    submit(job); // error: job may have been transferred in an earlier iteration
}
```

Declaring `job` inside the loop body, or assigning a new `Job` after
`submit(job)`, makes each use Active. A transfer followed by `break` leaves
the value Inactive on that break path. After the loop it may be MaybeActive
if another exit, such as a zero-iteration path, leaves it Active. Transfers
in the condition also affect exit state; short-circuit paths may differ.

#### Checks within one call

Within one call, the checks above follow the argument order. `f(x, x.size())`
is ill-formed because `x` is relocated into the first parameter before
`x.size()` runs; `f(x.size(), x)` is valid. Passing the same Advanced local by
value twice is ill-formed for the same reason. Two additional checks reject
calls that could pass a pointer to a root that their arguments transfer:

- relocating the root of a borrowed receiver while the call's arguments are
  evaluated or bound, directly or inside a nested expression: `x.absorb(x)`,
  `x.absorb(wrap(x))`, and `x.part.absorb(x)`;
- relocating a local or parameter while a later argument is evaluated or
  bound, when an earlier argument of the same call is `&` applied to that
  value or to a field path of it: `f(&x, x)`, `f(&x.payload, x)`, and
  `f(&x, wrap(x))`. Parentheses and `ptr_as<...>(...)` around the earlier
  argument are looked through, and either arm of a `?:` counts, so
  `f(ptr_as<u8*>(&x), x)`, `f(ptr_as<usize>(&x), x)`, and
  `f(c ? &x : &y, x)` are ill-formed too.

The root of a receiver or assignment destination is found by removing
parentheses and field selections and by treating `(&r)->f` as `r.f` and
`*&r` as `r`. An assignment whose destination has root `r`, other than `r`
itself, is checked like a field store. So `(&x)->absorb(x)`,
`(&x)->count = consume_and_count(x)`, and `*(&x) = rebuild(x)` are
ill-formed. This recognition only widens what is rejected. It does not give
`*&r` the cleanup behavior of `r` (section 6.4). A receiver or destination
reached through any other pointer, a call result, or a `copy` result has no
tracked root for these additional checks. Thus `(copy x).absorb(x)` and
`x.next->absorb(x)` are not rejected by them. This does not prove that a raw
pointee remains valid; for example, `x.next` might point into `x` itself.

Only these direct forms are recognized. A pointer formed and used up inside
an argument is not rejected: `f(length_of(&x), x)` is valid. A pointer that
reaches the callee through another call or a constructor is not detected
either, as in `f(identity(&x), x)`. If the callee uses such a pointer, the
behavior is undefined when that use accesses the inactive source value.
Merely passing this check is not a lifetime guarantee for pointer arguments.

These required checks concern relocations already tracked during argument
binding, not the later destruction in Advanced assignment. Extending them to
that event would require additional dependency analysis, which is not
required. Thus `x = make_replacement(&x)` and `x = x.rebuilt()` are not rejected
by new assignment-specific checks, even though accessing the old value after
its destruction is undefined (section 6.3).

#### Unchecked boundaries

The analysis needs no general alias tracking. It follows whole named locals
and parameters, plus the limited source forms listed above. It is conservative:
it can reject code whose unsafe path never runs, because it does not prove
runtime condition results or relationships between conditions.

Raw-pointer access is still unchecked. Accessing an inactive value through a raw
pointer, including one reconstructed from an integer address, is undefined
behavior (section 8.1, section 10). Pointer extraction (section 6.4) does not
update an aliased local's tracked state, so even a later use of that local by
name can escape this check and have undefined behavior. The check is not a
borrow checker and does not make HUC memory-safe.

### 6.13 Non-relocatable types

`struct [norelocate] S` declares that a live `S` is never destructively
relocated. It stays in its construction storage until its lifetime ends. It
may still be mutated, explicitly destroyed, or replaced by a new object at the
same address. The attribute takes no arguments and applies only to structure
declarations.

```huc
struct [norelocate] SelfLinked {
    let value: i32;
    let mut self_pointer: SelfLinked*;

    fn init(&mut self, value: i32) : value = value {
        self.self_pointer = &self;
    }

    fn copy(&self) -> SelfLinked {
        return SelfLinked(self.value);
    }
}

fn make_linked(value: i32) -> SelfLinked {
    return SelfLinked(value);
}
```

**Category and propagation.**

- An explicitly non-relocatable structure is Advanced, even if all its fields
  are Basic. Otherwise an ordinary binding would silently copy it.
- A structure with a non-relocatable base part or inline field is
  non-relocatable.
- An array of a non-relocatable element type is non-relocatable.
- Pointers do not propagate the property: `SelfLinked*` stays Basic, and an
  owner holding only a pointer to such an object stays relocatable.
- The property applies to the whole type, even when an inline container
  currently holds no such elements.

**Relocation is an error.** Every relocation of a non-relocatable type is a
compile-time error, whatever the source (local, parameter, temporary, `*p`,
field, element, or `take`) and whatever the destination. Optional inlining or
named return optimization cannot make such a program valid. Direct results
still work, because they build in their final destination (section 6.2):

```huc
let mut first: SelfLinked = make_linked(1);
let second: SelfLinked = copy first;
let pair: SelfLinked[2] = [SelfLinked(2), make_linked(3)];
let selected: SelfLinked = ready ? SelfLinked(4) : make_linked(5);
let number: i32 = (ready ? SelfLinked(6) : make_linked(7)).value;
```

These need relocation and are errors:

```huc
let third: SelfLinked = first;
let fourth: SelfLinked = take first;
let invalid: i32 = (ready ? first : second).value;
```

A function cannot return an existing non-relocatable local by value; return a
constructor, a direct call, or a `copy` instead. By-value parameters stay
allowed: a direct-result argument is constructed in the parameter's storage,
and the calling convention must not insert a hidden relocation. Passing an
existing named value without `copy` is an error. A non-relocatable parent may
still mutate, replace, or extract its relocatable fields under the existing
rules.

**Assignment and manual storage.** Destroy-first assignment replaces the
value in place: `first = SelfLinked(8)`, `first = make_linked(9)`, and
`first = copy second` end the old object and build a new one in the same
storage. `first = second` is an error. `construct_at` and `destruct_at` work as
usual, and `drop` and `forget` (section 7.6) end a non-relocatable local
without moving it.

**Generated inits and copy methods.** A generated memberwise init that would
relocate a parameter into a non-relocatable field is not generated. The
structure stays valid, other generated inits remain, and a written init can
construct the field directly with an entry such as `item = SelfLinked(value)`.
An explicitly `[norelocate]` structure gets no generated `copy` method,
because copying its fields would copy its address-dependent state. A
structure that is non-relocatable only through a field may still get one; it
copies that field with the field's own `copy` method. `[norelocate]` does not
forbid a written `copy` method; add `[nocopy]` to forbid copying too:

```huc
struct [norelocate, nocopy] Mutex {
    let mut native: pthread_mutex_t; // used by address; never moved or copied
}
```

**Byte storage and foreign code.** A byte array's type does not reveal its
payloads. Relocating an enclosing object that carries a live payload of a
non-relocatable type is undefined behavior. An
inline owner of such payloads should itself be `[norelocate]`. An owner of
allocated storage may move its handle but must not relocate the payloads.
Foreign code that moves storage is the caller's responsibility, and C types
are never implicitly non-relocatable.

Making a public type non-relocatable breaks clients that relocate it.

## 7. Functions and control flow

### 7.1 Runtime functions

```huc
fn add(left: i32, right: i32) -> i32 {
    return left + right;
}
```

Parameters are by value. Raw pointer parameters observe. Advanced
parameters consume. There is no C++-style lvalue reference, rvalue reference,
reference collapsing, or perfect forwarding.

A function whose result type is `never` does not return. Its body must not
reach a `return` or its closing brace. `panic` has result type `never`.

### 7.2 Local declarations

Runtime locals begin with `let` and use `let [mut] name: Type`. The brackets
here mean that `mut` is optional; they are not source punctuation. Fields,
globals, and parameters use the same name-before-type order, but parameters
omit `let`. A binding's `mut` precedes its name; `mut` inside `mut T*`
still controls access to the pointee, not the binding slot.

```huc
let mut count: i32 = 0;
let result: i32 = compute();
let limit: i32 = 100;
```

Locals, parameters, fields, and globals require an explicit type. `auto`, an
omitted `: Type`, the old type-first declaration form, and destructuring
declarations are not accepted.

An omitted initializer on a mutable local performs default initialization
(section 4.6); fixed locals require an initializer. Scalars receive zero,
false, or null, unless `[nozero]` applies; structures invoke their zero-argument
init, and arrays apply the element defaults in index order. No additional
array-constructor spelling or repeat literal is provided.

### 7.3 Conditions and loops

`if`, `for`, and `while` are ordinary control flow in a runtime function.
`if`, `else`, `while`, and `for` may carry branch and loop hints, such as
`if [unlikely] (err)` (section 4.9).

Conditions and loop headers require parentheses. Every `if`, `else`, `while`,
and `for` body requires braces, even for one statement or an empty body.
An `else if` chain may omit an extra pair of braces around the nested `if`:

```huc
if (ready) {
    run();
} else if (waiting) {
    wait();
} else {
    stop();
}
```

A single unbraced statement or a lone semicolon is not a loop body. Returning a
value requires an explicit `return expression;`; a final expression in a block
is not an implicit return.

#### Three-part `for` loops

The header is `for (initialization; condition; updates)`. The two semicolons
are required, but all three clauses may be omitted:

- **Initialization:** one local `let` declaration, one expression, or nothing.
  It runs once, before the first condition. A declaration uses the usual
  `name: Type` syntax and initialization rules; the header's first semicolon
  terminates it.
- **Condition:** one expression, checked before each iteration using the
  normal condition rules in section 7.4. An omitted condition means `true`.
- **Updates:** zero or more expressions separated by commas. They run from
  left to right after each completed iteration, before checking the condition
  again. Each result is discarded. A nonempty list permits one optional
  trailing comma.

```huc
for (let mut index: usize = 0; index < count; index += 1) {
    process(index);
}

let mut remaining: usize = count;
for (let mut index: usize = 0; remaining > 0; index += 1, remaining -= 1) {
    process(index);
}

for (;;) {
    if (finished()) {
        break;
    }
    do_work();
}
```

A header binding belongs to a scope containing the condition, updates, and
body. It is not visible after the loop. The braced body is a nested scope,
entered anew each iteration; its declarations are not visible in the header.
Ordinary binding and shadowing rules apply. The two `index` declarations
above therefore do not conflict.

On normal body exit or a `continue` targeting this loop, active body locals
are destroyed before the updates run. `continue` keeps the header binding
alive. A `break` targeting this loop skips the updates and leaves the loop;
`return` also skips them. On a normal loop exit, including a false first
condition, or on `break` or `return`, active header storage is cleaned up
under the usual scope-exit rules, after any body locals. Relocating a header
value follows the same checked-use and cleanup rules as any other local.

Each update is a separate full expression: its unconsumed temporaries are
destroyed before the next update starts (section 6.5.1). Commas here separate
updates; HUC does not gain a general comma operator. The initializer does
not accept multiple declarations or an expression list, and the condition
and updates do not accept declarations. There is no range-based loop form.

### 7.4 No implicit truthiness

`bool` is required by boolean operators and conditions. Raw pointers
have a built-in explicit contextual conversion to `bool`; integers do not.

### 7.5 Overload resolution

HUC0 has no ordinary function or method overloads. Constructors are the
exception: a structure may declare several inits, and the structure body fixes
its complete init set. Choosing among them uses:

1. exact type matches;
2. built-in lossless numeric promotions;
3. permission-dropping pointer conversion, and conversion of a pointer to a
   base pointer (section 4.10.6).

No user-defined implicit conversion participates. A derived value does not
match a parameter of a base type (section 4.10.8). A tie is a diagnostic.

There is no ADL. Unqualified lookup uses lexical scopes; qualified lookup
uses its named namespace or type. Argument types never add free-function
candidates. A method name cannot also name static functions.

An argument whose type depends only on literals, such as `1` or `1 + 2`, is
matched before its type is fixed:

- it is an exact match for its default type;
- it matches any other type of the same kind that can represent its value at
  the level of a lossless promotion (this section, rule 2).

A candidate is viable only if the literal-only expression's value fits its
type, and any bit operator in it is valid for that type. Otherwise the
candidate is skipped rather than reported. So with inits taking `x: u8` and
`x: i32`, `V(200 + 100)`, whose exact value is `300`, skips the `u8` init and
picks the `i32` one. The fit error applies only when no candidate is viable, or
when there is only one init.

For example, `V(1)` picks an init taking `x: i32` over one taking `x: i64`, and
is ambiguous between inits taking `x: u8` and `x: u16`, which is a diagnostic
as ties are today.

An array literal argument (section 4.7.5) is matched the same way, element by
element. It is an exact match for its default type. It matches another array
type with the same count when each element matches that element type, and
its rank is the worst rank of its elements. A candidate whose count differs,
or whose element type some element doesn't fit, is skipped.

```huc
V([1, 2, 3]);   // inits taking i32[3] and i64[3]: picks i32[3], an exact match
V([1, 2, 300]); // inits taking u8[3] and i32[3]: 300 doesn't fit u8, so i32[3]
V([1, 2]);      // only an init taking i32[3]: wrong count, error
```

### 7.6 Ending a local early: `drop` and `forget`

```huc
drop value;
forget value;
```

Both are statements. Each ends a local's lifetime before its scope ends and
makes it Inactive (section 6.12):

- `drop` runs the complete cleanup now, as the scope end would have: the
  type's `drop` method, then fields in reverse declaration order, or array
  elements in decreasing index order.
- `forget` runs no cleanup: no `drop` method, and no field or element cleanup.
  It does not relocate, clear, or free anything, so owned resources leak
  unless their ownership moved elsewhere.

Neither moves the object, so both work on a non-relocatable local. The `drop`
statement is the only source form that runs a destructor directly; calling the
`drop` method stays forbidden (section 4.6.1).

```huc
fn update(mutex: mut Mutex*, path: c8*) -> void {
    let mut guard: LockGuard = LockGuard(mutex);
    let mut file: File = open_locked(path);
    write_header(&file);
    drop guard;        // unlock now; file stays open
    write_body(&file); // runs without holding the lock
}                      // file closes here; guard is already Inactive

fn hand_off(mut file: File) -> void {
    let handle: i32 = file.handle;
    forget file;          // file's drop never closes the handle
    adopt_handle(handle); // adopt_handle now owns it
}
```

The rules for both statements:

- The operand is one named, mutable local or by-value parameter whose tracked
  state is Active. It is not `*p`, a field, an element, a temporary, or a
  global; those keep the unchecked `destruct_at` and `construct_at`. Fixed,
  Inactive, and MaybeActive operands are errors, so a fixed binding stays live
  for its whole scope.
- An owned `mut self` is an eligible by-value parameter. Fixed `self` and
  borrowed receivers are not eligible.
- A Basic operand runs no code. The binding still becomes Inactive, so a later
  use is an error until it is assigned again.
- An array operand ends all its elements.
- Either statement may appear in a runtime branch or loop body. At a join it
  counts as a whole-root transfer: the root becomes MaybeActive, scope cleanup
  runs only on paths where it is still Active, using a drop flag where needed,
  and whole-root assignment can reinitialize it. They are statements, so they
  cannot appear inside a condition or other expression.

```huc
let mut file: File = File(handle);

if (done_early) {
    drop file; // closes the file on this path only
}

inspect(&file); // error: file is MaybeActive here
```

Each statement also has an unchecked precondition about the object itself,
because tracked state does not see lifetime changes made through pointers.
The operand rules above apply as always. The two statements differ:

- **`drop` needs a whole live object.** Its cleanup reaches every part of the
  local, so every part must be live. With an extracted field (section 6.4),
  `drop` would destroy that field, which is undefined behavior. Restore the
  field first.
- **`forget` needs only that the local was not ended as a whole.** It touches
  nothing, so parts of the local may be gone or rebuilt:
  - a field, an element, or a base part may have been extracted or destroyed;
  - only a base may have been built over the base part of a virtual derived
    object (section 4.10.7). That object may be the local itself or a part
    of it.

  `forget` then cancels the local's remaining cleanup. It cleans up none of
  what is left: not the other fields, and not a rebuilt base.

Ending the whole local first is undefined behavior for both statements:

```huc
destruct_at(&file); // Ends the actual lifetime; tracked state stays Active.
forget file;       // Undefined behavior: the root is already dead.
```

`drop file;` there is undefined behavior too. So is either statement after
the whole root was extracted through a pointer. No runtime check is required.

## 8. Lifetime and safety model

These rules define HUC's safety limits; they are language requirements, not
just advice.

### 8.1 Raw observers are unchecked

```huc
let mut saved: Widget*;

fn remember(widget: Widget*) -> void {
    saved = widget;
}

fn example() -> void {
    let widget: Widget = Widget();
    remember(&widget);
} // widget's lifetime ends

// Dereferencing saved later is undefined behavior.
```

The compiler does not infer or check a relationship between `saved` and
`widget`.

### 8.2 Conditional relocation

For an Advanced `Widget`:

```huc
let mut widget: Widget = Widget();

if (condition) {
    receive(widget);
}

inspect(&widget); // error: widget may have been transferred
```

The source is inactive if the branch was taken, and active otherwise. After
the `if` it is MaybeActive, so using it there is a compile-time error
(section 6.12). Assigning a new value to it begins a new lifetime, after
which it may be used again. Cleanup still occurs exactly once, using static
control-flow knowledge or a drop flag where needed.

### 8.3 Data races

Concurrent conflicting access without the synchronization required by the HUC
memory model is undefined behavior. HUC does not infer thread-safety traits.
Atomic operations are provided by a standard library that maps to the target
platform's atomic memory model.

### 8.4 Optional diagnostics and sanitizers

Implementations may warn about likely dangling pointers, null dereferences, or
access to inactive storage through raw pointers, and obvious Advanced
self-assignment, overlap, or destroy-first dependencies. Such warnings do not
make the unchecked assignment cases required errors. Debug modes may insert
checks. These facilities must not be presented as a language guarantee and
their absence must not change the meaning of a well-defined program.

Implementations are encouraged to warn when `?:` selects a named Advanced
local or parameter into a temporary that is only observed through member
access or discarded, as in `(c ? a : b).size()` (section 5.1). The warning
should suggest `(c ? &a : &b)->size()`, or a named binding when consumption is
intended. Initializing, returning, or passing an owned result through `?:`
gets no such warning.

Implementations are also encouraged to warn about two inheritance mistakes:

- `destruct_at` through a pointer to a virtual `[base]` structure that has no
  virtual `drop`, which cleans up only the base part (section 4.10.10);
- `construct_at` given the address of the `base` part of a virtual structure,
  as in `&object.base`, which does not repair the object (section 4.10.7).

Implementations are encouraged to warn when a `copy` expression uses
generated field-wise copying for a structure or base part whose written
`drop` has a nonempty body (sections 6.6 and 4.10.11). This is advice, not
an error: a `drop` that only logs destruction can be correct for both
copies. An empty `drop`, including an empty virtual one, does not trigger
this warning.

If field-wise copying would duplicate an owning handle, suggest `[nocopy]`
or a written `copy` for a non-abstract structure. An abstract base cannot
declare `copy`. Its author can mark it `[nocopy]` to prevent generated
copying of its part. A non-abstract derived type that needs to be copyable
can write its own `copy` and construct a valid new base part through `init`.

The section 6.12 check on named locals and parameters is not one of these
optional facilities. It is required in every compilation mode.

## 9. Foreign interfaces

HUC's foreign boundary is C. [C Integration](c-integration.md) is the normative
definition; this section gives the short form.

A module reaches C through C blocks. A C block is `extern "C"` followed by
braces. Its body is C text, which a Clang library embedded in the compiler
compiles:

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

- **C blocks.** A C block appears only at the top level of a module. All C
  blocks of one module form one C translation unit, in strict C23. Importing a
  module brings its macros and C declarations into the importer's C blocks.
- **C names.** HUC code names C functions, types, globals, and enumeration
  constants through `c::`, in the current module's C context. There is no
  program-wide lookup. A macro is not a C entity, so HUC code cannot read one
  through `c::`. A `static` function or global belongs to the module whose C
  blocks contain it. C blocks take no `pub`. `c` is reserved as a namespace
  name. After `::`, `.`, or `->`, a keyword is read as a name, so a C name such
  as `c::copy` can be written.
- **Order.** C blocks are read in order. A `c::` name needs a declaration in a
  C block above the use, or in an import (section 2.2). HUC code sees each C
  entity as C code at that position would: a function needs only a
  declaration, but a structure is complete only when its definition is above
  the use.
- **Types.** Clang supplies every C type, layout, and calling convention. C
  integer types map to HUC's exact-width types for the target, `char` maps to
  `c8`, and a pointer maps to `T*` or `mut T*`, following `const`. C types are
  Basic. An incomplete C type is opaque and usable only behind pointers.
- **Calls.** HUC calls external, `static inline`, and variadic C functions
  directly. A C construct that HUC cannot use directly, such as a function-like
  macro, goes through a small helper function written in a C block.
- **Values at the boundary.** Only C-representable values cross by value:
  scalars, pointers, and C types. A HUC structure does not, even when the
  layout attributes of section 4.9 make its layout match a C structure. An
  Advanced HUC value reaches C only by pointer, or through an export designed
  for it. Resources cross as raw pointers or handles; copying or passing a raw
  pointer does not itself establish or release any cleanup obligation.
- **C calling HUC.** A function marked `callconv(c)` uses the C ABI. Its name
  can be passed where C expects a matching function pointer; an unmarked
  function there is a diagnostic. Adding `export` gives it a C name, so that C
  can also call it by name. `pub` controls which HUC files may name a
  declaration, not its link name. Only `main` and exported functions need link
  names visible outside the program; other HUC definitions may stay internal
  to it.

**Non-returning functions.** A C function that C declares non-returning, such as
`abort`, is a foreign function returning `never`. A call to it has no normal
successor in HUC control flow. If the function returns normally despite its
declaration, behavior is undefined. A C `cold` attribute alone makes no such
promise. `never` is allowed only as a result, not as a parameter or stored
value.

**Non-local exits.** HUC has no exceptions, and foreign exceptions must not
unwind through HUC frames. A `longjmp` that crosses a HUC frame is undefined
behavior. HUC code cannot call a C function that returns twice, such as
`setjmp`.

**Not supported at first.** `_Atomic` types, `volatile` bit-fields, and C
pointers to under-aligned data. C++ interoperability is out of scope; it may
be added through C ABI adapters or a separate binding design.

The HUC0 compiler lowers directly to LLVM IR, with explicit HUC construction,
relocation, and cleanup. This does not define a stable HUC binary ABI. The
backend lowers each foreign signature according to the selected target's C ABI,
using Clang's description of it; LLVM IR types alone are not that contract.
The translator is implemented in C++20 and emits LLVM IR, not C or C++.

## 10. Undefined behavior summary

The following list is representative rather than exhaustive:

- invalid raw-pointer dereference or arithmetic;
- same-storage or overlapping retained sources in Advanced assignment,
  including direct `x = x` and `x = copy x`;
- an assignment's delayed operation or cleanup using a value or resource
  invalidated by destination destruction, or RHS preparation invalidating
  the retained destination address;
- access to inactive Advanced storage outside the section 6.12 check,
  including through raw pointers or untyped addresses, or by name after
  pointer extraction that did not update an aliased local's tracked state;
- destroying an inactive slot after pointer, field, or element extraction,
  including automatic local or enclosing-object cleanup that extraction did
  not cancel;
- reading or ordinarily assigning to an extracted field/element before
  reconstruction, or transferring an enclosing inline object with inactive
  fields;
- violation of an external function's contract;
- out-of-range unchecked indexing;
- signed overflow, invalid shifts, and integer division by zero;
- data races;
- accessing a value through an incompatible pointer type;
- writing actually fixed storage through a cast pointer or integer-address round
  trip;
- raw slot manipulation that violates ownership or cleanup obligations;
- `destruct_at` on an inactive slot;
- relocating an enclosing object that carries a live payload of a
  `[norelocate]` type (section 6.13);
- `drop` or `forget` on a local that was already ended as a whole, or `drop`
  on a local with an inactive or rebuilt part (section 7.6);
- breaking a `noalias` parameter's rule (section 4.9.7);
- a C function declared non-returning that returns normally;
- a `longjmp` that crosses a HUC frame;
- using the result of a `ptr_as` conversion to a derived structure when the
  object is not of that structure (section 4.10.6);
- pointer arithmetic or indexing on a pointer to a `[base]` structure that
  does not point into an array of exactly that structure (section 4.10.6);
- calling a method on a virtual derived object, or using or destroying it
  whole, after `construct_at` built only a base over its base part
  (section 4.10.7);
- reading uninitialized storage;
- returning or storing an observer and later using it after its pointee dies.

Because undefined behavior is part of HUC's low-level contract, a compiler may
optimize on the assumption that it does not occur.

## 11. Current design boundaries

The following require separate proposals. This list describes the current
design, not the complete set of features that release 0.1 might leave
unimplemented:

- checked references or lifetime analysis;
- fill/repeat array literals and dedicated multidimensional views;
- representation reinterpretation with `bit_as`;
- multiple inheritance, interfaces, run-time type information, and the other
  items of section 4.10.12;
- exceptions and stack unwinding;
- coroutines and async suspension;
- shared ownership as a primitive type;
- user-defined move/relocation constructors or assignment operators;
- arbitrary implicit conversions;
- user-defined operator overloading;
- dynamic runtime reflection;
- the caller's source position, the column, and the function name
  (section 3.5);
- user-defined attributes;
- a stable HUC-to-HUC binary ABI;
- C++ interoperability and general function types
  ([C integration](c-integration.md), section 11);
- separately compiled HUC packages.

Shared ownership, when needed, should initially be ordinary library types.
Such Advanced handles use normal destructive relocation; copying them
explicitly exposes reference-count changes.

## 12. C++ comparison

The closest C++ equivalents are conceptual, not the backend representation:

| HUC | Approximate C++ |
|---|---|
| No ADL; argument types never add lookup candidates | Unqualified calls can use [argument-dependent lookup](https://eel.is/c++draft/basic.lookup.argdep) |
| Explicit `self` receiver; `self` is the object, `&self` its address | Implicit-object member functions use a `this` pointer; C++ also supports [explicit object parameters](https://eel.is/c++draft/dcl.fct) |
| `impl T { ... }` defines members and may add ordinary members | [Out-of-class `T::f` definitions](https://eel.is/c++draft/class.mfct), with the member declared inside the class |
| A function without a receiver in a structure or `impl`, called as `T::f(...)` | A [static member function](https://eel.is/c++draft/class.static); C++ also permits calling it through an object |
| Forward declarations and incomplete structures; definitions, when required, follow in the same file | `struct S;` and function declarations; [incomplete types](https://eel.is/c++draft/basic.types.general) cannot yet support operations needing their layout |
| `T*` | `const T*` for a non-pointer `T` |
| `mut T*` | `T*` for a non-pointer `T` |
| `&value` | `std::addressof(value)` or `&value` |
| `ptr_as<usize>(pointer)` | A raw data pointer converted to `std::uintptr_t` |
| `copy a` | Copy construction, explicitly selected |
| Advanced binding from `*p` | Move construction from `std::move(*p)`, except HUC ends the source lifetime and requires manual source cleanup management |
| Advanced binding from `value.field`, `p->field`, or `items[i]` | Move construction from the corresponding `std::move(place)`, except HUC ends the source lifetime without cancelling enclosing cleanup |
| `take place` | For Advanced values, extract and default-construct a replacement, conceptually like exchange; Basic values instead copy without resetting the source |
| `fn copy(&self) -> T` | A copy constructor that runs only for an explicit `copy` |
| `struct [nocopy] S` | `S(const S&) = delete;` |
| `struct [norelocate] S` | `S(S&&) = delete;`, with guaranteed elision for direct results |
| `struct [base] B` with `struct D : B` | A class and a class derived from it; in C++ every class can be a base unless it is `final` |
| `struct [virtual] S` | A class with a virtual function; C++ adds the hidden pointer without a mark |
| `fn [virtual] f`, `fn [abstract] f`, `fn [override] f` | `virtual f()`, `virtual f() = 0`, and `f() override`; C++ lets `override` be left out |
| `self.base.f()` | `Base::f()` |
| `fn [virtual] drop` | A virtual destructor |
| `destruct_at(p)` through a base pointer, with no virtual `drop` | The cleanup step of `delete p` through a base pointer with no virtual destructor, which is undefined in C++; HUC cleans up the base part and nothing else |
| `as<Base>(value)` | `Base b = d;` or `Base b = std::move(d);`, which C++ accepts with no cast; HUC also ends an Advanced source and cleans up its derived part |
| `ptr_as<mut Derived*>(base_pointer)` | `static_cast<Derived*>(base_pointer)` |
| `drop x;` | No direct equivalent; like ending `x`'s scope early |
| `forget x;` | No direct equivalent; like `release()` on an owning handle, for a whole object |
| `construct_at(p, value)` / `destruct_at(p)` | `std::construct_at` / `std::destroy_at`, with HUC initialization and cleanup rules |
| `T[N]` | A fixed array value, conceptually like `std::array<T, N>` |
| Aligned `u8[N]` / `c8[N]` backing storage | Byte storage with manually managed payload lifetimes |
| `size_of<T>()` / `align_of<T>()` | `sizeof(T)` / `alignof(T)` |
| `source_file()` / `source_line()` | `__FILE__` / `__LINE__`, with a file name that holds no local path |
| `struct [align(64)] S` / `let [align(64)] x: T` | `struct alignas(64) S` / `alignas(64) T x` |
| `struct [pack(1)] S` | `#pragma pack(1)` around one structure |
| `let [bits(3)] mut mode: u32;` | `unsigned mode : 3;`, with a defined result for out-of-range stores |
| `if [likely] (c)` | `if (c) [[likely]]` |
| `fn [inline]` / `fn [noinline]` | `[[gnu::always_inline]]` / `[[gnu::noinline]]` |
| `[noalias]` parameter | `restrict` in C |
| `fn [callconv(c)] f`, with `export` for a C name | A function in `extern "C"`; `static` when it has no `export` |
| A C block, with its names under `c::` | `extern "C" { #include ... }`, with its names in the global namespace |
| A declaration without `pub` | `static`, or an unnamed namespace, in a `.cpp` file |
| `pub fn` | `export` on a declaration in a C++20 module |
| `pub import a.b;` | `export import a.b;` in a C++20 module |

This comparison is explanatory, not definitional. In C++, `std::move` merely
selects operations such as a possibly user-defined move constructor; the source
object remains alive and is destroyed later. A HUC Advanced transfer is instead
fixed destructive relocation: the source lifetime ends immediately, without
source `drop` or field cleanup. HUC does not inherit C++ value categories,
overload-selected moves, reference collapsing, template substitution rules, or
unspecified operand order.

## 13. Conformance and evolution

The driver exposes:

```text
huc lower <root.huc0> --out-dir <llvm-directory>
```

`lower` follows imports and reads both hand-written and generated root files.
There is no separate input mode for flattened files.

C blocks depend on inputs outside the HUC0 file, such as headers and
preprocessor settings. `lower` takes them from a dependency record, given as an
explicit input, or from the command line when there is no record
([C integration](c-integration.md), section 8).

Every implementation must report its language revision, supported feature
subset, and target triple. Release 0.1 need not implement the entire draft.
Within its declared subset, it must preserve the specified rules and diagnose
unsupported constructs or operations when the language rules require them to
be processed.
Rejection because a feature is not yet implemented must be distinguished from
invalid HUC. Feature experiments must
be opt-in and must not silently change the specified semantics.

The language specification, not LLVM behavior, is authoritative. HUC semantic
analysis and lifetime lowering precede LLVM IR generation. LLVM optimizations
must preserve every defined HUC behavior; LLVM does not infer HUC ownership.
The translator and the driver are C++20 programs. The initial backend is
LLVM IR, not generated C or C++.
