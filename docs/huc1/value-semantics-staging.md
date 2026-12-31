# Value Semantics in Generic Libraries

The runtime rules are in the [HUC0 value-semantics guide](../huc0/value-semantics.md).
This companion preserves the generic examples. Container APIs here are
illustrative library designs, not additional language features. `Point`,
`HeapText`, and `File` refer to the types in that guide.

## 1. Containers and element value semantics

The [bundled library draft](../../lib/std.huc1) supplies `Vector`.
Its element operations follow the same Basic and Advanced rules as
other code. A vector can hold `std::String` values in either kind
of body. Keep generated fragments in compiler bindings. A block,
a name or a fragment cannot be a container element.

The code in this section is HUC1-facing library source: `Vector<T>` is a
generic family request. Before HUC0 checking, staging replaces every request
with the name of a concrete type. HUC0 itself never parses `Vector<T>`.

```huc
module examples.vector_values;

import std as collections;

// Point and HeapText refer to the types in the runtime value-semantics guide.

fn point_values() -> void {
    let mut points: collections::Vector<Point> =
        collections::Vector<Point>();
    let point: Point = Point(3, 4);

    points.push(point); // Point is Basic: copies into the vector
    points.push(copy point); // equivalent, but redundant for Basic Point
}

fn text_values() -> void {
    let mut texts: collections::Vector<HeapText> =
        collections::Vector<HeapText>();
    let mut text: HeapText = HeapText("first");

    texts.push(text); // destructive relocation; text becomes inactive
    text = HeapText("second");
    texts.push(copy text); // copy, then relocate the copy into the vector
}

```

A reallocation of `Vector<T>`:

- copies elements when `T` is Basic;
- uses fixed destructive relocation when `T` is relocatable and Advanced;
- cannot hold `[norelocate]` elements, because growth relocates them; a
  library can reject them early with `is_relocatable<T>()`;
- never calls a `copy` method merely to relocate elements;
- excludes the empty source slots from cleanup;
- drops each remaining live Advanced element once;
- may invalidate raw pointers into its storage without a diagnostic.

The container is responsible for its backing storage and initialized element
range. It must ensure that old slots whose values were transferred receive
no element cleanup. Extraction through a writable pointer provides the
transfer itself. For example, with the runtime guide's `File` type:

```huc
// Preconditions: storage holds *length live Files, *length > 0,
// and length points to separate writable container bookkeeping.
// The container, not automatic element cleanup, manages these slots.
fn pop_file(storage: mut File*, length: mut usize*) -> File {
    let last: usize = *length - 1;
    let [result] mut file: File = *(storage + last);
    *length = last; // exclude the empty slot from later element cleanup
    return file; // hand over ownership; the old element is not cleaned up
}
```

The mark ends this relocatable local at return. It does not promise that
the element was extracted directly into the caller's storage
(HUC0 specification section 7.8).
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

Relocation into a different empty slot can be written
`init_at(destination, *source)` through writable pointers. For an
Advanced element the old slot then needs no destruction; container bookkeeping
must exclude it from later cleanup. Deallocating backing storage is a separate
library operation. Direct `storage[index]` extraction has the same effect.
There is still no user-defined relocation hook. `take storage[index]` instead
leaves a live default replacement for an Advanced element; it is not the same
as removing a slot from the container's live range.

An Advanced `take` moves its value straight into its destination, at run time
and in compiler execution alike (HUC0 specification section 6.6.1). In
`*dst = take *src`, the old destination is destroyed first, so the two slots
must not overlap. When the compiler executes such a `take` with overlapping
slots, it reports the undefined behavior as a compile-time error
(HUC1 specification section 4.1). The printer keeps a runtime `take` in its
original result position, and adds no temporary and no alias check.

`Vector<T>` owns an allocation, but its fields are only a pointer and counts.
Its written `drop` stops the shallow copy that HUC1 would add
(HUC1 specification section 5.15.2). So the library only writes an
element-wise `copy` for copyable elements, and omits it with `if1`
otherwise. No attribute is needed:

