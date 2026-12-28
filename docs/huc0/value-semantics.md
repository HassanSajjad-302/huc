# HUC Value Semantics and Special Operations

Status: current design decision for HUC0

This document explains how HUC creates, copies, transfers, replaces, and
destroys values. It gives the exact rules and compares them with C++20.

The comparison concerns how values and resources behave, not source
compatibility. HUC deliberately lets users customize fewer operations.

A few terms used throughout:

- **Source** and **destination**: where a value comes from and where it goes.
- **Slot** or **place**: a storage location, such as a variable or field.
- **Inline value**: a `T` stored directly, rather than a `T*` holding
  its address.
- **Pointee**: the object a pointer points to.
- **Binding**: giving a value to a destination, such as a new local or
  parameter.
- **Active**: the slot contains a live value. An **inactive** slot must be
  reinitialized before it can be used as a value again. It must not be
  destroyed; section 7.3 explains who prevents that cleanup.

## 1. Values and raw pointers

HUC uses two related type forms:

| HUC type | Meaning | Binding behavior |
|---|---|---|
| `T` | An inline `T` value | Basic values copy implicitly; Advanced values never do |
| `T*` | A nullable, unchecked, non-owning pointer | Copies one address |

HUC has no general reference type that aliases another variable. Raw pointers
never destroy or deallocate their pointees. Resource-managing structures use
the same `copy` method, `drop`, and relocation rules as other Advanced values.

Address-taking uses the non-overloadable unary `&` operator:

```huc
let value: Widget = Widget(7);
let observer: Widget* = &value;
```

Pointer chains such as `T**` are ordinary HUC0 raw-pointer types. Each `*`
adds another non-owning level; no level adds ownership or lifetime tracking.
Unary `&` accepts an addressable place: it returns
`T*` for a fixed place and `mut T*` for a writable place. Applying it to a
pointer slot adds one pointer level, so `&p` where `p` has type `T*` produces
`T**` (or `mut T**` for a writable slot). Its operand is evaluated once
without transferring a value, creating a temporary, extending storage
lifetime, or changing cleanup state. Binary `&` remains bitwise AND.

`&pointer` addresses the pointer slot, not its pointee. Ordinary functions
can receive this typed pointer directly. If an integer address is needed,
use `ptr_as<usize>(&place)`; convert it back with `ptr_as<T*>(address)`, using
the appropriate pointer type. The cast evaluates its operand once and
does not transfer a value, extend a lifetime, or change cleanup state.

The integer carries no access permissions or lifetime metadata. The programmer
must respect alignment, access type, valid representation, and cleanup.
Writing actually fixed storage remains undefined behavior after a cast. Byte
access through `u8*` or `c8*` performs no lifetime or cleanup operations.

`&` still requires a tracked local or parameter to be Active, even when its
result is cast to an integer. A Basic local declared `[noinit]` is tracked
too. Manual-storage code can retain a pointer before transferring the value,
set the active flag of the local first (section 9.5), or use byte-array
storage; taking a pointer does not keep the old value alive. Section 7.5
defines the checked-use boundary.

Declarations use `name: Type`. `mut` before the name controls the slot;
`mut` inside a pointer type controls the pointee:

```huc
let observer: T*; // fixed field; constructor obligation
let observer: mut T*; // fixed field; writable T; constructor obligation
let mut observer: T*; // reseatable field; defaults to null
let mut observer: mut T*; // reseatable field; writable T; defaults to null
```

These are field forms. A fixed local requires an explicit initializer,
unless it is marked `[noinit]` and assigned once later (section 4.2). Each
constructor must initialize fixed fields that lack declaration initializers.
Omitted mutable pointer fields default to null. A global follows the rules
of a local: it may have any type, it is initialized in declaration order
before `main`, and it is destroyed in reverse order after `main` returns
(specification section 2.2.2).

A fixed structure prevents assignment to its inline fields. A `mut T*`
field still allows mutation of the separate pointee, but not replacement of
the pointer stored in that field. Each layer keeps its own permissions.

Relocating a named Advanced value or assigning to a named slot requires
binding `mut`. Compiler-inserted destruction does not. Fresh unnamed results
need no binding `mut`: there is no source declaration on which to write it.

```huc
let file: File = open_file("input.dat");
consume(make_widget(7));
```

Direct constructor initialization, described in section 4, creates no
intermediate source place. Copying a raw pointer leaves it unchanged, even
when null, and never transfers or extends the pointee's lifetime.

## 2. Basic and Advanced types

Every complete runtime type is either **Basic** or **Advanced**.

**Basic values copy implicitly; Advanced values never do.** For an existing
Advanced source, ask a second question: can it relocate? If yes, ordinary
binding from an eligible source transfers its representation and ends its
lifetime without cleanup. If no, that binding is an error. It never falls
back to `copy`.

For distinct live objects of one type `T`, with writable places where
required:

| Operation | Basic | Relocatable Advanced | Non-relocatable Advanced |
|---|---|---|---|
| `let a: T = b;` or `a = b;` | Copy; `b` stays live | Relocate; `b` becomes inactive | Error |
| `let a: T = make();` | Hand the result to `a` at return | Hand the result to `a` at return | Construct in `a` across the call |
| `a = make();` | Evaluate the result, then store | Drop the old value, then receive the factory result in `a` | Drop the old value, then construct in `a` across the call |
| `copy b` | Ordinary copy | Logical copy if supported | Same; no relocation |
| `take b` | Copy; `b` is unchanged | Extract and construct `T()` in the source, if valid | Error |
| Scope exit for a live value | No cleanup | Run applicable structure, base, or element cleanup | Same |

Initialization has no old value to destroy. Advanced assignment destroys the
old value if active, and then it builds its right side in place. Only an
operand marked `old` runs before that (section 8).
After a transfer from a named local or parameter, the compiler tracks it as
inactive. Extracting a field, element, or pointee does not cancel the cleanup
of its containing or aliased root (specification section 6.4).

Only an evaluated explicit `copy` requests duplication of an Advanced value.
For structures it uses the `copy` method that the structure declares; arrays
copy their elements directly. An Advanced structure that declares no `copy`
method cannot be copied. No under-aligned Advanced field is permitted;
even Basic fields have address and constructor restrictions (specification
section 4.9.5).

Basic types are:

- scalar arithmetic and boolean types;
- closed enums, including those without a named zero (specification section 4.1.1);
- raw pointers;
- function values, plain and `[virtual]` (specification section 4.11). A
  function value is copied like a raw pointer. It owns nothing, and
  destroying it does nothing;
- [native unions](huc0-specification.md#412-native-unions), even when
  a member is an Advanced type;
- arrays of Basic elements;
- structures whose fields are all Basic, which declare neither a `copy` method
  nor `drop`, and which are marked neither `[nocopy]` nor `[norelocate]`.

Advanced types are:

- arrays of Advanced elements;
- structures containing at least one Advanced field;
- structures declaring a `copy` method or `drop`;
- structures marked `[nocopy]` or `[norelocate]`.

Having `init()` alone does not make a structure Advanced. A raw `T*` is Basic
even when `T` is Advanced; it copies only the observer address. In contrast,
an inline Advanced field or base part makes its containing structure Advanced.
An array is Basic exactly when its element type is Basic. A byte array is
therefore Basic, even when used as manual backing storage; a container must
declare `drop` or otherwise be Advanced to get destructive whole-value transfer.

Declaring a `copy` method intentionally makes an otherwise Basic structure
Advanced.
Otherwise ordinary binding could silently bypass the custom copy behavior:

```huc
struct Ticket {
    let id: u64;

    fn init(&mut self, id: u64) : id = id {
    }

    fn copy(&self) -> Ticket {
        return Ticket(probable_issue_related_ticket(self.id));
    }
}

let mut original: Ticket = Ticket(100);
let moved: Ticket = original; // destructive relocation; copy is not called
let copied: Ticket = copy moved; // calls Ticket's copy method
```

Basic and Advanced are category names, not keywords or declaration modifiers.
The compiler determines the category from the rules above.

A token containing only scalars can use `[nocopy]` to become Advanced when its
author wants to prevent copying:

```huc
struct [nocopy] UniqueTicket {
    let value: u64;

    fn init(&mut self, value: u64) : value = value {
    }
}
```

`UniqueTicket` can be relocated but cannot be copied (section 6.5). The
attribute is not a type-category keyword; the category still follows from the
rules above.

## 3. Special operations

HUC lets a type define three lifecycle methods:

```huc
fn init(&mut self, ...) : field = initializer, ... {
    // construction body
}

fn copy(&self) -> T {
    // return an independent logical duplicate
}

fn drop(&mut self) -> void {
    // release non-field resources
}
```

Their roles are:

| Operation | User customization | Invocation |
|---|---|---|
| Construction | `fn init(...)` | `T(...)` |
| Ordinary copy of a Basic type | None | Ordinary binding or `copy` |
| Logical copy of an Advanced structure | `fn copy(&self) -> T`, with a body or as a fieldwise copy | Only requested by `copy` |
| Logical copy of an Advanced array | None | `copy` applies logical copy to each element |
| Destructive relocation initialization | None | Ordinary binding of an Advanced value |
| Destructive relocation assignment | None | Ordinary assignment of an Advanced value |
| Destruction | `fn drop(&mut self) -> void` | Inserted by the compiler, or `drop name;` for a local |
| Field destruction | None | Inserted after `drop`, in reverse field order |
| Cancelling a local's cleanup | None | `name.[active] = false;`, which destroys nothing |

Two attributes switch off default operations: `[nocopy]` forbids `copy`
(section 6.5), and `[norelocate]` forbids relocation (section 7.2). A third,
`[fieldwise]`, writes an `init` or a `copy` from the fields, in one line
with no body (sections 4 and 6.4).

This is deliberately smaller than C++'s special-member system. In particular,
there is no user-defined move constructor, relocation constructor, or
move-assignment operator.

## 4. Construction

A constructor is a runtime method named `init`:

```huc
struct Point {
    let x: i32;
    let y: i32;

    fn init(&mut self, x: i32, y: i32)
        : x = x,
          y = y,
    {
    }
}

let origin: Point = Point(0, 0);
```

The expression `Point(0, 0)` constructs `origin` in its own storage.
The same is true for a direct constructor in an aligned field, the slot of
`init_at`, or the replacement phase of Advanced assignment. Its `init`
sees that place even without optimization.

Crossing a call is different. A fresh relocatable argument is handed to the
parameter at call entry; a fresh relocatable result is handed to the caller
at return. Neither handover promises to preserve the constructor's address.
A non-relocatable value keeps its place across both boundaries (section 8.2).

Constructor initializer entries use `field = expression`. Write the
target field above the `init`. In an inline method the expression and
the block see the complete structure, so they can use later members.
Each entry initializes its field as an ordinary `let` initializer would,
using that field's storage. Entries follow three rules.

1. must follow field declaration order;
2. are evaluated left-to-right;
3. initialize each field before the constructor body executes.

Every fixed field requires a declaration initializer or a constructor entry.
An omitted mutable scalar becomes zero. An enum therefore needs a
named zero when default-initialized. An omitted mutable pointer
becomes null, and an omitted mutable structure is default-initialized. Arrays
default-initialize their elements in increasing index order. `[noinit]` on a
mutable field skips all of this, for any type. The program then builds the
value itself (section 4.2). An initializer entry for such a field still runs.

A structure has the inits that it declares, and no others. A structure
that declares none cannot be built. Many inits only pass each parameter to
the field of the same name, as `Point`'s does above. `[fieldwise]` writes
such an init in one line, with no entries and no body:

```huc
struct Point {
    let x: i32;
    let y: i32;

    fn [fieldwise] init(&mut self, x: i32, y: i32);
}
```

- **Each parameter names a field.** After the receiver, each parameter has
  the name of a field that the structure declares above the init. The
  parameters stand in field order, and a field may be left out.
- **A field without a parameter** gets its declaration initializer or, for
  a mutable field, its default. A `[noinit]` field is left alone.
  Fixed-field initialization obligations still apply.
- **A call builds each argument in its field.** A fieldwise init is not a
  function that a call runs, and no parameter stands between an argument
  and its field. With the `Packet` of section 6.4, the text of
  `Packet(7, HeapText("hello"))` is built in the field `payload`, in every
  place where the `Packet` itself is built in place.
- **A parameter has no `mut`,** and it may have any type, also a
  non-relocatable one (section 7.2).
- **With the receiver alone,** `fn [fieldwise] init(&mut self);` is the
  init with no arguments.
- **The two spellings give each field the same value.** They differ in
  three rules. Only a fieldwise init counts in the test for a constant
  initializer of a global (specification section 2.2.2). Its arguments
  are built in the fields, where an ordinary init builds them in its
  parameters and relocates them. And its Advanced parameters have no
  `mut`, where an ordinary init needs it.

See [the full construction rules](huc0-specification.md#46-structures).

`init` does not double as a copy or relocation hook. An overload accepting
another `T` is just an explicitly selected constructor:

```huc
struct ScaledPoint {
    let x: i32;
    let y: i32;

    fn init(&mut self, source: Point, scale: i32)
        : x = source.x * scale,
          y = source.y * scale,
    {
    }
}
```

### 4.1 Construction with a base part

A derived structure builds its base part first. The base part has no name,
so its entry has none: the first entry is an expression alone
([specification section 4.10.9](huc0-specification.md#4109-construction)):

```huc
struct [virtual] Shape {
    let name: c8*;

    fn init(&mut self, name: c8*) : name = name {
        self.announce();          // Shape's version: prints "shape".
    }

    fn [virtual] announce(&self) -> void { probable_print("shape"); }
}

struct Circle : Shape {
    let radius: f64;

    fn init(&mut self, radius: f64) : Shape("circle"), radius = radius {
        self.announce();          // Circle's version: prints "circle".
    }

    fn [override] announce(&self) -> void { probable_print("circle"); }
}

let circle: Circle = Circle(2.0); // Prints "shape", then "circle".
```

The order is: the base part, then the structure's own fields in declaration
order, then the `init` body. While `Shape`'s `init` runs, the object is a
`Shape`. Its `radius` does not exist yet, so a virtual call must not reach
`Circle`'s method.

| Step | C++20 | HUC |
|---|---|---|
| Base part | The base-class initializer, which runs first | The `Shape(...)` entry, written first and with no name |
| No entry | The base's default constructor | The base's zero-argument `init`; an error if it has none |
| Virtual call while the base is built | Reaches the base's version | The same |

### 4.2 A value that is built later

Every place normally gets a value as soon as its storage exists. `[noinit]`
on a `let` with no initializer skips that first value, for any type
(specification
[section 4.9.8](huc0-specification.md#498-skipping-initialization)).
It does not change the type or its category.

**A local.** The compiler knows that no value is there yet. The first whole
assignment builds the value in the local itself:

```huc
let [noinit] mut shape: Shape;       // no value yet: Inactive
if (round) {
    shape = Shape(radius);           // built in place; nothing is destroyed
} else {
    shape = make_square(side);
}
draw(&shape);                        // valid: every path built it
```

- No `init` runs at the declaration, so `Shape` needs no zero-argument
  `init`.
- A use before the value is built is a compile-time error. `&shape` is such
  a use (section 7.5).
- Leaving the scope destroys only a value that was built.

A local without `mut` works too. It is assigned once, and it is fixed from
then on:

```huc
let [noinit] limit: usize;           // fixed, and no value yet
if (argc > 1) {
    limit = parse(argv[1]);          // the one assignment on this path
} else {
    limit = 100;                     // the one assignment on this path
}
resize(&table, limit);               // valid: every path built it
limit = 200;                         // error: it has a value already
```

An assignment to such a local is allowed only where the compiler knows
that it has no value yet. So an assignment that a loop can reach twice is
an error. A path that never uses the local need not build it.

A value that a function builds through a pointer needs one more line.
Section 9.5 describes it.

**A field and a global.** The compiler tracks no state for them, with or
without the attribute. It treats them as holding a value. So the program
builds the value before it is used, and before its cleanup is reached:

```huc
struct Link {
    let [noinit] mut reader: Reader;
    let [noinit] mut writer: Writer;

    fn init(&mut self, path: c8*) {
        let pipe: Pipe = open_pipe(path);    // one call gives both ends
        init_at(&self.reader, Reader(pipe.read_end));
        init_at(&self.writer, Writer(pipe.write_end));
    }
}

let [noinit] mut settings: Settings;         // no startup step
```

| Data | How it gets its value | Before that |
|---|---|---|
| A scalar, a C type, or an array of these | A store | It is unwritten. A read is undefined behavior. A whole-value copy may carry it along |
| A [native union](huc0-specification.md#412-native-unions) or array of them | A store or construction selects a member | Empty is valid. Only the live member contributes lifetime requirements |
| A HUC structure, or an array of them | `init_at`, or an assignment that builds | It is not there. Using it, cleaning it up, or copying the enclosing value is undefined behavior |

- A field's cleanup is reached when the enclosing value is destroyed. A
  global's cleanup is reached in its turn after `main` returns.
- An Advanced field or global must not be assigned before it is built. The
  assignment would first destroy a value that is not there.
- A `copy` method does not lift the rule on copying the enclosing value.
  A container that is only partly filled keeps its elements in an aligned
  byte array instead (section 9.3).
- An `init` leaves a `[noinit]` field alone, unless it has an entry for
  the field or builds it in its body. A fieldwise init builds it only when
  a parameter names it. An `init` that leaves an Advanced field unbuilt is
  the author's responsibility.
- `[noinit]` is an error on a fixed field or global, beside a declaration
  initializer, and on a parameter.

## 5. Copying Basic values

A structure made entirely from Basic fields, with no `copy` method, no `drop`,
and neither `[nocopy]` nor `[norelocate]`, is copied by value, including its
representation bytes:

```huc
struct Point {
    let x: i32;
    let y: i32;

    fn init(&mut self, x: i32, y: i32)
        : x = x,
          y = y,
    {
    }
}

fn translate(point: Point, dx: i32, dy: i32) -> Point {
    return Point(point.x + dx, point.y + dy);
}

fn copy_values() -> void {
    let first: Point = Point(10, 20);
    let second: Point = first; // implicit ordinary copy
    let third: Point = copy first; // the same copy
    let fourth: Point = translate(first, 3, 4); // first copied into parameter
}
```

Structure fields are copied in declaration order. The rule copies field values;
it does not promise to copy padding bytes. Because a Basic type
has no `copy` or `drop` method and no Advanced field, ordinary copying does
not invoke user copy code. It may still have constructors.

The direct C++20 value-semantic equivalent is:

```cpp
struct Point {
    std::int32_t x;
    std::int32_t y;
};

Point translate(Point point, std::int32_t dx, std::int32_t dy) {
    return Point{point.x + dx, point.y + dy};
}

void copy_values() {
    const Point first{10, 20};
    const Point second = first;
    const Point third = first;
    const Point fourth = translate(first, 3, 4);
}
```

The C++ example uses `const` because it is C++ source. HUC source has no
`const` keyword; HUC declarations are fixed unless a relevant layer has
`mut`.

Writable Basic assignment is also direct:

```huc
let mut current: Point = Point(1, 2);
let replacement: Point = Point(8, 9);

current = replacement; // ordinary copy of a Basic value
current = copy replacement; // equivalent for a Basic type
```

```cpp
Point current{1, 2};
const Point replacement{8, 9};

current = replacement;
current = replacement;
```

### 5.1 Copying a union

A [native union](huc0-specification.md#412-native-unions) starts
empty. Its Basic copy preserves a live Basic member. An empty
source or a live Advanced member gives an empty destination.
This also holds for union fields inside fieldwise copies. The
source stays intact until a subsequent store or handover ends it.

For the specification's `Value`, `value.data = value.data;`
when `text` is live discards the resource and leaves the tag set.
The next `drop_at` through that tag would be invalid. Transfer
`value` as a whole. To duplicate it, a wrapper must construct a
fresh payload and set the matching tag.

## 6. Custom logical copying with a `copy` method

An Advanced structure is not implicitly copied. It may support explicit logical
copying by declaring exactly one method with this signature, with a body or
as a fieldwise copy (section 6.4):

```huc
fn copy(&self) -> T;
```

Rules:

- it is an ordinary runtime `fn`, without an angle header;
- it has no ordinary parameters besides its explicit receiver;
- its receiver is explicitly read-only (`&self`);
- it returns the same structure type in which it is declared;
- it must not modify the source object's own storage or leave the source
  invalid;
- it cannot be called directly or have its address taken;
- ordinary binding, assignment, argument passing, and return never call it;
- `copy source` calls it when `source` is an Advanced structure;
- declaring it makes the structure Advanced even when every field is Basic;
- mark the type `[nocopy]` when it must not be copyable (section 6.5);
- it cannot return a recoverable error. Allocation failure may terminate
  the process, and a fatal runtime error always does.

An “independent logical duplicate” means that the original and its copy can
each be destroyed without invalidating the other. To achieve this, the `copy`
method must duplicate owned resources or create another valid ownership
share, for example by increasing a library-managed reference count.

Deep copying in HUC does **not** mean copying every reachable object. A `T*`
is an observer, so copying a raw-pointer field normally copies only its
address. Shared external state, interned data, immutable tables, and other
observed objects may remain shared. The type author decides what belongs to
the value and writes the necessary `copy` operations inside its `copy`
method. The compiler cannot prove that the method follows these rules.

Allocation and updates to external bookkeeping are allowed. For example, a
reference-counted owner could implement `copy rc` by increasing a shared
reference count through an explicitly writable observer. The source handle's own
storage must remain unchanged, and it must still refer to the same resource.

A type that needs to report a copying failure should provide an ordinary
function such as `try_copy`, returning a library-defined result structure.
That function is not selected by the `copy` expression.

The initial language has one logical copy operation rather than separate
custom copy-construction and copy-assignment hooks. Advanced copy assignment
destroys the old destination, then builds the copy directly in its slot:

```huc
let mut destination: Text = Text("old");
let source: Text = Text("new");

destination = copy source;
```

Conceptually:

```text
destroy(destination)
CopyInto(destination, source)
```

These are abstract compiler operations, not callable HUC functions. The
source place is evaluated after the destination was destroyed, and
everything that the copy needs must survive that destruction. For a local,
Advanced `value = copy value` is a compile-time error: the right side uses
the destination. Through a pointer it is undefined behavior. To replace a
value with its own copy, make the copy first:

```huc
value = (old copy value);

let mut replacement: Text = copy value;
value = replacement;
```

The first line marks the whole right side with `old`, so the copy is made
while the old value is alive (section 8). The two statements below it do
the same.

In `let b: T = copy a;`, a written copy method returns its result like
any other function. A fieldwise or array copy has no call of its own:
each part follows its own copy operation. Section 8 gives the assignment order.

### 6.1 Owning text example

The memory APIs below are probable standard-library APIs:

```huc
module examples.heap_text;

import std.memory as memory;
import std.text as text;

struct HeapText {
    let mut data: mut u8*;
    let size: usize;

    fn init(&mut self, source: text::View)
        : data = memory::allocate_raw_bytes(source.size()),
          size = source.size(),
    {
        memory::copy_bytes(self.data, source.data(), self.size);
    }

    fn view(&self) -> text::View {
        return text::View(self.data, self.size);
    }

    fn copy(&self) -> HeapText {
        return HeapText(self.view());
    }

    fn drop(&mut self) -> void {
        if (self.data) {
            memory::free_raw_bytes(self.data, self.size);
            self.data = null;
        }
    }
}

fn demonstrate() -> void {
    let mut first: HeapText = HeapText("alpha");
    let second: HeapText = copy first; // independent allocation
    let third: HeapText = first; // relocate; first becomes inactive
}
```

A C++20 counterpart that manages the allocation directly is:

```cpp
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

class HeapText {
public:
    explicit HeapText(std::string_view source)
        : data_(new std::uint8_t[source.size()]),
          size_(source.size()) {
        if (size_ != 0) {
            std::memcpy(data_, source.data(), size_);
        }
    }

    HeapText(const HeapText& source)
        : HeapText(source.view()) {}

    HeapText& operator=(const HeapText& source) {
        if (this != &source) {
            HeapText temporary(source);
            *this = std::move(temporary);
        }
        return *this;
    }

    HeapText(HeapText&& source) noexcept
        : data_(std::exchange(source.data_, nullptr)),
          size_(std::exchange(source.size_, 0)) {}

    HeapText& operator=(HeapText&& source) noexcept {
        if (this != &source) {
            delete[] data_;
            data_ = std::exchange(source.data_, nullptr);
            size_ = std::exchange(source.size_, 0);
        }
        return *this;
    }

    ~HeapText() {
        delete[] data_;
    }

    std::string_view view() const {
        if (size_ == 0) {
            return {};
        }
        return {
            reinterpret_cast<const char*>(data_),
            size_
        };
    }

private:
    std::uint8_t* data_;
    std::size_t size_;
};
```

This direct-allocation C++ example writes five special members and leaves a
moved-from object empty and copyable. The HUC version writes `copy` and `drop`;
HUC supplies fixed destructive relocation. This is not a requirement for every
C++ class: composing standard resource types, as in the `Image` example,
often removes custom cleanup and move code. A `std::string` member could
provide this text wrapper's resource management and copying with no custom
special members. A `unique_ptr` member supplies cleanup and ownership transfer,
but a copyable wrapper still needs to define how to duplicate its resource.
The first HUC backend emits LLVM IR with explicit lifetime operations; this
source comparison does not describe the generated backend code.

The C++ copy assignment above copies before releasing the old allocation and
explicitly guards self-assignment. HUC instead releases the old value before
copying. A self-assignment is a compile-time error for a local, and unchecked
undefined behavior through a pointer. The examples share
the ownership intent, not identical assignment ordering or alias guarantees.

### 6.2 Copying through a raw pointer

Copying a raw pointer never copies its pointee and is valid even when null:

```huc
let text: HeapText = HeapText("hello");
let observer: HeapText* = &text;
let another_observer: HeapText* = copy observer; // copies only the address
let duplicate: HeapText = copy *observer; // calls HeapText's copy method
```

The dereferenced form requires a live, accessible pointee that supports
logical copying. It creates an independent value and leaves the pointee
unchanged; it does not allocate storage for a separate wrapper object.

### 6.3 Specialized copy assignment

HUC's automatic Advanced `destination = copy source` destroys, then copies
into the destination. This does not reuse the old resource or buffer.
When an application needs buffer reuse or another specialized algorithm, it
uses a clearly named writable method:

```huc
struct ReusableBuffer {
    // fields, init, copy, and drop omitted

    fn assign_from(&mut self, source: ReusableBuffer*) -> void {
        probable_resize_in_place(&self, source->size());
        probable_copy_payload(&self, source);
    }
}

let mut buffer: ReusableBuffer = ReusableBuffer(...);
let other: ReusableBuffer = ReusableBuffer(...);
buffer.assign_from(&other);
```

`assign_from` is not an implicit copy-assignment hook. The call site explicitly
selects the specialized operation.

### 6.4 The fieldwise copy

A structure whose copy only copies each field declares it in one line, with
`[fieldwise]` and no body (specification section 6.6):

```huc
struct Packet {
    let tag: i32;
    let payload: HeapText;

    fn [fieldwise] init(&mut self, tag: i32, payload: HeapText);

    fn [fieldwise] copy(&self) -> Packet;
}

let packet: Packet = Packet(7, HeapText("hello")); // built in packet.payload
let duplicate: Packet = copy packet; // tag is copied, then payload
```

The method copies the base part first, then the named fields, each directly
into the matching destination field. It runs no constructor or declaration
initializer. Like every `copy` declaration, it makes the structure Advanced,
also when every field is Basic.

The compiler checks the declaration when the structure is complete. Every
named field must support copying, the base part, if any, must be copyable in
place (specification section 4.10.11), and the structure must not be
`[nocopy]`. A declaration that fails a check is an error.

**The declaration is a promise.** After the fields are copied one by one,
the two objects are independent, and the `drop` of the structure, if it has
one, is correct for each of them. The compiler does not check that.

**A structure with a `drop` usually declares no fieldwise copy.** If cleanup
closes a handle or frees a buffer, copying the handle or pointer is not
enough: both objects would release it. Such a structure declares no `copy`,
and then it cannot be copied. The owner needs no `[nocopy]` for that. To
make it copyable, write a `copy` with a body that makes an independent
logical copy.

Some `drop` methods are correct for a field-by-field copy: one that wipes
its own bytes, one that reports the end of each object, or an empty virtual
one. Such a structure may declare the fieldwise copy beside its `drop`:

```huc
struct SecretKey {
    let mut bytes: u8[32];

    fn [fieldwise] copy(&self) -> SecretKey;

    fn drop(&mut self) -> void {
        wipe(&self.bytes[0], 32);
    }
}
```

A structure whose `drop` lowers a count of live objects must not declare
it: the fieldwise copy runs no `init`, so the second object was never
counted (specification section 6.6).

Field-by-field copying can also be wrong without a `drop`:

```huc
struct TextAndView {
    let text: HeapText;
    let view: c8*; // intended to point into text
}
```

Relocation is fine, because moving the owning handle doesn't move its heap
buffer. A fieldwise copy, however, would copy `text` into a new buffer and
copy `view` unchanged, so the duplicate's view would still point into the
original. Such a type needs a `copy` with a body, or no `copy` at all. The
type author remains responsible for relationships between fields. The
declaration is one line that the author writes on purpose, like Rust's
`#[derive(Clone)]`.

### 6.5 Opting out with `[nocopy]`

An Advanced structure that declares no `copy` cannot be copied. To make a
type move-only on purpose, mark it `[nocopy]`:

```huc
struct [nocopy] UniquePacket {
    let payload: HeapText;
}
```

The attribute makes the type Advanced, even when all its fields are Basic.
It forbids copying without granting relocation. The structure must not
declare a `copy`, with a body or as a fieldwise copy, and a `copy`
expression is rejected. A structure with a `[nocopy]` field cannot declare
a fieldwise copy either. It may still write a `copy` with a body.
Adding or removing copy support changes a public type's copying contract,
as changing its category does.

## 7. Transferring Advanced values

Basic and Advanced are the type categories. **Transfer** is the everyday term
for moving an Advanced value to a destination. The precise term is
**destructive relocation**: the value continues in the destination, and the
inline source becomes inactive. This differs from C++ move construction, which
leaves the source alive. The compiler specification uses “relocation” when
that distinction matters.

Here `Packet` is Advanced because it contains an Advanced `HeapText`, even
though it declares neither a `copy` method nor `drop`:

```huc
struct Packet {
    let tag: i32;
    let payload: HeapText;

    fn init(&mut self, tag: i32, mut payload: HeapText)
        : tag = tag,
          payload = payload,
    {
    }
}

let mut source: Packet = Packet(1, HeapText("payload"));
let destination: Packet = source; // destructive relocation
```

Before this binding, `source` contains an active `Packet` and `destination`
does not. Relocation continues the value in `destination` and ends the active
`Packet` lifetime in `source`. It does not create a second live object and it
does not leave a moved-from `Packet`.

For an Advanced value, relocation transfers its stored representation:

1. Transfer the whole value's representation to the destination.
2. Make the entire source, including every field subobject, inactive.
3. Leave the destination responsible for the value's eventual cleanup.

The operation need not clear `source.payload`; that field is inactive,
not a second live value. Neither it nor `source` may be used as a value before
the whole source is reinitialized. No source `drop` body or source-field
cleanup runs. Advanced fixed arrays use the same whole-value relocation rule.
The operation invokes no user code and cannot fail in the HUC type system.

The rule is the same whether the structure is Advanced because of a `copy`
method, `drop`, `[nocopy]`, or an Advanced field. It does not change ordinary
binding of Basic types, which duplicates the value and leaves the source
active.

A fixed field cannot be assigned to directly, but it can be transferred as
part of a whole value. The containing source must be writable. For example,
transferring a writable structure also transfers its fixed Advanced fields.

The bytes of an inactive source need not be cleared and need not form a valid
representation of `T`. For directly named locals and parameters, the compiler
tracks whether the *storage place* is active. Assigning a new value to a place
tracked as inactive begins a new lifetime there without dropping an old value.
Using a place whose tracked state is Inactive or MaybeActive is a
compile-time error (section 7.5). Pointer extraction does not update an
aliased local's tracked state and leaves source cleanup to the programmer
(section 7.3). Accessing inactive storage outside this check is undefined
behavior, whether through a pointer or a name whose tracked state is stale.

C++ move construction has a different lifetime model: it constructs a
destination object while the source object remains alive and is destroyed
later. A C++ move constructor must therefore establish a destructible source
state. HUC destructive relocation ends the source lifetime
immediately, so it needs neither a moved-from-state contract nor a source
destructor call.

Bitwise relocation is the language rule, not an optimization of separate field
transfers. It does not require a memory-copy instruction or give padding bytes
a defined meaning. The backend may copy memory, use loads and stores, keep
values in registers, or remove the transfer entirely. The program must still
behave the same: the source becomes inactive, and cleanup stays correct.

For example, `let a: T = b;` for an inline Advanced `T` may keep the value in
the same registers and need no machine instruction for the transfer. `b`
still becomes inactive; physical reuse does not make it usable afterward.

HUC permits transfers to be optimized away; it does not guarantee that every
transfer uses the same physical storage.

### 7.1 Why relocation is not customizable in HUC0

There is no recognized declaration such as:

```huc
// These do not override relocation.
fn move(...) -> T;
fn move_init(...) -> T;
fn relocate(...) -> T;
fn operator=(...) -> T;
```

A normally named method may implement a type-specific operation, but
binding, argument passing, returning, assignment, and container growth never
select it implicitly.

Fixed destructive relocation provides:

- no hidden allocation or I/O during ordinary transfer;
- no overload resolution based on value categories;
- no user code called by the transfer itself;
- predictable compiler implementation of the transfer;
- one rule for parameters, returns, assignments, and containers;
- a guarantee that relocation itself cannot fail;
- no need for a resource wrapper to reserve an “empty” value merely so a
  source destructor can run.

This is HUC0's chosen default. Types that must not move are marked
`[norelocate]` instead (section 7.2). A future proposal may allow custom
relocation if real programs show that repairing addresses during a move is
needed often enough to justify more complex type rules, library code, and
failure handling. That would need a separate feature, not another form of
`init`.

### 7.2 Address-dependent inline values

Fixed relocation has one important limit: it cannot repair values that depend
on the object's current address. A stored pointer to the object itself is one
example. Mark such a type `[norelocate]`:

```huc
struct [norelocate] SelfIndexed {
    let mut payload: i32;
    let mut self_pointer: SelfIndexed*;

    fn init(&mut self, payload: i32)
        : payload = payload,
          self_pointer = null,
    {
        self.self_pointer = &self;
    }

    fn has_expected_address(&self) -> bool {
        return self.self_pointer == &self;
    }
}

let mut first: SelfIndexed = SelfIndexed(10); // built in first
let second: SelfIndexed = first; // error: SelfIndexed is never relocated
```

A `[norelocate]` type is Advanced, even when all its fields are Basic, so it is
never copied implicitly either. Every relocation is a compile-time error:
binding an existing value, passing it by value, returning an unmarked local,
extracting it through a pointer, `take`, or relocating
a structure that holds it inline.
Direct results still work, because they build in their final slot:
constructors, factories that return `T(...)` or another direct call, array
literals, and the selected arm of `?:`, even when the conditional's temporary
is only used for a member access.

```huc
fn make_indexed(payload: i32) -> SelfIndexed {
    return SelfIndexed(payload);
}

let a: SelfIndexed = make_indexed(1); // built in a
let pair: SelfIndexed[2] = [SelfIndexed(2), make_indexed(3)];
let n: i32 = (ready ? SelfIndexed(4) : make_indexed(5)).payload;
```

Assignment replaces in place: `first = SelfIndexed(6)` destroys the old value
and builds the new one in the same storage. The `drop` statement ends a
local without moving it, and an assignment to its active flag moves nothing
either (sections 9.4 and 9.5). A structure that holds a `[norelocate]` field
inline is non-relocatable too; a pointer to one is not. A fieldwise init
may have a parameter for such a field: a call builds the argument in the
field, so nothing is relocated. For a structure `Holder` with the line
`fn [fieldwise] init(&mut self, id: i32, item: SelfIndexed);`, the call
`Holder(1, SelfIndexed(8))` builds the `SelfIndexed` where it stays. An
existing value as the argument still needs a relocation, and that stays an
error. An ordinary init constructs such a field directly, with an entry.

A fieldwise copy would be wrong for a type like `SelfIndexed`, because
copying its fields would copy its self-pointer. Such a type declares a
`copy` with a body that builds a correct new object, or adds `[nocopy]` to
forbid copying too:

```huc
struct [norelocate, nocopy] Mutex {
    let mut native: pthread_mutex_t; // used by address; never moved or copied
}
```

A container of `SelfIndexed` cannot grow by relocating elements; use
stable-address storage instead. A byte array hides its payloads from the type
system, so relocating an enclosing object that carries a live non-relocatable
payload is undefined behavior (section 9.3).

Without the attribute, HUC does not find or repair self-pointers. Relocating
such a value leaves its stored address stale, and relying on it is undefined
behavior.

### 7.3 Where a transfer may take its value from

An Advanced value can be transferred from these sources:

| Source | Who prevents later cleanup of the old value? |
|---|---|
| A whole local or parameter with binding `mut`, or a fresh temporary/result | The compiler updates that place's active state. |
| `*pointer` through `mut T*` | The programmer manages cleanup of the old slot. |
| Writable `value.field`, `p->field`, or `items[i]` | The programmer, exactly as for `*(&place)`; enclosing cleanup is unchanged. |

All these forms transfer the whole value, including its fields. The source
becomes inactive, the destination takes responsibility for cleanup, and no
source destructor, nulling, or replacement initialization occurs. The old bytes
are not a usable second value. The pointer expression is evaluated once;
extraction does not change the pointer's address value. Its binding can be
fixed, but its pointee must be writable, live, and correctly aligned.

```huc
// file_pointer has type mut File* and points to a live, manually managed File.
let value: File = *file_pointer; // allowed; the old slot is now inactive
// The storage manager must exclude that slot from cleanup.
```

A raw pointer does not carry the pointee's automatic cleanup state. Extraction
does not cancel cleanup of an aliased local or enclosing object, even when the
pointer was obtained with `&`. For example:

```huc
fn extract(file_pointer: mut File*) -> File {
    return *file_pointer;
}

fn incorrect() -> void {
    let mut file: File = File(probable_os_open("input.dat"));
    let value: File = extract(&file);
    // Incorrect: file's automatic cleanup has not been cancelled.
} // Reaching cleanup of the inactive file is undefined behavior.
```

The correct direct-local form is `let value: File = file;`: it lets the
compiler suppress `file`'s cleanup. Pointer extraction is useful when code
manages its own live slots, such as a vector that reduces its initialized
length after extracting the last element. This distinction is about cleanup
responsibility, not stack versus heap allocation. No per-element flags or
runtime ownership lookup are required.

The programmer must recognize this operation in every value-binding context:
`return *p`, `consume(*p)`, and `init_at(q, *p)` extract an Advanced
pointee just as `let result: T = *p` does. A function taking `mut T*` can do
this, but must document the resulting lifetime obligation. For ordinary
in-place changes, call a method through the pointer. For an independent value,
use `copy *p` if cloning is supported. To consume an automatic local, prefer
passing it by value, so its compiler-managed cleanup state follows the transfer.
If a pointer-taking function temporarily extracts an automatic value, it must
reconstruct a live value with `init_at` before the caller uses or destroys
that slot. Merely avoiding further reads in the caller does not prevent the
invalid automatic destruction.

Direct field and element moves use the same unchecked extraction rules:

```huc
let lease: Lease = session.lease; // writable field becomes inactive
let other: Lease = session_pointer->lease; // needs writable field access
let packet: Packet = packets[index]; // needs mut Packet*
```

Each selected place must be writable, as for `*(&place)`. An enclosing
`mut` root does not make a fixed field writable. Named containing roots still
need to be Active, but HUC does not track partly inactive objects. The enclosing
object must not later destroy the extracted slot. Refill it with
`init_at`, or exclude it from cleanup, for example by reducing a
container's live length.

Ordinary assignment cannot refill an extracted Advanced field or element:
it would destroy the inactive value first. Relocating or copying an enclosing
inline object before restoring its field, or letting a method or `drop` read
that field, is also undefined behavior. These lifetime mistakes are not
required errors, even for direct field paths. A known empty slot at
cleanup should get [warn-empty-cleanup](diagnostics.md#warn-empty-cleanup).
Type, permission, and whole-root checks remain. No per-field flags or
alias checks are added.
Unused byte-array capacity is different: it may accompany relocation of an
enclosing Advanced value under section 9.3.

Basic pointees are still copied, not consumed. `copy *file_pointer` copies a
live, copyable pointee and leaves it active; it does not require pointee `mut`.
Any eligible source may replace a valid indirect destination. The
source must be distinct, non-overlapping, and survive destination destruction.
Same-storage Advanced assignment is undefined behavior; the backend adds no
implicit address comparison or no-op path.

#### Taking a value and leaving a live source

Use `take place` when an Advanced slot should remain live:

```huc
let body: Buffer = take request.body; // leaves Buffer() in the writable field
let item: Buffer = take items[index]; // leaves Buffer() in that element
```

Evaluate the place once, relocate the old value straight into its
destination, and then construct `T()` directly in the old slot. No separate
result exists in between. The replacement constructor
observes the source slot's own address. This needs writable access, a live
source, and a valid zero-argument constructor. No source `drop` runs during
the extraction; normal cleanup later destroys the replacement.

For Basic values, `take` only copies and leaves the source unchanged. No
default constructor or writable access is needed, and a raw pointer is not
set to null. Reading a Basic bit-field or under-aligned packed field works
without taking its address. The operand must still be a place.

An Advanced `take` gets the destination that a direct result gets. In
`current = take spare`, the order is: destroy the old `current`, relocate
`spare` into it, and then construct the replacement in `spare`. So the source
and the destination must not overlap, and the source must still be there
after the old destination was destroyed. For a local destination the
compiler rejects a source that names it. Through a pointer nothing checks
either:

```huc
x = take x;                     // Error for an Advanced local x.
head = take head.node->next;    // Error: the source uses the destination.
*list = take list->node->next;  // Undefined: the old head frees the node.

head = (old take head.node->next);            // Valid: the take runs first.

let mut rest: Link = take head.node->next;    // Valid: two statements.
head = rest;
```

A Basic `x = take x` stays valid, because a Basic `take` only reads. A
discarded extracted result is cleaned up at the end of its full expression.

`take` does not track fields or preserve every enclosing-object invariant.
The type's `T()` must be a suitable replacement; if not, use direct extraction
and `init_at` with an explicit value. A fatal runtime error in the
constructor terminates the process without rollback. See
HUC0 specification section 6.6.1 and
[the standalone example](examples/take-and-extraction.huc0).

### 7.4 Native handle example

```huc
module examples.file_value;

struct [nocopy] File {
    let mut handle: i32;

    fn init(&mut self, handle: i32)
        : handle = handle {
    }

    fn drop(&mut self) -> void {
        if (self.handle >= 0) {
            probable_os_close(self.handle);
            self.handle = -1;
        }
    }
}

fn transfer() -> void {
    let mut input: File = File(probable_os_open("input.dat"));
    let output: File = input; // destructive relocation; input is inactive
} // output.drop closes the handle exactly once
```

Declaring `drop` makes `File` an Advanced type. Bitwise relocation transfers the
integer handle into the destination and deactivates the source. It need not
write `-1` into `input.handle`: the source's `drop` is skipped because the
source no longer contains an active `File`.

The conceptual C++20 counterpart needs user-written move code:

```cpp
class File {
public:
    explicit File(int handle) : handle_(handle) {}

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    File(File&& source) noexcept
        : handle_(std::exchange(source.handle_, -1)) {}

    File& operator=(File&& source) noexcept {
        if (this != &source) {
            close();
            handle_ = std::exchange(source.handle_, -1);
        }
        return *this;
    }

    ~File() {
        close();
    }

private:
    void close() noexcept {
        if (handle_ >= 0) {
            probable_os_close(handle_);
            handle_ = -1;
        }
    }

    int handle_;
};
```

The C++ source must write a sentinel because `source` remains a live `File`
whose destructor later runs. HUC does not have that requirement. Its backend
uses compile-time knowledge of whether the value is active where possible.
Where control-flow paths join and that state is uncertain, it uses a separate
flag if needed; it must not add a hidden field to `File`. That flag only
controls cleanup: section 7.5 rejects any use of the value in the uncertain
state.

### 7.5 Checked use after transfer

The rule is simple: **a local must be Active before it is used**.

For every Advanced local and by-value parameter, the compiler tracks whether
the value is live on all paths (Active), has been transferred on all paths
(Inactive), or differs between paths (MaybeActive). It already needs this
information to arrange cleanup. A use in either of the last two states is a
compile-time error in every compilation mode, not an optional warning.

The three states are one flag, the **active flag** of the local. The
compiler knows it at compile time. It keeps it at run time only where paths
disagree and a cleanup depends on it. A `[noinit]` local starts Inactive,
also a Basic one (section 4.2). The program can set the flag of a mutable
local itself (section 9.5).

The check follows direct transfers, not changes through arbitrary pointer
aliases. It also checks operations inside conditions without predicting
their true/false results. This keeps the rule conservative: some rejected
programs would never take the invalid path at runtime.

A use is anything that reads or observes the value: relocating it, `copy`,
a method call, field selection, or `&` applied to it or one of its fields.
Storing into a field checks its containing root when the destination is
evaluated, and again after the right side. So
`x.count = consume_and_count(x)` is rejected. Assigning a whole new value
does not use the old value. It destroys the old value first, and it makes
the place Active again when it ends. Where paths disagree, the active flag
is kept at run time to decide whether the old value needs destruction.
While the right side of an Advanced assignment runs, the place is Inactive.
So the right side cannot use it, except in an operand marked `old`
(section 8).
Scope-exit cleanup does not read an inactive value either; it skips that value.
`ptr_as<usize>(&value)` still performs the checked `&value` operation and is
rejected when the named root is Inactive or MaybeActive.

A source relocated into an indirect destination becomes Inactive; possible
self-aliasing does not add a defined no-op path. Assignment records source
transfer before destination activation. Consequently `x = x` ends with the
tracked root Active, but its execution is still undefined for Advanced `x`.
Flow bookkeeping is not a guarantee that unchecked lifetime rules were met.

In these examples, `Job` and `Document` are Advanced types, for example
because they declare `drop`:

```huc
fn submit_if(ready: bool) -> void {
    let mut job: Job = Job(7);

    if (ready) {
        submit(job); // job is Inactive on this path
    }

    inspect(&job); // error: job is MaybeActive
}
```

The analysis considers every branch possible, including branches whose
conditions happen to be correlated. Code that needs the value afterward must
make that visible to the compiler:

```huc
fn submit_if(ready: bool) -> void {
    let mut job: Job = Job(7);

    if (ready) {
        submit(job);
        return; // this path ends; job needs no cleanup
    }

    inspect(&job); // valid: Active on every path that reaches here
}
```

The same rule covers loops. `submit(job)` inside a `while` body is rejected
if `job` was declared outside the loop and a path can reach the next
iteration without reinitializing it. A `break` targeting this loop or
a `return` ends that path. For a
[named exit](huc0-specification.md#733-labeled-loop-exits), carry the
state directly to the selected loop's updates, condition or exit.
An outer `continue` can therefore reach another use of a moved owner
even though it leaves the inner loop.

**Jumps.** A label combines the state arriving by fallthrough with
the states on all jumps to it. Iterate until every state is stable,
including in a cycle with several entries.

```huc
let mut job: Job = next_job();
label send: submit(job);
if (again()) { goto send; }
```

If `submit` consumes the Advanced `Job`, `job` arrives Active the
first time and Inactive on the back edge. Its use at `submit` fails
with [err-inactive-root](diagnostics.md#err-inactive-root). Rebuild
`job` before the jump or put the label on the declaration to run
`next_job()` again.

**Switches.** Check every written arm even for a constant selector.
Only paths reaching the next statement take part in its join. In an
[exhaustive switch](huc0-specification.md#731-switch-statements),
each arm may initialize the same fixed `[noinit]` local once.
An arm that leaves by `return` can leave the local unbuilt. An empty
`else` reaches the join and can leave the local MaybeActive.

The analysis follows HUC's left-to-right evaluation order within a call as
well, with the receiver before the arguments. This makes these calls
ill-formed:

```huc
merge(document, document.size()); // error: document already relocated
compare_versions(document, copy document); // error: same reason
document.absorb(document); // error: relocates the call's own receiver
attach(&document, document); // error: another argument points at document
```

For a borrowed absorb receiver, that observer or the pointer argument would
refer to storage whose value has already moved. The same holds when the transfer
happens inside a nested argument, as in `document.absorb(wrap(document))`.

These additional checks recognize a limited set of receiver and pointer
argument forms; they do not follow pointers through arbitrary functions.
For example, `merge(length_of(&document), document)` is allowed when
`length_of` returns a number: the observation finishes before the transfer.
By contrast, `attach(identity(&document), document)` escapes this check but
is invalid if `attach` accesses the inactive document through that pointer.

To fix the first example, obtain the size before transferring the document
and pass that saved number to `merge`. For `compare_versions`, copy the
first argument before transferring the original into the second.

The check does not prove pointer lifetimes. An existing raw observer is not
updated when a value moves. Extraction through `mut T*` also leaves an
aliased local's tracked state unchanged, so a later invalid use by name can
escape the check as well (section 7.3). See
[language specification section 6.12](huc0-specification.md#612-checked-use-of-relocated-roots)
for the complete rule.

The required call checks follow relocations already tracked during argument
binding. They are not extended to follow dependencies through assignment's
later destruction. That would be new analysis. For example,
`document = make_replacement(&document)` is accepted but must not use the old
document after it is destroyed. Section 8 explains this unchecked boundary.

### 7.6 Transfers that involve a base part

A derived object starts with its base part, and a pointer to it converts to a
pointer to its base. So a whole-value operation through a base pointer can
meet an object that is larger than its declared type. HUC allows this and does
not check it. It is called slicing
([specification section 4.10.7](huc0-specification.md#4107-slicing)).

```huc
struct [base, nocopy] Handle {
    let fd: i32;

    fn init(&mut self) : fd = -1 {
    }

    fn init(&mut self, fd: i32) : fd = fd {
    }

    fn drop(&mut self) -> void {
        if (self.fd >= 0) { probable_os_close(self.fd); }
    }
}

struct Log : Handle {
    let mut pending: Buffer;

    fn init(&mut self, fd: i32) : Handle(fd) {
    }

    fn drop(&mut self) -> void {
        // Writes `pending` to `self.fd`, a field of the base part.
    }
}
```

**Through a base pointer.** `handle` below may point to a `Handle` or to a
`Log`. Each line acts on the `Handle` part only:

```huc
fn through_pointer(handle: mut Handle*) -> void {
    *handle = Handle(7);             // Closes the old fd; a Log stays a Log.
    let taken: Handle = take *handle; // Moves the part out; leaves Handle().
    let moved: Handle = *handle;     // Moves the part out; leaves it inactive.
    init_at(handle, Handle(9));      // Repairs it: this hierarchy is plain.
}
```

| Operation | A `Log` object afterward |
|---|---|
| `*handle = Handle(7)` | Still a `Log`, with a new `Handle` part |
| `take *handle` | Still a `Log`, with a default `Handle` part |
| `let moved: Handle = *handle` | Its `Handle` part is inactive; `pending` is still live |
| `init_at(handle, ...)` | Repaired in a plain hierarchy; in a virtual hierarchy, no longer a `Log` |

The last row is the one difference between the two kinds of hierarchy. In a
virtual hierarchy, `init_at` sets the hidden pointer to `Handle`'s table,
as it does in fresh storage. It cannot put a base part back. Only `take`
keeps the object, and it needs the zero-argument `init`.

**Converting a whole value.** A binding never turns a `Log` into a `Handle`.
The conversion is written `as<Handle>(log)` (specification
[section 4.10.8](huc0-specification.md#4108-converting-a-value-up)):

```huc
fn close_later(mut log: Log) -> Handle {
    return as<Handle>(log);
    // 1. Log.drop runs, with the Handle part still whole.
    // 2. `pending` is destroyed.
    // 3. The Handle part moves to the result.
    // 4. `log` is Inactive and gets no cleanup.
}
```

Two spellings look alike and differ in who cleans up:

| Written | The derived part, `pending` | The source afterward |
|---|---|---|
| `as<Handle>(log)` | Cleaned up by the compiler | The whole object is inactive |
| `*as<mut Handle*>(&log)` | Left behind for the programmer | Only the base part is inactive |

In C++, `Handle h = std::move(log);` compiles with no cast. It leaves `log`
alive, and `log` is destroyed later as a whole `Log`. HUC ends the source at
once, so it cleans up the `Log` part at the conversion.

## 8. Destroy-first assignment

A writable destination can be replaced by destructively relocating another
value:

```huc
let mut current: File = File(probable_os_open("old.dat"));
let mut replacement: File = File(probable_os_open("new.dat"));

current = replacement;
```

All Advanced `=` assignments use one order:

1. Evaluate the destination location once.
2. Destroy the old destination if it is active.
3. Build the right side in that slot, as a declaration builds its
   initializer: construct, call, copy, or relocate.
4. Mark the destination Active and finish normal temporary cleanup.

Only the `old` operands run before step 1. After cleanup the rest of
the right side follows the same rules as a declaration.

| Right side | What runs, after the old value has gone |
|---|---|
| `T(arguments)` | The arguments, left to right. Then the `init`, in the slot |
| `make(arguments)` | Evaluate the callee, receiver, and arguments. The slot receives the result under section 8.2 |
| `copy source` | The source place. Then the copy, into the slot |
| `as<Base>(source)` | Evaluate the source, destroy the derived parts from the most derived down to but excluding `Base`, then relocate the base part into the destination |
| Existing eligible Advanced place | The place. Then the relocation into the slot |
| Array literal | Each element in turn: its arguments, then the element in its slot |
| `condition ? yes : no` | The condition. Then the selected arm, by these rules |
| `take place` | The place. Then the relocation, and then `T()` in the source |

A nested operation and an outer one are not two cases:
`current = identity(copy other)` destroys `current`, copies `other`, and
then runs `identity`. Legal changes made by the destination's destructor
are visible to the whole right side.

**When a base conversion runs.** Suppose `current` is a live, mutable
`Parent` and `incoming` is a mutable `Child` derived from `Parent`.
Both types have a `drop` method. The order of those calls is observable.

```huc
*slot(&current) = as<Parent>(incoming);
```

1. Call `slot` once to select `current`.
2. Destroy the old `Parent` in `current`.
3. Run the child's `drop` and clean up its own fields. Its base is
   still live during this step.
4. Relocate the base into `current`. The whole source is now inactive.
   The new owner will destroy the transferred `Parent` once.

Writing `*slot(&current) = (old as<Parent>(incoming));` performs the
conversion before calling `slot`. Passing the unmarked conversion
through a function, as in `*slot(&current) = relay(as<Parent>(incoming));`,
keeps it after destination cleanup. See
[converting a value up](huc0-specification.md#4108-converting-a-value-up).

**`old` marks what must run first.** `(old e)` gives the value that `e` has
before the rest of its statement runs (specification section 5.1). `old`
stands right after an opening parenthesis, and it marks everything up to
the matching closing one. So a part of the right side that needs the old
value says so:

```huc
text = Text(old text.size());    // the size is read first
text = wrap(old text);           // the text is moved out first
text = (old Text(text.view()));  // the whole new text is built first
```

The parenthesis may be that of an argument list, when `old` marks its one
argument. In a list with more arguments, the operand gets parentheses of
its own: `join((old text), suffix)`.

The form means a hidden local in the same parentheses. The operand is the
initializer of a hidden local `t`, as in `let mut t: T = e;` just before the
statement, and `t` stands where `old e` stood. So `Text(old text.size())`
reads as `Text(t)`, and `(old first).renew()` reads as `(t).renew()`. The
parentheses stay where they are, and `t` has no name that a program could
write. Four things differ from a `let` that the program writes. The operand
is checked where the form stands: `old` changes when it runs, and not its
type, so a literal gets the same type as with no `old`. `t` ends with the
statement, and not with the block. The temporaries of the operand last to
the end of the statement too, and they end with `t` in one reverse order of
when each was built. That order can differ from the order with no `old`,
because `old` changes what is built first. When the form supplies a by-value
argument or owned receiver, it binds the argument early. A fresh relocatable
argument is handed to the parameter at call entry, and a non-relocatable
argument is built in the parameter's place. A marked argument of a fieldwise
init has a place of its own, and its value is copied or
relocated into its field.

| The right side | Order |
|---|---|
| No `old`: `x = T(a());` | The old value goes. Then everything is built in place |
| `old` before an input: `x = T(old a());` | The input runs. The old value goes. The rest is built in place |
| `old` before the whole right side: `x = (old T(a()));` | The new value is built in its hidden local. The old value goes. The new value is relocated in |

Everything else follows from the rules of a local. A borrowed receiver
observes `t`, and `&(old text)` is its address, good until the end of the
statement. In the third row the destination is not free yet, so the new
value waits in its hidden local, and that costs one relocation. In a
`for` loop, `cursor = (old cursor).advance()` runs its marked operand
at the start of each update.

**A guard can be inside `old`.** `consume(old c ? A(1) : A(2))` tests
`c` early and builds only the selected value. The parameter can hold
even a non-relocatable `A`. Putting `old` in either value arm instead
is an error, as is placing it in the right operand of `&&` or `||`
([err-guarded-old](diagnostics.md#err-guarded-old)). Put a statement
inside an `if` to guard the entire operation.

Basic assignment stays read-then-store, including self-assignment. Compound
assignments are unchanged. Advanced assignment has type `void` and cannot be
overloaded. It offers no rollback if the build terminates.

### 8.1 Self-assignment and dependent inputs

While the right side of an Advanced assignment runs, the old value is gone.
For a local or a by-value parameter the compiler knows that. The
destination is Inactive during the right side, and every use of it there is
a compile-time error, outside an `old` operand:

```huc
current = current;        // Error, not a no-op.
current = copy current;   // Error, not a safe self-copy.
text = Text(text.size()); // Error. Valid as Text(old text.size()).
text = Text(text.view()); // Error.
text = text.rebuilt();    // Error.
tree = copy *tree.left;   // Error. Valid as copy *(old tree.left).
```

A destination that is not tracked gets no such check: a field of a borrowed
`self`, an element, a pointee, and a global. There the same lines compile,
and reading the old value is undefined behavior:

```huc
*destination = *source;                 // Undefined if the slots alias.
self.name = Text(self.name.size());     // Undefined: reads the old name.
self.name = Text(old self.name.size()); // Valid: the size is read first.
```

The compiler adds no implicit address test or copy-first fallback. Ordinary
typing, permission, and moved-value checks still apply. The second line
should get [warn-read-after-drop](diagnostics.md#warn-read-after-drop).
Optional sanitizers do not change the language contract.
Undefined behavior need not produce a runtime error or crash.

Saving the whole field by moving it out leaves an empty slot for
cleanup. In `self.buffer = grow(old self.buffer);` that cleanup is
undefined behavior ([warn-old-move](diagnostics.md#warn-old-move)).
For a writable Advanced field in stable storage, use
`init_at(&self.buffer, grow(old self.buffer));`. A whole tracked local
in `buffer = grow(old buffer);` is already Inactive at assignment and
has no such cleanup.

Even different object addresses can be unsafe. The right side must not need
a resource that is destroyed with the old destination:

```huc
text = Text(old text.view()); // Undefined if the init reads freed characters.
tree = copy *(old tree.left); // Undefined if tree's cleanup destroys left.
```

No path or wrapper analysis is required. If `view()` returns an independently
owned value instead, using it can be valid. Passing a pointer, keeping a
view, or wrapping it in another function does not itself keep storage alive.
The destination address must also stay valid: an `old` operand and the right
side must not reallocate a container holding the destination element.

When the replacement needs the old value while it is built, mark the whole
right side, or complete it in a separate statement:

```huc
text = (old make_replacement(&text));

let mut replacement: Text = make_replacement(&text);
text = replacement;
```

Libraries that permit equal source and destination slots must handle them
explicitly. For example, a library can choose to guard a pointer-based copy
with `if (destination != source) { *destination = copy *source; }`. This is
the library's policy, not a hidden exception to `copy`.

### 8.2 Tracked state and result placement

Assignment to a destination the compiler tracks as inactive skips destination
destruction and begins a new active lifetime:

```huc
let mut first: File = File(probable_os_open("a.dat"));
let mut second: File = first; // destructive relocation; first inactive

first = File(probable_os_open("b.dat")); // first active again
```

Assignment is also allowed when the destination is MaybeActive. The compiler
asks the active flag at run time, and destroys the old value only on paths
where it is still live. The destination is Active afterward. A fixed
`[noinit]` local is the exception: it may be assigned only where it is
Inactive (section 4.2).

In `x = wrap(old x)`, the `old` operand transfers the old `x` before the
destruction, so there is nothing left to drop. `x = wrap(x)` is an error:
the destination is Inactive while the right side runs. Existing
containing-root checks still reject `packet.field = make_field(packet)`
and `*(&x) = wrap(x)`.

Direct construction within a function uses its destination. An array literal
builds its elements there, and a conditional builds only its selected arm.
For relocatable values, `return make()` crosses two handovers, even if no byte
moves. Pointers derived before each handover cannot access the value afterward.
Only a non-relocatable type keeps its construction address across calls.
Returning an unmarked existing Advanced local requires relocation; an
optimization cannot make a forbidden relocation legal. A named Advanced arm
also requires relocation: the conditional is a value, not a place. For example,
`x = c ? copy x : copy other` is an error for a local `x`, because the
right side uses the destination.

The tracked-state reinitialization rule does not apply to a slot made
inactive through pointer extraction.
Extraction did not update any aliased local's cleanup state. Ordinary
assignment through a pointer, or through a local still tracked as active,
would try to destroy the old value. Use `init_at(pointer, value)` to
initialize inactive manual storage without old-value destruction (section 9.2).
The new value must be live before any
pending automatic cleanup reaches the slot. For a mutable local there is a
second way: `x.[active] = false;` tells the compiler that nothing is there,
and a later assignment then builds in place (section 9.5).

## 9. Destruction with `drop`

A structure may declare at most one destructor body:

```huc
fn drop(&mut self) -> void;
```

It must:

- be an unnumbered runtime method;
- have no ordinary parameters besides its explicit receiver;
- return exactly `void`;
- have a writable receiver;
- not be overloaded.

`drop` cannot be called directly or have its address taken. The compiler calls
it once when an active value is **destroyed**. Destructive relocation is not
destruction: it ends the source lifetime without calling source `drop`, and the
destination becomes responsible for later cleanup. `drop` is intended
to release resources that are not already represented by automatically
destroyed fields. The `drop name;` statement destroys a local early
(section 9.4).

All HUC0 structure members are public. Compiler-inserted destruction applies
wherever destruction of an active value is required.

After `drop` returns, fields are destroyed in reverse declaration order.

```huc
struct [nocopy] Session {
    let log: Logger;
    let socket: Socket;
    let mut native_transaction: i64;

    fn init(&mut self, mut log: Logger, mut socket: Socket, native_transaction: i64)
        : log = log,
          socket = socket,
          native_transaction = native_transaction,
    {
    }

    fn drop(&mut self) -> void {
        if (self.native_transaction != 0) {
            probable_abort_transaction(self.native_transaction);
            self.native_transaction = 0;
        }
    }
}
```

Destruction order is:

1. `Session.drop`;
2. destruction of the inline `socket` field;
3. destruction of the inline `log` field.

`drop` must not manually destroy Advanced fields that normal field cleanup
will destroy. Direct extraction from a writable field is allowed, including
inside `drop`, but it does not suppress subsequent automatic field cleanup.
Leaving that field inactive when `drop` returns is undefined behavior. Refill
it with `init_at`, or use `take` when its default replacement is suitable.

HUC0 has no exception unwinding. A
[fatal runtime error](huc0-specification.md#65-destruction-order)
terminates the process and may skip pending `drop` operations.

**Cleanup on a jump.** A `goto` ends the bindings it leaves, including
any declaration crossed backward in the same block. Destroy live
values in reverse declaration order, leaving the innermost scope first.
A delayed initializer leaves the declaration in its original position.

```huc
{
    let [noinit] file: File;
    let guard: Guard = Guard();
    if (!ready()) { goto done; }
    file = open(path);
}
label done: return 0;
```

The jump destroys only `guard`. Normal exit destroys `guard` before
`file` even though the file was built last. A `goto` leaving the scope
of an active `[result]` local destroys it too. See
[labels and jumps](huc0-specification.md#732-labels-and-goto).

### 9.1 When temporary values are destroyed

An unconsumed temporary stays alive until its full expression finishes. In
an ordinary statement, that usually means the semicolon. Remaining active
temporaries are then destroyed in reverse order of completed initialization.

Assume `make_text()` returns an Advanced `Text`, and `view()` returns a
non-owning view of its characters:

```huc
print(make_text().view());
```

The temporary `Text` stays alive through `view()` and `print()`. It is
destroyed after `print` returns. This works if `print` only uses the view
during that call; storing the view for later does not keep the text alive.

In contrast:

```huc
let view: View = make_text().view(); // temporary Text is destroyed here
print(view); // undefined behavior: the view's source is no longer alive
```

The `view` local survives into the next statement, but the text does not.
Keep the owning value in a local instead:

```huc
let text: Text = make_text(); // initializes text, not a discarded temporary
let view: View = text.view();
print(view);
```

Some boundaries are not semicolons:

- A condition's temporaries are destroyed after its result is computed,
  before the selected `if` branch or loop body starts. A loop cleans them up
  on every condition evaluation, including the final false one.
- A `switch` saves its selector value and finishes cleaning up selector
  temporaries before the selected arm starts. Arm locals are cleaned up
  on the edge that leaves the arm.
- A `for` initializer cleans up its temporaries before the first condition.
  Each expression in its comma-separated update list cleans up its own
  temporaries before the next update or condition; this is not a comma operator.
- A field initializer cleans up its temporaries after initializing that
  field, before the next field or the constructor body.
- A `return` binds its result, destroys the expression's remaining temporaries,
  then cleans up the function's remaining locals and parameters.

A value declared in a `for` initializer is not a temporary. It stays alive
across iterations and is cleaned up when the loop exits, if still active.
Body cleanup precedes the updates on normal completion and on a
`continue` targeting this loop. Every exit that leaves the loop
skips its updates and cleans up active body and header locals,
except for a result returned by name. A false first condition also
cleans up the header value.

In the [grid search](huc0-specification.md#733-labeled-loop-exits),
`continue rows;` first leaves the inner body, the inner header and
the outer body, in that order. Only then does the outer update run.
`break rows;` also leaves the outer header. `goto rows;` leaves the
same scopes as `break rows;` and then runs the outer initializer again.

Individual arguments, nested calls, and short-circuit operands do not end
the caller's full expression. Their unconsumed temporaries stay alive until
that expression ends. An unevaluated operand creates nothing to destroy.

Transfers still happen at the usual point. For example, a `Text` passed by
value becomes the callee's parameter, not a caller-owned temporary waiting
for the semicolon. The parameter is cleaned up before the call returns unless
transferred onward. Consequently, this does not become valid:

```huc
fn bad_view(text: Text) -> View {
    return text.view(); // text is destroyed before the caller resumes
}

print(bad_view(make_text())); // the returned view already dangles
```

A transferred temporary is inactive and is not destroyed a second time.
Similarly, a value built directly in a local or return result follows that
destination's lifetime. These rules add no hidden copy or lifetime extension.
See [language specification section 6.5.1](huc0-specification.md#651-temporary-values)
for the precise boundaries.

### 9.2 Constructing and destroying values in manual storage

The two intrinsics separate a value's lifetime from its storage allocation:

```huc
init_at(slot, File(handle)); // inactive slot becomes a live File
drop_at(slot); // close the File; its slot becomes inactive again
```

`slot` has type `mut File*`. It must point to valid, writable storage of the
right size and alignment. Neither operation allocates or frees that storage,
nulls the pointer, or registers automatic cleanup. Constructors and `drop`
methods still perform whatever resource operations their bodies specify.

`init_at(pointer, value)` infers the type from `mut T*` and returns
`void`. It evaluates the pointer once. From then on any old value in the
slot is gone, without cleanup. Then it builds the value there, as a
declaration builds its initializer. Enclosing objects stay alive. Only an
operand marked `old` runs before the pointer is evaluated. For the
replacement:

- Basic values copy.
- Advanced values transfer from an eligible source, leaving that source
  inactive. A named source needs binding `mut`.
- `copy value` explicitly copies into the slot when supported.
- `T(arguments)` constructs directly in the slot; it does not first create
  and move a temporary. This also preserves the final `&self` address.
- A call hands over its relocatable result at return. Only a non-relocatable
  result has the same guaranteed address through nested calls (section 8.2).
- Array literals build in the element slots; `?:` forwards the destination
  to its selected arm.

There is no hidden by-value parameter between the initializer and the slot.
For a default structure constructor write `init_at(slot, T())`; for a
scalar, supply its value. Arrays use a literal or another array value, not
`T[N]()`. Helper temporaries still follow the enclosing
expression's lifetime, but the newly constructed value is not destroyed at
the semicolon.

`drop_at(pointer)` returns `void`. It performs full destruction: `drop`,
if present, followed by automatic field cleanup in reverse order. A Basic
value has no cleanup code, but its lifetime ends too. Source bytes need not
be cleared. This is distinct from extraction: `let result: T = *slot;`
transfers an Advanced value without running its destructor.

These are unchecked operations. Destroying an inactive value or passing an
invalid pointer is undefined behavior. Constructing over a live value is
allowed, but skips its cleanup and can leak resources. Neither construction
nor Advanced assignment has a same-storage no-op. Ordinary assignment drops
the old Advanced value; `init_at` never does.

`init_at(&item, Item(old item.id))` reads the scalar argument before the
old lifetime ends. With no `old` the argument would read a value that is
gone. In `init_at(&item, make(&item))`, the factory runs after that
lifetime ends and must not read the old value. Keeping a pointer does not
preserve the object.

**Automatic cleanup is not changed through aliases.** For example:

```huc
let mut file: File = File(first_handle);
let slot: mut File* = &file;

drop_at(slot); // file's tracked state is unchanged, but its old value is gone
init_at(slot, File(second_handle)); // restore a live File before scope exit
```

Without the reconstruction, scope exit would try to destroy an inactive
`file`. Conversely, constructing into storage whose local name is already
tracked as Inactive does not by itself make that name active again. The
program says so with `name.[active] = true;` (section 9.5). Without that
statement, the value must be accessed and cleaned up through manual-storage
operations. The same rule applies to fields: these operations do not
disable automatic field cleanup, and a field has no flag to set.

Both intrinsics require a writable typed pointer. They can directly address
raw-pointer slots when given the corresponding pointer-chain type. Their names
are unqualified, cannot be overloaded, and cannot be used as function values.
See
[language specification section 6.7](huc0-specification.md#67-manually-managed-storage)
for the full contract.

### 9.3 Reserving raw inline storage

An aligned `u8[N]` or `c8[N]` array provides inline storage for any complete
runtime object type. `[noinit]` leaves its bytes unwritten. No payload is
constructed until the programmer constructs it. A `[noinit]` local starts
Inactive, so the program sets its active flag before it takes the address
(section 9.5). A field needs no such line:

```huc
// Example target: File has size 4 and alignment 4; reserve two slots.
let [align(4), noinit] mut storage: u8[8];
storage.[active] = true; // live at once; the bytes are unwritten
let slots: mut File* = ptr_as<mut File*>(&storage[0]);
init_at(slots, File(first_handle));
init_at(slots + 1, File(second_handle));

let file: File = *(slots + 1); // second payload becomes inactive
drop_at(slots); // close the first File
// Byte-array cleanup performs no File drops; file has ordinary cleanup.
```

The whole payload must fit in the byte array at an address aligned for its
type. Typed pointer arithmetic can traverse this byte region, including
unused capacity, or form a one-past pointer. Neither taking the address nor
casting it reads the bytes. `size_of<T>()` and `align_of<T>()` provide target
layout constants in expressions. Array counts and alignment arguments require
literals. So a buffer spells values that are suitable for its target.

[`bit_as`](huc0-specification.md#551-reinterpreting-bits-with-bit_as)
reads the entire numeric representation. For a `u8[4]` buffer all four
bytes must be written before `bit_as<u32>(buffer)`. Copying the buffer
as a Basic array can still carry unwritten bytes. Reinterpreting the
bits creates no live payload in the buffer.

The byte array is Basic. A copy or handover of a Basic aggregate carries only
the bytes. Relocating or handing over an enclosing Advanced value transfers
its live payloads at the same offsets, without scanning slots or clearing the
source. Pointers into the old region cannot access
those transferred payloads. A container
must track its initialized range, destroy those objects in `drop`, and copy
them explicitly if it offers a `copy` method. A `drop` makes a wrapper
Advanced, and then nothing copies its raw storage by itself. Such an
owner is copyable only when it writes a `copy` with a body that makes a
valid logical copy. A fieldwise copy would copy the bytes only.
Relocating or handing over an Advanced owner with a live non-relocatable
payload in its inline storage is undefined behavior.
Such an owner should itself be
`[norelocate]` (section 7.2).

Whole-aggregate representation copies and relocations can carry unwritten
bytes without reading them as scalar values. Reading an unwritten scalar is
still invalid. Neither array cleanup nor the compiler supplies payload drops.

An inline optional can use one aligned byte region and a flag.
A [native union](huc0-specification.md#412-native-unions) can share
the region among typed members. In either case the owner must
supply any tag and must release or extract its live resources.
See [the byte-storage contract](huc0-specification.md#675-byte-arrays-as-object-storage)
and the concrete container operations in section 12.

For allocated storage, allocator APIs must honor the requested size and
alignment and permit constructing the chosen element type. Check capacity
multiplications for overflow. Allocation does not construct elements; freeing
storage does not run their cleanup.

A copied Basic source remains live; an extracted Advanced source does not.
The Basic source need not be retired before
`init_at` reuses its slot: the intrinsic ends its old lifetime. Explicit
`drop_at` is also allowed and emits no user cleanup call. Do not destroy
the already-inactive Advanced source.

### 9.4 Ending a local early: `drop`

One statement ends a local's lifetime before its scope ends:

```huc
drop value;   // run the full cleanup now
```

`drop` runs the cleanup that the scope end would have run: the `drop` method,
then fields in reverse order, or array elements in decreasing index order.
It makes the local Inactive: a later use is a compile-time error until a
whole new value is assigned, and the scope end skips it.

```huc
fn update(mutex: mut Mutex*, path: c8*) -> void {
    let mut guard: LockGuard = LockGuard(mutex);
    let mut file: File = open_locked(path);
    write_header(&file);
    drop guard;        // unlock now; file stays open
    write_body(&file); // runs without holding the lock
}                      // file closes here; guard is already Inactive
```

The operand is one named, mutable local or by-value parameter whose tracked
state is Active. Fields and pointees keep using `drop_at` and
`init_at`. A Basic operand runs no code but still ends the binding.
In a runtime branch or loop, the statement works like a conditional
transfer: the local becomes MaybeActive at the join, and the active flag,
kept at run time, decides its scope-end cleanup. The statement does not move
the object, so it works on `[norelocate]` locals.

The tracked state does not see `drop_at(&local)` or extraction through a
pointer, so `drop` has an unchecked precondition: every part of the local
must be live. After `drop_at(&local)`, or after the whole local was
extracted through a pointer, `drop` is undefined, even while tracking still
says Active (specification
[section 7.6](huc0-specification.md#76-ending-a-local-early-drop)).

For fully live, relocatable values, a by-value library function gives the
same result as `drop`, because a callee destroys its by-value parameters
before returning:

```huc
fn dispose_file(mut file: File) -> void {
    drop file;
}
```

The statement is still needed for `[norelocate]` locals, which cannot be
passed by value. Rust's `mem::drop` is a by-value library function.

### 9.5 The active flag of a local

The compiler tracks whether a local holds a value (section 7.5). Its three
states are one flag, the active flag. Two statements let the program set it:

```huc
value.[active] = true;    // the compiler now treats the local as live
value.[active] = false;   // the compiler now treats it as holding nothing
```

**An assignment to `x.[active]` changes how the compiler treats the local.
It does not build or destroy the object.** Nothing runs, and the storage is
not touched.

- The local is a named, mutable local or by-value parameter, in any tracked
  state. A field, a global, and a place behind a pointer have no flag.
- The value is the literal `true` or `false`. The flag cannot be read, so it
  exists at run time only where it already did: where paths disagree and a
  cleanup depends on it.
- `[active]` is not a member. `x.active` still means a field or a method
  named `active`.

See specification
[section 7.7](huc0-specification.md#77-the-active-flag-of-a-local) for the
full rules.

**Cancelling the cleanup.** With the flag false, the scope end destroys
nothing, a later use by name is an error, and a later assignment builds in
place:

```huc
fn hand_off(mut file: File) -> void {
    let handle: i32 = file.handle;
    file.[active] = false; // no sentinel; file's drop never closes the handle
    adopt_handle(handle);  // adopt_handle now owns it
}
```

The object itself stays live until the program destroys it, moves it away,
or builds over it, or until its storage ends. A pointer that was saved
before still points to a live object. The statement touches nothing, so it
also works when the local is no longer whole:

- after a field was extracted;
- after only a base was built over the base part of an object in a virtual
  hierarchy (section 7.6);
- after `drop_at(&local)`, or after the whole local was extracted
  through a pointer.

It cancels the remaining cleanup, and it releases nothing that is left: not
the new base, and not the other fields. A by-value helper could not do this
for an owner with an extracted field. It would relocate the owner, with
undefined behavior.

**Building through a pointer.** A `[noinit]` local has no value yet
(section 4.2), so `&file` is an error. When a function builds the value
through a pointer, the program sets the flag first:

```huc
let [noinit] mut file: File;
file.[active] = true;                // the compiler now treats it as live
if (!try_open(path, &file)) {
    file.[active] = false;           // nothing was built: no cleanup
    return -1;
}
read_header(&file);                  // closed at the end of the scope
```

Between the flag statement and the build, the flag is ahead of the truth:

- Keep the two together. An exit from the scope between them would destroy
  a value that was never built.
- Set the flag back when the build fails, before control leaves the scope.
- Do not assign an Advanced value there. The assignment would first destroy
  a value that is not there. Use `init_at`.

The same pattern builds an array element by element, and it lets C fill in
a structure:

```huc
let [noinit] mut rows: Row[64];
rows.[active] = true;
for (let mut i: usize = 0; i < 64; i += 1) {
    init_at(&rows[i], Row(i));
}
// All 64 elements are destroyed when `rows` goes out of scope.
```

**What the program must make sure of.** While the flag is true, a value
must be there whenever the compiler or the program reads it or destroys it.
A scalar or a C type gets its value from a store. A HUC structure must be
built, by `init_at` or by an assignment that builds. Writing its
fields one by one is not construction. The flag never brings a value back:
after `drop x;` or `drop_at(&x)`, the program builds a new one.

The flag is not tied to `[noinit]`. A local that was moved away is Inactive
too. The program can set its flag, build a new value through `&x`, and use
the local by name again.

Rust has a wrapper type and two functions for these steps:
`MaybeUninit<T>` with `assume_init`, and `mem::forget`. HUC needs no
wrapper type, because the compiler already tracks the local.

### 9.6 Destruction in a hierarchy

Destroying a derived object runs its own `drop`, then its own fields in
reverse order, and then the same for its base part. With the `Log` of
section 7.6:

1. `Log.drop`;
2. destruction of `pending`;
3. `Handle.drop`.

A local, a field, and an array element are always destroyed whole, because
their type is known exactly. `drop_at` through a pointer uses the type of
the pointer
([specification section 4.10.10](huc0-specification.md#41010-destruction)):

```huc
fn release(handle: mut Handle*) -> void {
    drop_at(handle); // Handle.drop only, also when the object is a Log.
}
```

When the object is a `Log`, its `drop` and its `pending` field are skipped, and
what they own leaks. The result is defined. In C++, `delete` through such a
pointer is undefined behavior.

To destroy the whole object through a base pointer, the hierarchy must be
virtual, and the base must mark its `drop`:

```huc
struct [virtual] Stream {
    fn [fieldwise] init(&mut self);

    fn [virtual] drop(&mut self) -> void {
    }
}

struct FileStream : Stream {
    let file: File;

    fn init(&mut self, mut file: File) : file = file {
    }
}

fn delete_stream(stream: mut Stream*) -> void {
    drop_at(stream); // Finds the real type: destroys `file` too.
    probable_free(ptr_as<mut u8*>(stream));
}
```

| Base | `drop_at` through a base pointer | Cost |
|---|---|---|
| Plain `[base]` | The base part only | A direct call; no code for a Basic base |
| `[virtual]`, with no virtual `drop` | The base part only | The same |
| `[virtual]`, with `fn [virtual] drop` | The whole object | One call through the table |

Nothing is dispatched unless the program asks for it. That is why a virtual
structure does not get a virtual `drop` by itself.

## 10. Parameters and argument order

Methods declare their receiver explicitly. `&self` and `&mut self` borrow caller
storage; `self` and `mut self` bind an owned first parameter before ordinary
arguments. Owned self is fixed unless marked mut. Both get automatic cleanup,
but only mut self supports onward Advanced relocation, drop, or an
assignment to self.[active]. The
expression self is an object place; &self has writable pointee permission only
for the two mutable receiver forms. Bare names never implicitly find fields.

An owned call on a named Advanced root transfers it and updates its tracked
state. Pointer calls `p->finish()` and `(*p).finish()` both use unchecked
extraction for Advanced pointees: require mut T*, leave the slot inactive, and
do not cancel the caller's automatic cleanup. Restore the slot or exclude its
cleanup. Basic owned receivers copy. A fresh relocatable receiver is handed over
at call entry; a non-relocatable receiver is built in its parameter's place.

`x = x.transform()` is an error for an Advanced local `x`: the assignment
destroys the old value first, so the right side cannot use `x`. In
`x = (old x).transform()` an owned receiver takes `x` before that, and no
old value remains to destroy. With a borrowed receiver, mark the whole
call: `x = (old x.rebuilt())` builds the result first, and it is then
relocated in. Receiver-only overloads are forbidden;
the call cannot choose ownership behavior as an overload tie-breaker.
See [receiver rules](huc0-specification.md#464-receivers-and-static-functions).

Parameters are passed by value. Their behavior follows their type:

```huc
fn inspect(document: Document*) -> void {
    // raw observation; caller retains the value
}

fn revise(document: mut Document*) -> void {
    // writable observation; caller retains the value
}

fn summarize(metadata: Metadata) -> void {
    // copies when Metadata is Basic
}

fn consume(document: Document) -> void {
    // consumes when Document is Advanced; destroys it on return
}

fn relay(mut document: Document) -> void {
    probable_send(document); // transfers the Advanced parameter onward
}
```

For an Advanced `Document`:

```huc
let mut document: Document = Document(...);

inspect(&document); // observation; no relocation
revise(&document); // writable observation
consume(document); // relocation; caller's document becomes inactive
```

Argument expressions and their corresponding parameter initializations occur
strictly left-to-right. It makes relocations, allocation, I/O, device access,
counters, and temporary construction follow source reading order. It also
gives the section 7.5 check one fixed order to follow.

```huc
fn compare_versions(left: Document, right: Document) -> i32;

let mut document: Document = Document(...);
let ordering: i32 = compare_versions(copy document, document);
```

HUC copies `document` for `left`, then relocates the original into `right`.
Reversing the arguments is a compile-time error: `document` is already
inactive when `copy document` runs. Passing `document` by value twice is
rejected for the same reason.

The LLVM backend must finish binding each argument before starting the next.
For a fresh relocatable argument, handover happens at call entry. If its
constructor publishes a pointer to a field, a later argument can still write
through that pointer. The callee receives the updated field value. A pointer
published before an inner factory returned its result is already stale at
that factory's handover (HUC0 specification section 6.9).

### 10.1 Selecting a value or observing one

The conditional operator produces a value. For live, writable Advanced locals,
`(condition ? first : second).size()` transfers the selected value to a
temporary, calls its method, and destroys the temporary at the semicolon. Both
original locals are then MaybeActive, so later named use is rejected. Compilers
are encouraged to issue
[warn-conditional-move](diagnostics.md#warn-conditional-move).

For a borrowed `size` receiver, observe one without transferring it using either
form:

```huc
(condition ? &first : &second)->size();
condition ? first.size() : second.size();
```

Each evaluates only the selected observation. The pointer form copies an
address, which is Basic; it does not extend the pointee's lifetime. A selected
named Advanced value still transfers in a direct-result position; a selected
constructor, call, copy, or array literal can build directly in the supplied
destination (section 8.2). Elsewhere it builds directly in the conditional's
temporary, which is what lets `[norelocate]` types use `?:`.

## 11. Return values

Returning a Basic value as the same Basic type follows the normal copy rule:

```huc
fn origin() -> Point {
    let point: Point = Point(0, 0);
    return point;
}
```

Returning an unmarked Advanced local requires destructive relocation:

```huc
fn open_file(path: text::View) -> File {
    let mut result: File = File(probable_os_open(path));
    return result; // relocation; result becomes inactive
}
```

For an unmarked local, the implementation may construct
directly in caller-provided
result storage only when it preserves observable behavior, including constructor
addresses and required `copy` method calls. This named-return optimization is
not guaranteed. A `copy` method runs exactly when required by an evaluated
`copy` expression. A `[norelocate]` local with no mark cannot be returned by
value at all; return a direct result instead (section 7.2), or mark the
local as below.

**A local that is the result.** The address guarantee depends on whether
the type can relocate, not on whether it has a destructor
(specification section 7.8):

```huc
fn open_file(path: text::View) -> File {
    let [result] mut file: File = File(probable_os_open(path));
    return file; // hand over the File; its handle is not closed here
}
```

- **Relocatable, Basic or Advanced:** `return file;` ends the marked local.
  Later cleanups must not use a saved pointer to it, even if the bytes stayed
  at the same address. No second cleanup runs for the handed-over value.
- **Non-relocatable:** the marked local is the caller's object throughout.
  It must be live at return and still live when the function finishes.
- **In the scope of a result local, every `return` returns that local.**
  To return another value there, assign it to the local first.
- **The mark is in the body.** No signature and no call changes.
- A call returning a relocatable array, structure or union, native
  or imported, reserves its destination for the duration of the call.
  Until return the function can use its result or a pointer derived
  from it. An independent alias does not grant access.
  Nobody may access that result during the remaining cleanup.
- A later cleanup may still change a live **non-relocatable** result. An
  unmarked Basic local also stays live for its ordinary scope, but its return
  copies its value *before* that cleanup. Adding the mark is not just a hint.

The result is bound before return-expression temporary cleanup, which runs
before cleanup of remaining locals and parameters. A returned owner survives
in the caller; a returned pointer or view does not keep its source alive.

Comparable C++20:

```cpp
Point origin() {
    const Point point{0, 0};
    return point;
}

File open_file(std::string_view path) {
    File result(probable_os_open(path));
    return result;
}
```

## 12. Containers and element value semantics

A concrete container follows the same value model as other code. It copies
Basic elements, relocates Advanced elements without calling `copy`, and cannot
grow by relocating non-relocatable elements. Growth can invalidate raw pointers
without a diagnostic. Stable-address storage is needed when values cannot move.

The container is responsible for its backing storage and initialized element
range. It must ensure that old slots whose values were transferred receive
no element cleanup. Extraction through a writable pointer provides the
transfer itself. For example, with the `File` type above:

```huc
// Preconditions: storage holds *length live Files, *length > 0,
// and length points to separate writable container bookkeeping.
// The container, not automatic element cleanup, manages these slots.
fn pop_file(storage: mut File*, length: mut usize*) -> File {
    let last: usize = *length - 1;
    let [result] mut file: File = *(storage + last);
    *length = last; // exclude the inactive slot from later element cleanup
    return file; // ownership passes to the caller; no second close
}
```

The element is extracted into the marked local. Its handover need not move
any bytes, but the caller cannot rely on the address of either source.

The returned `File` is responsible for closing the handle. The old slot has
no live `File` and receives no destructor call; neither its bytes nor the
source pointer need clearing. The backing allocation stays allocated.
The container must construct a new value before including that slot in its
initialized range again. No copy, replacement value, or per-element flag
is needed to pop.

`init_at` and `drop_at` complete the element-lifetime operations.
Extraction needs no separate intrinsic. For example, alongside `pop_file`:

```huc
// The live prefix has *length elements; storage has spare capacity for one more.
// length points to separate bookkeeping, not into the element storage.
fn push_file(storage: mut File*, length: mut usize*, mut file: File) -> void {
    init_at(storage + *length, file);
    *length += 1; // publish the slot only after construction succeeds
}

// The container owns cleanup of exactly the live prefix.
fn clear_files(storage: mut File*, length: mut usize*) -> void {
    while (*length > 0) {
        *length -= 1;
        drop_at(storage + *length);
    }
}
```

Relocation into a different inactive slot can be written
`init_at(destination, *source)` through writable pointers. For an
Advanced element the old slot then needs no destruction; container bookkeeping
must exclude it from later cleanup. Deallocating backing storage is a separate
library operation. Direct `storage[index]` extraction has the same effect.
There is still no user-defined relocation hook. `take storage[index]` instead
leaves a live default replacement for an Advanced element; it is not the same
as removing a slot from the container's live range.

**Elements in a hierarchy.** A container may hold a `[base]` structure by
value. Its elements are then exactly that structure, so the helpers above
stay correct.

- To put a derived value in, convert it first:
  `push_handle(storage, length, as<Handle>(log))`. Only the base part is kept.
- To keep whole objects of different derived structures, hold pointers.
- Helpers like these treat each slot as exactly its declared type. Do not
  give them base pointers into derived objects. `init_at` builds exactly
  its pointee type, and in a virtual hierarchy that turns a derived object
  into a base object (section 7.6).

## 13. A complete resource-managing value example

The following HUC program combines construction, observation, mutation,
explicit copying, destructive relocation, value assignment, parameter
transfer, and destruction:

```huc
module examples.image_asset;

import std.io as io;
import std.memory as memory;

struct Image {
    let mut pixels: mut u8*;
    let width: usize;
    let height: usize;
    let stride: usize;

    fn init(&mut self, width: usize, height: usize)
        : pixels = memory::allocate_zeroed_bytes(width * height * 4),
          width = width,
          height = height,
          stride = width * 4,
    {
    }

    fn byte_count(&self) -> usize {
        return self.stride * self.height;
    }

    fn fill(&mut self, value: u8) -> void {
        memory::fill_bytes(self.pixels, value, self.byte_count());
    }

    fn copy(&self) -> Image {
        let [result] mut image: Image = Image(self.width, self.height);
        memory::copy_bytes(
            image.pixels,
            self.pixels,
            self.byte_count(),
        );
        return image; // the caller owns the copied pixels
    }

    fn drop(&mut self) -> void {
        if (self.pixels) {
            memory::free_raw_bytes(self.pixels, self.byte_count());
            self.pixels = null;
        }
    }
}

fn print_shape(image: Image*) -> void {
    io::println(image->width, "x", image->height);
}

fn invert(image: mut Image*) -> void {
    probable_invert_bytes(image->pixels, image->byte_count());
}

fn upload(image: Image) -> void {
    probable_gpu_upload(image.pixels, image.width, image.height);
} // image is destroyed here

fn main() -> i32 {
    let mut working: Image = Image(1920, 1080);
    working.fill(0);

    print_shape(&working); // observe
    invert(&working); // writable observation

    let snapshot: Image = copy working; // calls Image's copy method

    let mut outgoing: Image = working; // working becomes inactive
    print_shape(&outgoing);
    upload(outgoing); // outgoing becomes inactive

    print_shape(&snapshot);
    return 0;
} // snapshot destroys its independently copied pixel buffer
```

An analogous C++20 program uses a move-aware RAII `Image` value:

```cpp
class Image {
public:
    Image(std::size_t width, std::size_t height)
        : pixels_(std::make_unique<std::uint8_t[]>(width * height * 4)),
          width_(width),
          height_(height),
          stride_(width * 4) {
        std::memset(pixels_.get(), 0, byte_count());
    }

    Image(const Image& source)
        : Image(source.width_, source.height_) {
        std::memcpy(pixels_.get(), source.pixels_.get(), byte_count());
    }

    Image& operator=(const Image& source) {
        if (this != &source) {
            Image temporary(source);
            *this = std::move(temporary);
        }
        return *this;
    }

    Image(Image&&) noexcept = default;
    Image& operator=(Image&&) noexcept = default;
    ~Image() = default;

    std::size_t byte_count() const {
        return stride_ * height_;
    }

    void fill(std::uint8_t value) {
        std::memset(pixels_.get(), value, byte_count());
    }

private:
    std::unique_ptr<std::uint8_t[]> pixels_;
    std::size_t width_;
    std::size_t height_;
    std::size_t stride_;
};

void print_shape(const Image* image);
void invert(Image* image);
void upload(Image image);

int main() {
    Image working(1920, 1080);
    working.fill(0);

    print_shape(&working);
    invert(&working);

    const Image snapshot = working;

    auto outgoing = std::move(working);
    print_shape(&outgoing);
    upload(std::move(outgoing));

    print_shape(&snapshot);
    return 0;
}
```

Both programs provide:

- inline values that manage resource storage;
- non-owning observation;
- mutable observation;
- deterministic RAII cleanup;
- deep logical copying;
- low-cost by-value transfer and replacement;
- by-value ownership transfer;
- return-value optimization opportunities.

HUC removes the need to spell `std::move`, delete copy members, or implement
move members. Its transfer operation is destructive relocation rather than a
customizable C++ move, so the source does not remain a live object.
In exchange, HUC does not offer custom implicit copy assignment, custom
relocation behavior, C++ references, or C++ value-category overloads.

## 14. C++ correspondence table

| HUC operation | Closest C++20 operation | Important difference |
|---|---|---|
| `let value: T = T(...)` | `const T value(...)` | HUC is fixed by default |
| `let mut value: T = T(...)` | `T value(...)` | HUC spells writable storage explicitly |
| `let b: T = a` for Basic `T` | `T b = a` | Both copy |
| `let b: T = a` for relocatable Advanced `T` | `T b = std::move(a)` | HUC destructively relocates and ends the source lifetime |
| `copy a` for Advanced `T` | Copy construction | HUC makes a potentially expensive copy explicit |
| `destination = copy source` | Copy assignment | HUC destroys the old value, then copies into its slot. A self-copy is an error for a local, and undefined through a pointer |
| `destination = source` for relocatable Advanced `T` | Move assignment | HUC drops the active destination, then performs non-overridable relocation |
| Advanced `destination = make(args)` | Assignment from a function result | HUC destroys the old value, binds the arguments, and receives the factory result. An argument marked `old` is bound first |
| `(old e)` | No direct equivalent | `x = T(old a());` has the order of `std::optional<T>::emplace(a())`. `x = (old T(a()));` has the order of a C++ assignment: the new value is complete before the old one goes |
| `T*` | `const T*` by default | HUC pointer is always raw and unchecked |
| `mut T*` | `T*` | Writable pointee |
| `T**` and longer chains | Nested raw pointers with corresponding access permissions | HUC permits chains, including through aliases; none of the levels owns its pointee |
| `&value`, including a pointer slot | `std::addressof(value)` | HUC accepts addressable data places and cannot overload `&`; it does not materialize a temporary |
| `fn copy(&self) -> T` | Copy constructor | Invoked only by explicit logical copying; never added by the compiler |
| `fn drop(&mut self) -> void` | Destructor body | Both run the body before reverse member cleanup, and the base part last; HUC has no exception unwinding |
| `fn [virtual] drop` | Virtual destructor | Without it, `drop_at` through a base pointer cleans up the base part only; HUC defines that result |
| `struct [virtual] S` with `fn [virtual] f` | A class with virtual functions | HUC marks the structure, so a plain hierarchy has no hidden pointer |
| `let b: Base = *p` through a base pointer | A slicing copy or move | Both are unchecked; in HUC an Advanced base part moves out and the derived fields stay behind |
| `as<Base>(derived)` | `Base b = d;` or `Base b = std::move(d);` | HUC needs the cast; it ends an Advanced source and cleans up its derived part at once |
| `struct [nocopy] S` | `S(const S&) = delete;` | The type still moves, by fixed relocation |
| An Advanced structure that declares no `copy` | `S(const S&) = delete;` | Beside a destructor, C++ still generates the copy, which is deprecated there |
| `fn [fieldwise] copy(&self) -> S;` | `S(const S&) = default;` | Both declare the member and leave its body to the compiler |
| `fn [fieldwise] init(&mut self, x: i32);` | Aggregate initialization, or a constructor whose initializer list is `: x(x)` and whose body is empty | HUC writes it in one line, and a call builds each argument in its field, as aggregate initialization does since C++17. A C++ constructor moves its by-value parameter into the member |
| `struct [norelocate] S` | `S(S&&) = delete;` | Direct results still build in place; a `copy` declaration stays allowed |
| `let [result] mut x: T = ...;` with `return x;` | Named return value optimization | HUC guarantees the final address for a non-relocatable type; a relocatable marked local ends at return regardless of placement |
| `drop x;` | No direct equivalent; ending the scope early | Runs cleanup now; a later use of `x` is a compile-time error |
| `x.[active] = false;` | No direct equivalent; `release()` on an owning handle | Cancels the cleanup of the whole local; the object itself stays live |
| `let [noinit] mut x: T;` | A scalar with no initializer; for a class type, `std::optional<T>` or raw storage with placement `new` | No first value is built; uses of the local are checked at compile time, with no added flag |
| Fixed HUC destructive relocation | Move constructor/assignment | HUC ends the source lifetime and has no user hook |
| Inactive source storage after relocation | Source remains alive after move construction | HUC source has no live object until reinitialized; C++ moved-from guarantees depend on the type, with standard-library types generally valid but unspecified |
| Advanced binding from `*p`, including arguments and returns | Move construction from `std::move(*p)` | HUC ends the source lifetime without drop or source clearing; the programmer must prevent later source cleanup. Plain `T v = *p` in C++ normally copies instead |
| Advanced binding from a writable field or element | Move construction from `std::move(object.field)` or `std::move(items[i])` | HUC ends the source lifetime without cancelling enclosing cleanup; it is the same unchecked extraction as `*(&place)` |
| `take place` | Close to `std::exchange` with a default value for Advanced types | HUC moves the value straight into its destination and then constructs the replacement in the source slot. In an assignment the old destination is destroyed first, so the two must not overlap. Basic values instead copy without resetting the source |
| `init_at(p, value)` | `std::construct_at(p, arguments...)` | HUC takes one initializer, including guaranteed direct destination construction, returns `void`, and can end an old lifetime without cleanup; neither operation allocates storage |
| `drop_at(p)` | `std::destroy_at(p)` | Both perform destruction without deallocation; HUC does not cancel an aliased local's scheduled cleanup |
| `T[N]`, `[e0, e1, ...]` | Fixed array / `std::array<T, N>` | HUC arrays are regular by-value types; category follows the element type and there is no pointer decay |
| Aligned `[noinit]` byte array | Uninitialized aligned byte buffer | Payload lifetimes are manual; only enclosing Advanced relocation transfers them |
| `size_of<T>()`, `align_of<T>()` | `sizeof(T)`, `alignof(T)` | Target layout constants; no value evaluation or construction |
| `offset_of<T>(.field)` | `offsetof(T, field)` for a standard-layout class | The layout supplies a byte offset even when packing forbids taking the field's address |
| `bit_as<T>(value)` | `std::bit_cast<T>(value)` | Preserves the bits of a fully written numeric value or array with the same target size |
| Unconsumed temporary | Usually destroyed at full-expression end | HUC specifies condition, initializer, and return boundaries and has no reference-based lifetime extension |
| Checked use of an Inactive or MaybeActive local | No corresponding C++ destructive-move state | HUC rejects named uses on uncertain paths; raw-pointer aliases remain unchecked |
| `(c ? a : b).size()` for writable Advanced locals | Same-type C++ lvalue arms can yield an lvalue | HUC transfers the selected value into a temporary; use `(c ? &a : &b)->size()` to observe |

“Comparable with C++” therefore means that ordinary C++ RAII and value-oriented
designs have direct HUC representations. It does not mean every C++ special
member, reference category, allocator hook, or overload pattern exists in HUC.

## 15. Required diagnostics

The compiler must reject:

- relocating from a fixed source slot;
- extraction of an Advanced value through a read-only `T*`;
- `take` of a non-place, or Advanced `take` without writable access or a
  valid zero-argument constructor;
- copying an Advanced structure that has no valid `copy` method, or one
  marked `[nocopy]`;
- a `copy` method with parameters, a writable receiver, or the wrong return
  type;
- more than one `copy` method in a structure, or one on a `[nocopy]` type;
- direct calls to a `copy` method;
- a `drop` with parameters or a non-`void` return;
- a `drop` without a writable receiver;
- more than one `drop` in a structure;
- direct calls to `drop`;
- attempts to declare a special move, relocation-constructor, or
  move-assignment hook;
- relocating a `[norelocate]` type from any source;
- `drop` whose operand is not a mutable, Active, named local or by-value
  parameter;
- an assignment to `.[active]` whose operand is not a named, mutable local
  or by-value parameter, and every other use of `.[active]`: reading it,
  taking its address, a value that is not the literal `true` or `false`, a
  compound operator, or another name in the brackets (section 9.5);
- `[noinit]` on a fixed field or global, beside a declaration initializer,
  or on a parameter (section 4.2);
- an assignment to a fixed `[noinit]` local that has a value, or may have
  one;
- any named use of a tracked local or by-value parameter that is Inactive
  or MaybeActive at that point, including a `[noinit]` local that some path
  did not build, and a later argument of the same call (section 7.5);
- a use of a local or by-value parameter in the right side of its own
  Advanced assignment, outside an `old` operand (section 8.1);
- `old` that does not stand right after the opening parenthesis of a
  parenthesized expression or of an argument list, and an argument list
  that holds an `old` operand beside another argument;
- an `old` inside the operand of another `old`, and `old` before an operand
  of the type `void`;
- an `old` marker anywhere inside the right operand of `&&` or `||` or
  either value arm of `?:` within one full expression, even with a
  constant condition ([err-guarded-old](diagnostics.md#err-guarded-old)).
- `mut` before a parameter of a fieldwise init (section 4);
- `[result]` on a field, a global, or a parameter; in a function whose
  result type is `void` or `never`; on a local whose type is not the
  result type of the function; and beside `[align(N)]` (section 11);
- a result local in the scope of another one, and, in the scope of a
  result local, a `return` whose operand is not the name of that local;
- a call whose argument evaluation relocates the root of its receiver, or
  relocates a local or parameter while another argument of that call is
  `&` applied to it or to one of its fields, also where `old` puts that
  argument first in the order of evaluation;
- unary `&` applied to a non-place result, literal, type, or function symbol;
- `ptr_as` with a source/target pair other than raw-pointer to raw-pointer,
  raw-pointer to `usize`, `usize` to raw-pointer, or the pairs with a plain
  function type (specification section 5.5);
- `init_at` or `drop_at` with incorrect arity, a non-pointer or
  read-only pointer operand, or an invalid/incomplete pointee type;
- `init_at` with an incompatible initializer or ineligible Advanced source;
- attempts to overload either lifetime intrinsic or use it as a function value;
- incomplete/invalid array element types, zero/nonliteral counts, or layout
  overflow;
- array literal count/type mismatches, or copying an uncopyable Advanced array;
- using the `void` result of `init_at` as a value;
- invalid type operands or value arguments for layout queries, or
  an invalid field path in `offset_of`;
- an ineligible source or destination or unequal sizes in `bit_as`;
- a base that is not complete, or not marked `[base]` or `[virtual]`; a
  second base; `[virtual]` on a structure that has a base, or beside
  `[base]`; `pack` on a structure that is a base or has one;
- a member with an inherited name;
- a base entry that is not the first entry, a base entry in a structure with
  no base, and `object.Type::field`;
- a function value of the wrong type, `&function`, `mut fn(...)`, and a
  conversion between a plain and a `[virtual]` function type;
- `[virtual]`, `[abstract]`, or `[override]` on a method of a plain
  structure; `[virtual]` or `[abstract]` in a leaf; an `[override]` that
  matches no inherited virtual method, or an override written without it;
- a virtual method with an owned receiver, or one first declared in an `impl`;
- a value of an abstract structure, or a leaf that leaves an abstract method
  without a body;
- a body on an `[abstract]` method, inline or in an `impl`;
- a derived value where a base value is required, without `as<Base>(value)`,
  including an inherited method with an owned receiver;
- `as<Base>(value)` to an abstract structure, of a `[norelocate]` structure,
  or from a fixed Advanced local;
- `[abstract]` or `[override]` on `drop`, or `[virtual]` on a `drop` in a
  plain structure, in a leaf, or below a `drop` that is already virtual.

The [ten default warnings](diagnostics.md#default-warnings) cover
lifetime hazards that can pass these checks. Section 8.4 of the
[specification](huc0-specification.md#84-warnings-and-checking-builds)
defines the defaults. A warning can be disabled.

Further warnings include [warn-shallow-copy](diagnostics.md#warn-shallow-copy)
when a copy shares a raw resource,
[warn-field-drop](diagnostics.md#warn-field-drop) when `drop` destroys
a field that still has automatic cleanup, and
[warn-self-relocation](diagnostics.md#warn-self-relocation) for storing
an address-dependent object in a relocating container. See
[other warnings](diagnostics.md#other-warnings) for the conditions and
exceptions.

## 16. Backend requirements

The HUC0-to-LLVM compiler must preserve these source semantics rather than
assuming LLVM provides HUC value lifetimes:

1. Basic/Advanced classification is decided by HUC semantic analysis.
2. A `copy` method, with a body or fieldwise, runs only for an evaluated
   `copy` that requires it.
3. Relocation transfers the representation, makes the whole source inactive,
   and requires no clearing of source bytes; it is non-failing and independent
   of user overloads.
4. Directly tracked inactive values are not dropped. Pointer, field, and
   element extraction leave prevention of source cleanup to the programmer.
   No per-field state or alias tracking is added.
5. Advanced assignment destroys the old active value, and then builds the
   right side in its slot. Only the values of `old` operands are evaluated
   before that, at the start of the full expression. No implicit identity
   branch is emitted.
6. `drop` runs before reverse field cleanup.
7. Arguments and parameter initialization are left-to-right.
8. A fieldwise init has no parameter places: a call builds each argument in
   its field, and what is left of the init takes only the receiver. That
   code, and the body of a fieldwise copy, is implementation machinery, not
   an extra HUC customization point.
9. Active/inactive state belongs to a storage place and must not add a hidden
   field to nominal `T`.
10. Automatic cleanup follows tracked root state on every normal exit and
    replacement. Programmer-managed extraction must respect that state;
    backend storage reclamation alone never performs HUC cleanup.
11. Relocation accepts writable whole root sources, pointer dereferences,
    fields, and elements, with distinct source-cleanup responsibilities.
    Distinct, non-overlapping source/destination storage is an unchecked
    precondition.
12. Raw-pointer copying leaves the source unchanged and never cleans up or
    extends the lifetime of a pointee.
13. `init_at` initializes its supplied slot without destroying an old
    value or creating an intermediate by-value parameter. It prepares
    nothing before its pointer is evaluated, except `old` operands.
    `drop_at` ends
    a live value with its full cleanup, without deallocating its storage.
    Neither operation changes an aliased root's tracked cleanup state.
14. Byte arrays provide aligned object storage without constructing payloads
    or adding runtime flags. Relocation or handover of an enclosing Advanced
    value transfers live relocatable payloads at their original offsets. A
    Basic aggregate carries only the bytes. The owning library
    controls payload cleanup through its length or tag. Layout queries are
    compile-time constants.
15. Preserve a direct constructor's address in its own destination. At call
    boundaries hand over fresh relocatable arguments and results without
    running user code. End a relocatable marked local at return, before other
    cleanup, even if it shared storage with the result. Reserve the result
    storage of a call returning a relocatable non-scalar; do not infer that
    reservation for a non-relocatable result or for a Basic assignment's LHS.
16. Mark the root of an Advanced assignment Inactive before its right side,
    and Active when the assignment ends. A use of the root in the right
    side, outside an `old` operand, is therefore rejected.
17. Basic `take` is a read with no source changes. Advanced `take` relocates
    its source straight into the actual result slot, and then constructs
    `T()` in the source slot. In an assignment the old destination is
    destroyed before the source place is evaluated. Do not allocate a
    second result, and do not branch on address equality. Source cleanup
    state is unchanged.
18. A `[norelocate]` value is never moved by lowered code. Direct results,
    including by-value arguments and conditional temporaries, keep their final
    slots across calls.
19. The `drop` statement updates tracked root state like a transfer, and
    emits the full cleanup at the statement. An assignment to `.[active]`
    sets the tracked state. Its only code is a store to the active flag,
    where that flag is kept at run time. The flag is kept there only where
    the local's state differs between paths and a cleanup depends on it. A
    Basic local never has one at run time.
20. A plain hierarchy has no hidden pointer, no table, and no dispatched
    call. Its base part is laid out, built, and cleaned up as a first field.
21. In a virtual hierarchy, building a value sets the hidden pointer of the
    structure being built, and assigning to a live base part keeps the hidden
    pointer of the object. Each `init` and each destruction step sets its own
    structure's table before its user code runs.
22. A call on an exact place is never dispatched. `drop_at` is dispatched
    only for a structure with a virtual `drop`.
23. `as<Base>(value)` on an Advanced value destroys the derived parts, the
    most derived first, then relocates the base part, and leaves the whole
    source inactive.
24. `[noinit]` emits no store and no `init` call. A `[noinit]` local starts
    Inactive. A `[noinit]` field or global gets no flag, and such a global
    gets no startup step.
25. A whole assignment to a local that is not known to be Active builds the
    value, and sets the hidden pointer of a virtual structure. For a Basic
    local whose state is MaybeActive it does so on every path.

The middle-end makes construction, copy, relocation, activation, deactivation
and cleanup explicit before lowering. Every memory operation must preserve
the complete HUC operation, including active state. The backend may rely
only on lifetime, access and initialization guarantees that follow from
HUC's rules or a separate proof. For example, reserving
[result storage](abi.md#53-storage-for-an-indirect-result) permits the
compiler to transfer its bytes without giving the program permission to
read an unwritten field.

## 17. Design references

HUC's rule is its own language design, but the terminology is informed by
WG21's relocation work:

- [P1144R6, “Object relocation in terms of move plus destroy”](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2022/p1144r6.html)
  analyzes relocation and representation-transfer optimizations.
- [P2786R13, “Trivial Relocatability For C++26”](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2025/p2786r13.html)
  is historical proposal background, not a feature to assume in C++26.
- [P3920R0, “Wording for NB comment resolution on trivial relocation”](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2025/p3920r0.html)
  records the November 2025 decision and wording to remove P2786's trivial
  relocation feature from C++26. HUC's comparison must not present it as an
  available standard C++ operation.
- [P2785R3, “Relocation in terms of a relocation constructor”](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2023/p2785r3.html)
  explores a user-defined relocation constructor—the customization point HUC0
  deliberately defers.

These papers do not define HUC semantics. In particular, HUC's bitwise
relocation rule, `mut` requirement, and
unchecked address-dependence contract are HUC decisions.