```huc
struct Vector<T: auto> {
    let mut data: mut T*;
    let mut length: usize;
    let mut capacity: usize;

    // init, reserve, push, and drop as usual

    if1 (is_copyable<T>()) {
        fn copy(&self) -> Vector<T> {
            let [result] mut vector: Vector<T> = Vector<T>();
            vector.reserve(self.length);
            while (vector.length < self.length) {
                vector.push(copy *(self.data + vector.length));
            }
            return vector; // hands the copy's allocation to the caller
        }
    }

    fn resize(&mut self, count: usize) -> void {
        if1 (is_default_initializable<T>()) {
            self.reserve(count);
            while (self.length < count) {
                let mut fresh: T; // default initialization
                self.push(fresh);
            }
            while (self.length > count) {
                self.length -= 1;
                drop_at(self.data + self.length);
            }
        } else {
            @meta::error("resize requires a default-initializable element");
        }
    }
}
```

`Vector<File>` is valid. The default-initialization query needs a complete
element type, so it runs only when preparing `resize`. A call fails for
an element without a default. The copyability query may run earlier.
`is_copyable<Vector<File>>()` is false, because the structure has a written
`drop` and no `copy`.

A generic structure whose `drop` is correct for a field-by-field copy
declares a fieldwise copy (HUC1 specification section 5.15.3). The
declaration is an error when a field cannot be copied, so it stands under
an `if1`, as a written `copy` does:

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

`Logged<i32>` can be copied. `Logged<File>` cannot, because its field
cannot be copied. Neither is an error. Without the `if1`, `Logged<File>`
would be one. Rust gets the same
effect from `impl<T: Clone> Clone for Vec<T>`. C++ declares the copy
constructor of `std::vector<T>` for every `T`, so
`std::is_copy_constructible_v<std::vector<std::unique_ptr<int>>>` is true and
the error appears only when a copy is instantiated.

Comparable C++20 calls are:

```cpp
std::vector<Point> points;
const Point point{3, 4};
points.push_back(point); // copy

std::vector<HeapText> texts;
HeapText text("first");
texts.push_back(std::move(text)); // move must be requested at the C++ call

text = HeapText("second");
texts.push_back(text); // C++ copy; HUC spells this `copy text`
```

This is the same container-level value model as C++ RAII, with two policy
changes: HUC makes expensive logical copying explicit and makes relocation of
an Advanced type automatic and non-overridable.

A `Node` can contain a `Vector<Node>`. The vector holds a pointer and
counts. Only copyability and relocatability have early answers. The
end-of-file queue gives `reserve` and `resize` the completed element
type. Declare `[nocopy]` on `Node` and its forwards if the early
copyability answer would otherwise be wrong. See the worked
[recursive-container examples](../huc1/declarations-and-preparation.md#5-recursive-containers).

For a native union with a live Advanced member, the Basic copy made
during growth leaves the destination empty. Discarding the old storage
can then leak the payload. Use a tagged owner with a `drop` that releases
the live member and a valid `copy` if duplication is needed.

**Elements in a hierarchy.** A `Vector<T>` may hold a `[base]` structure by
value. Its elements are exactly `T`, so it moves them correctly.

- A derived value goes in as `as<Base>(value)`. Only its base part is kept.
- To hold whole objects of different derived structures, hold pointers.
- The vector pays for dispatched destruction only when `T` is a `[base]`
  structure with a virtual `drop`.
- A generic helper that moves a value out through a `mut T*` and builds it
  back with `init_at` must not be given base pointers to derived
  objects (HUC1 specification section 5.11).

## 2. Ending a local early

A generic function may use `drop value;` for any mutable owned `T`.
An Advanced value is destroyed and becomes Inactive. A Basic value
stays live. The same distinction applies to `drop_at`, which always
evaluates its pointer once and never changes automatic cleanup state.

```huc
fn dispose<T: auto>(mut value: T) -> void {
    drop value;
}
```

During compiler execution the `drop` statement and an assignment to
`.[active]` also apply to function-local `let1 mut` with scoped cleanup, not
module-level `let1` or captures. Setting the flag to false does
not relax allocation leak checks.
