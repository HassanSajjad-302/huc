# HUC0 programming guidelines

HUC0 tracks whole locals and by-value parameters. The programmer manages
lifetimes through pointers and inside fields and array elements. This
guide shows how to keep those values live until their last use under the
adopted rules. See the [specification](huc0-specification.md) and its
[undefined behavior summary](huc0-specification.md#10-undefined-behavior-summary).

Before a replacement or a call, ask three questions:

> What is destroyed? What still has to be read? Who owns it until that
> read is done?

Three words mark the outcome of an example:

- **Error:** the compiler must reject the code.
- **UB:** undefined behavior. The language does not say what happens, and
  no trap is promised.
- **Either answer:** a comparison that may be true or false. That is
  neither an error nor UB.

The examples are independent of each other. In them, `File`, `Text`,
`Table`, and `Buffer` are Advanced types that can be relocated.

## 1. The traps at a glance

| When you write | What to check | Section |
|---|---|---|
| `x = e;` for Advanced `x` | Save any inputs that must survive destruction of the old value | [2.1](#21-prefer-a-named-local-to-old) |
| `items[i] = copy items[j];` | If the indices can coincide, guard the assignment or finish the copy first | [2.2](#22-two-indices-may-select-the-same-element) |
| `old` | Check whether you saved a value, an address, or a borrowed view. The marked expression runs before the destination is selected | [2.3](#23-check-what-old-saves) |
| `init_at(p, e)` over a live value | After any `old` operands, the old lifetime ends without cleanup before the initializer runs | [2.4](#24-init_at-ends-the-old-value-before-it-builds) |
| A relocation or a container reallocation | Take a new pointer to the element in its new storage | [3.1](#31-take-a-new-pointer-after-a-relocation) |
| A fresh relocatable argument or result | Identify the first handover. Saved addresses into the source lose access there | [3.2](#32-a-call-hands-a-fresh-value-over) |
| `return name;` of a `[result]` local | A relocatable local ends at return. For a non-relocatable type, cleanup can still change the caller's object and must leave it live | [3.3](#33-a-later-locals-cleanup-runs-after-the-return) |
| A call returning a relocatable aggregate | Access the reserved storage only through the result while it is being built | [3.4](#34-the-destination-of-a-call-is-reserved) |
| `make_text().view()` | Keep the owner alive through the last read of the characters | [4](#4-a-view-does-not-keep-its-owner-alive) |
| `drop_at`, `x.[active]`, or field extraction | Determine which object will be there when cleanup runs | [5](#5-manual-lifetime) |
| `*dst = take *src;` | Check whether destroying the destination can invalidate the source | [5.4](#54-different-addresses-do-not-make-an-advanced-take-safe) |
| Raw storage or a whole-value transfer | Check size, alignment, and the lifetimes of the contained objects | [6](#6-copying-relocating-and-handing-over-a-whole-value) |
| Replacing a base part | Use assignment to preserve the derived object | [7](#7-a-base-pointer-is-not-the-whole-object) |
| A `goto`, a label or a `switch` in generated code | Check which bindings a jump ends and whether a hot cycle has two entries | [8](#8-jumps-and-switches) |
| Globals, end pointers, `[noalias]`, casts, or C callbacks | Check the order, pointer, and calling rules for that operation | [9](#9-other-boundaries) |

## 2. An assignment destroys the old value first

After the `old` operands run, an Advanced assignment selects the
destination, performs any cleanup due there, and builds the right side
in that slot. A whole tracked local that has already been moved out has
no old value to drop. For an untracked destination, ordinary assignment
requires a live value to destroy (HUC0 specification section 6.3).

| The destination | What happens when the right side reads the old value after cleanup |
|---|---|
| A whole local or by-value parameter read by name | **Error.** The tracked root is Inactive during initialization |
| A field, element, pointee, or global | **UB** at the read. A visible dependency should get [warn-read-after-drop](diagnostics.md#warn-read-after-drop) |

A finished part of a new value is already live. For example, suppose
`self.pair` is a mutable field of type `Item[2]` and `Item` is Advanced.
In `self.pair = [Item(8), Item(self.pair[0].tag)];`, the second
initializer reads the **new** first element. If its tag was set to 8, the
read gives 8.

For a live Basic destination, assignment selects the place, evaluates
the right side, and then stores the result. For example, swapping the
elements of a mutable `i32[2]` with `a = [a[1], a[0]];` is valid.

### 2.1 Prefer a named local to `old`

If the new value needs something from the old one, read it on the line
before. Save the smallest value that stands on its own. Here that is a
count, so the text need not be copied:

```huc
let count: usize = self.name.size();
self.name = Text(count);
```

- **In one statement this is UB.** `self.name = Text(self.name.size());`
  reads the size of a text that is destroyed already.
- **`(old e)` does the work of the local.** In
  `self.name = Text(old self.name.size());` the operand runs before the
  old value is destroyed (HUC0 specification section 5.1).
- **Use the local where a statement can stand.** The reader then sees the
  order. Use `old` where no statement can stand: in an entry of an
  `init`, in an update of a `for` loop, and in the initializer of a field
  or a global.
- **Do not split a statement blindly.** A temporary owner that the first
  statement creates ends at its semicolon. If the second statement needs
  that owner, give the owner a name, and not a pointer or a view into it
  (section 4).

### 2.2 Two indices may select the same element

For an array of `Text` values, `items[i] = copy items[j];` destroys
element `i` before it copies element `j`. With equal indices the copy
reads a destroyed text. This is UB even when the compiler cannot tell
whether the indices coincide ([warn-overlap](diagnostics.md#warn-overlap)).

If the assignment of an element to itself should do nothing, say so:

```huc
if (i != j) {
    items[i] = copy items[j];
}
```

If it should make a fresh copy also for equal indices, or if you cannot
tell whether two places overlap, build the copy first:

```huc
let mut replacement: Text = copy items[j];
items[i] = replacement;
```

With stable indices and storage, `items[i] = (old copy items[j]);`
does this in one statement. The entire copy finishes before the
destination is even selected. If selecting the destination has side
effects that must run first, save the slot explicitly.

```huc
let target: mut Text* = &items[next_index()];
*target = (old copy items[j]);
```

Here `next_index()` runs once before the copy. The copy must leave the
selected slot live and its address valid. A container operation that
can reallocate should save an index and obtain a fresh address after
the operation, provided that index still identifies the intended element.

- **The copy must own what it needs.** Here the new `Text` owns its
  characters. Saving `&items[j]` would not help: a pointer does not keep
  the element alive.
- **Different indices mean different elements of one array.** They say
  nothing about two pointers or two views that may overlap.
- **Different elements can still depend on each other.** Check that
  destroying the destination does not free something that the source
  only points at.

### 2.3 Check what `old` saves

Suppose `rebuild` takes a pointer to a table, reads it, and returns a new
table. For a mutable local `table`, the parentheses decide which object
it reads:

| Statement | What happens |
|---|---|
| `table = rebuild(&table);` | **Error.** The old table is destroyed before the right side runs, and `table` is Inactive where it is named |
| `table = rebuild(old &table);` | The address is taken first, and passing it is valid. **A read through it is UB:** the old table is gone, and the pointer does not come from the new result (section 3.4) |
| `table = rebuild(&(old table));` | Valid. The old table is moved into a hidden local first, and the pointer reaches it there |
| `table = (old rebuild(&table));` | Valid. The whole call runs while the old table is alive. Then the old table is destroyed |

- **Save the owner when the constructor needs its characters.** In
  `text = Text(old text.view());` the view is taken first, but the old
  text releases the characters before `init` reads them. For a mutable
  tracked local, `text = Text((old text).view());` moves the owner into
  a hidden local. It stays live through construction. This works when
  the new text copies the characters into independent storage.
- **Place the guard inside `old` if the whole test should run early.**
  `p != null && (old p->count != 0)` is an error
  ([err-guarded-old](diagnostics.md#err-guarded-old)). Write
  `p != null && p->count != 0` to read at the usual time, or
  `(old p != null && p->count != 0)` to run the test early. Both
  skip the read when `p` is null.

When only one branch should consume a value, put the assignment inside
that branch. In the following example, the false path leaves the
mutable Advanced local `source` live.

```huc
if (replace) {
    dst = wrap(old source);
} else {
    dst = make();
}
```

After this `if`, `source` is MaybeActive. Use it inside the `else`
or reinitialize it before using it after the branches meet.
`dst = replace ? wrap(old source) : make();` is an error because the
marker occurs in a value arm. Moving just the marker outside the
conditional would also move the test and selected call before cleanup.

**Choose when the test runs.** An `if` around an assignment tests
before destruction. To read the size early and test a flag changed by
the destructor, save only the size.

```huc
let n: usize = dst.size();
dst = Text(after_drop ? n : 0);
```

If `after_drop` starts false and the destructor sets it to true, this
builds `Text(n)`. Marking the whole conditional with `old` would select
zero instead.

**Moving a field out leaves its cleanup due.** Moving a whole tracked
local makes it Inactive. A field has no such flag, even when the same
field name appears on both sides. Here `grow` takes a relocatable
Advanced `Buffer` by value and returns a new one.

```huc
buffer = grow(old buffer);                     // a local: valid
self.buffer = grow(old self.buffer);           // a field: UB
init_at(&self.buffer, grow(old self.buffer));  // valid
self.buffer = grow(old take self.buffer);      // valid, if Buffer() exists
```

The second line should get [warn-old-move](diagnostics.md#warn-old-move).
It tries to destroy the empty field **before** calling `grow`.
Moving the call inside `old` changes the timing but leaves the
same problem. In `self.buffer = (old grow(self.buffer));`, the result
waits in a hidden local while assignment tries to destroy the empty
field.

Use `init_at` when the field is empty. Use `old take` when a default
value is suitable and can be destroyed immediately. If only one path
moves the field out, use `init_at` on that path and ordinary assignment
on the path that still owes cleanup. The same applies to an element,
a pointee, or a global. For example, in
`self.buffer = grow(old reuse ? self.buffer : make());` only the true
path empties the field. Preserve the early call of `make` on the other
path.

```huc
if (reuse) {
    init_at(&self.buffer, grow(old self.buffer));
} else {
    self.buffer = grow(old make());
}
```

For an element, select its slot once, before the move. Here
`next_index()` runs once and `grow` takes the old buffer by value.

```huc
let slot: mut Buffer* = &items[next_index()];
init_at(slot, grow(old *slot));
```

`init_at` installs the result without trying to drop the moved-out
buffer. The saved address must stay valid through installation. For
example, if `grow` reallocates the buffer containing the elements
through another pointer, `slot` can no longer be used to rebuild one.

### 2.4 `init_at` ends the old value before it builds

`init_at(p, e)` builds `e` in the slot `*p`. A value that is in the slot
ends first, and no cleanup runs for it
(HUC0 specification section 6.7.1).

- **The value must not read the slot.** `init_at(&item, Item(item.id))`
  reads `id` from an item that has ended. This is UB
  ([warn-init-at-read](diagnostics.md#warn-init-at-read)) for a Basic type
  too. Read the field first, in a local or with `old`:
  `init_at(&item, Item(old item.id))`.
- **Building over a live value is allowed.** Its cleanup is skipped.
  Release or transfer any resource that depended on that cleanup.
- **The tracked state stays the same.** Even with a written `&item`,
  `init_at` leaves automatic cleanup of `item` unchanged.

## 3. A value can move away from its pointers

After relocation, a pointer into an Advanced value still identifies the
old storage. At a call boundary, even reuse of the same physical address
can invalidate access through an earlier pointer. The two cases below
show when to obtain a fresh pointer (HUC0 specification sections 6.2
and 6.4).

### 3.1 Take a new pointer after a relocation

```huc
let mut first: File = File(fd);
let saved: File* = &first;
let second: File = first;
inspect(&second);  // reads the live File
inspect(saved);    // UB when inspect reads the old File
```

- **`saved` still points at the old place.** The same holds for a pointer
  to a field. [warn-inactive-access](diagnostics.md#warn-inactive-access)
  can flag a read of that empty slot.
- **Growth can move elements.** Reacquire element pointers after any
  operation that may have reallocated the backing storage.
- **Use `[norelocate]` for a registration that relies on a stable
  address.** Here the bus saves a pointer for future events and must
  outlive the listener.

```huc
struct [norelocate] Listener {
    let bus: mut Bus*;

    fn init(&mut self, bus: mut Bus*) : bus = bus {
        bus->subscribe(&self);
    }

    fn drop(&mut self) -> void {
        self.bus->unsubscribe(&self);
    }
}

fn attach(bus: mut Bus*) -> Listener {
    return Listener(bus);
}
```

In `let listener: Listener = attach(&bus);` the registered address is
`&listener`, because a non-relocatable value is built in its final place.
Without `[norelocate]`, the `return` of `attach` hands the listener over
(section 3.2), and a later call through the registered pointer is UB
(HUC0 specification section 6.13).

### 3.2 A call hands a fresh value over

A fresh value of a relocatable type that is passed by value, or returned,
is *handed over*. It may be built in one place and arrive in another. A
pointer into the value from before the handover must not be used to reach
it afterward, also when the address did not change. A value is fresh when
the argument or the `return` builds it: a constructor call, the result of
another call, a `copy`, a `take`, or an array literal. An existing value
is relocated or copied where it is bound, as in section 3.1.

| The value | When it is handed over |
|---|---|
| A by-value argument | When the call starts, after all arguments are bound |
| The result of a call | At the `return` |

Below, `Marker` is relocatable. Its `init` stores the address of its own
field through a pointer to `saved`. This should get
[warn-self-address](diagnostics.md#warn-self-address).
`touch_saved` stores 7 through that pointer, and `consume` takes the
marker by value.

```huc
let mut saved: mut i32* = null;
consume(Marker(&saved), touch_saved(&saved));       // valid: 7 arrives
consume(make_marker(&saved), touch_saved(&saved));  // UB in touch_saved
```

- **In the first line the marker is still the caller's** while
  `touch_saved` runs. It is handed over when `consume` starts. Inside
  `consume`, read the field through the parameter, and not through
  `saved`.
- **In the second line `make_marker` has handed the marker over** at its
  `return`. So the saved pointer is dead before `touch_saved` runs.
- **Comparing is allowed.** The saved address and the address on arrival
  may be equal or not: either answer. Equal addresses give no right to
  use the old pointer.
- **A pointer to a separate allocation is not affected.** A handover moves
  the marker, and not what a field of the marker points at.
- **A value that must keep its address** needs a non-relocatable type.

### 3.3 A later local's cleanup runs after the `return`

At `return name;` the result is bound first. The other locals are
destroyed after that. Suppose the `drop` of a later local stores 2
through a pointer to an integer field of the returned local. The field
held 1 at the `return`:

| The returned local | What the store means |
|---|---|
| No mark, Basic | Valid. The local still lives, and the caller has a copy that holds 1 |
| No mark, Advanced and relocatable | Valid. The caller gets 1. The store builds a number in the old storage of the local. A read of the old field there is UB |
| `[result]`, relocatable, Basic or Advanced | **UB at the store.** The `return` ended the local, also when no byte moved |
| `[result]`, non-relocatable | Valid. The local is the caller's object, so the caller gets 2. The cleanup must leave a live value there |

For a relocatable `[result]` local, finish the work before the `return`
([warn-result-cleanup](diagnostics.md#warn-result-cleanup),
HUC0 specification section 7.8). The
[ABI reference](abi.md#83-cleanup-after-return-binding) has this example as
code.

### 3.4 The destination of a call is reserved

A call returning a relocatable structure, union or array reserves
its destination. This includes imported C records. During the call,
use only the callee's `[result]` local, the value its `return`
builds or pointers derived from them to access the result.
Access through an independent alias is UB, even a read or an
`init_at` into apparently empty storage.

Below, `fill` writes a field of a `Table`. `shared` is a global `Table`,
and `len` is a writable integer field. `publish` saves the pointer that
it is given in a global, and `tick` stores a number through it:

```huc
fn build(outside: mut Table*) -> Table {
    let [result] mut table: Table = Table(8);
    fill(&table);           // valid: the pointer comes from the result
    fill(outside);          // UB when outside points at the destination
    return table;
}

fn build_shared() -> Table {
    let [result] mut table: Table = Table(8);
    fill(&shared);          // UB when the destination is `shared`
    return table;
}

fn build_published() -> Table {
    let [result] mut table: Table = Table(8);
    publish(&table.len);    // the pointer comes from the result
    tick();                 // valid: the store is in the result
    return table;           // from here on the saved pointer is dead
}

squares = build(old &squares);  // `outside` points at the destination
shared = build_shared();        // the destination is `shared` itself
```

- **Check the source of each pointer.** Passing `old &squares` should
  get [warn-result-alias](diagnostics.md#warn-result-alias).
  `outside` and `&shared` can hold the address of the destination.
  Neither comes from `table`.
- **Storing a pointer and loading it again changes nothing.** The
  published pointer comes from `table`, so `tick` may use it until the
  `return`.
- **Between the `return` and the end of the call nobody may use the
  result.** The cleanup of the function's other locals runs there
  (section 3.3).
- **After the call the caller can access the destination again.** Use
  an independent pointer to that destination or take a fresh pointer.
  A pointer that the function published from its relocatable result
  before handover may still be compared, but accessing the result
  through it is undefined.
- **`build` and `build_shared` are valid in other calls,** where the
  pointer does not reach the destination.
- **Only such a result reserves a place.** A scalar result reserves none.
  A Basic assignment `x = compute(&x);` evaluates its right side into a
  separate result, so `compute` may read `x`. A non-relocatable result is
  built in its final place, and other pointers may reach it once it is
  built.

## 4. A view does not keep its owner alive

A view is a value that points into another value. Nothing extends the
life of that owner (HUC0 specification section 6.5.1).

```huc
print(make_text().view());            // valid: print reads during the call
let view: View = make_text().view();  // this Text ends at the semicolon
print(view);                          // UB when print reads the characters
```

- **The temporary owner survives the outer call.** In the first line
  `print` reads the characters before the full expression ends.
- **Name the owner, and not the view.** Write
  `let text: Text = make_text();` and use `text.view()` while `text` is
  alive.
- **A by-value parameter can be destroyed inside the call.** Here
  `text` owns the characters. Its cleanup releases them before the
  caller can read them through the returned view:

```huc
fn first_word(text: Text) -> View {
    return text.view();  // the Text is destroyed when the call ends
}
```

If the result should borrow the caller's text, take a pointer and give
the caller responsibility for keeping the text and its buffer alive.

```huc
fn borrow_view(text: Text*) -> View {
    return text->view();
}

let owner: Text = make_text();
let word: View = borrow_view(&owner);
print(word);
```

Returning the address of a local or by-value parameter has the same
lifetime problem. In `fn address(n: i32) -> i32* { return &n; }` the
pointer designates the callee's copy of `n`.
[warn-return-local-address](diagnostics.md#warn-return-local-address)
can flag that escape even though it may miss what `text.view()` borrows.
Reading through the pointer in the caller is undefined. Return the
integer by value, or return a pointer
into storage whose owner will outlive its use
(HUC0 specification section 6.10).

## 5. Manual lifetime

`init_at`, `drop_at`, and a move through a pointer change what the slot
holds. The compiler still uses the local's tracked state to decide
whether cleanup is due. It needs a runtime flag only where control-flow
paths disagree and cleanup depends on the result
(HUC0 specification sections 6.7.3 and 7.7).

### 5.1 The active flag does not build or destroy an object

```huc
drop_at(&file);        // ends the File. The flag of `file` is still true
file.[active] = true;  // changes nothing: the flag builds no File
drop file;             // UB: the cleanup reaches an empty slot
```

- **Look for both locations.** In
  [warn-empty-cleanup](diagnostics.md#warn-empty-cleanup), `drop_at`
  empties the slot and the final `drop` tries to destroy it again.
- **To close a live mutable local early, write `drop file;`.** It
  destroys the value and marks the root Inactive. A scope that ends
  immediately after `drop_at(&file);` still has cleanup due for a
  tracked Active `file`, and that cleanup would destroy it a second time.
- **After `drop_at(&file)`,** build a new value with `init_at` before the
  cleanup comes, or cancel the cleanup with `file.[active] = false;`.
- **Ordinary assignment can itself be the second destruction.** In
  `drop_at(&file); file = File(fd);` the tracked state is still Active,
  so assignment tries to drop the empty slot. After `drop file;`,
  the same assignment initializes the Inactive root directly.
- **Account for every exit.** If a helper rebuilds the object on
  success but leaves the slot empty on failure, handle the failure
  before a `return`, `break`, or `continue` can run its cleanup.
- **Clearing the flag of a live object destroys nothing.** Its handle
  stays open. That can be a leak, and it is no UB.

### 5.2 Moving a value out leaves its cleanup in place

```huc
let extracted: File = packet.file;     // the field is now empty
init_at(&packet.file, File(next_fd));  // build it again before the cleanup
```

- **Without the second line, the cleanup of `packet` destroys an empty
  field.** That is UB.
  [warn-partial-cleanup](diagnostics.md#warn-partial-cleanup) can flag
  a possible missing part. A proven empty slot gets the more specific
  [warn-empty-cleanup](diagnostics.md#warn-empty-cleanup).
- **An assignment does not repair the field.** `packet.file = File(n);`
  destroys the empty field first.
- **`take` does both steps.** `let extracted: File = take packet.file;`
  moves the file out and builds `File()` in the field, if `File` has an
  `init` with no arguments.
- **The same holds through a pointer to a local.** If `steal(&file)`
  moves the file out through its pointer, the flag of `file` is still
  true, and the end of the scope destroys an empty slot. Build a new
  value there with `init_at`, or write `file.[active] = false;` after the
  call (HUC0 specification section 6.4).

### 5.3 Assign only to a slot that holds a value

An Advanced assignment through a pointer always tries to destroy the
old value first. Use `init_at` to build in an empty slot.

```huc
*slot = File(fd);         // UB when *slot holds no File
init_at(slot, File(fd));  // builds in an empty slot
```

- **Use `init_at` for raw storage, for a slot whose value was moved out,
  and for an Advanced `[noinit]` field or global** that was not built yet
  (HUC0 specification section 4.9.8).
- **A virtual structure needs `init_at` too.** Only construction sets its
  hidden pointer.
- **Storing each field does not build a structure.** Its `init` builds
  it. That holds for a Basic structure too.
- **A plain store can initialize a number or pointer.** The storage must
  be writable, suitably aligned, and large enough.

### 5.4 Different addresses do not make an Advanced `take` safe

`*dst = take *src;` destroys the old destination before it takes the
source. [warn-take-after-drop](diagnostics.md#warn-take-after-drop)
can flag `*dst = take *dst;` but two different pointer names can hide
the same dependency.

- **Equal or overlapping slots are UB.**
- **Separate slots can fail too.** If the destination owns the node that
  holds `*src`, its `drop` frees that node before the source is read. A
  test `dst != src` does not see that.

For an owning list, take the next link while its node is alive. The
`take` leaves a default link in the node, for the `drop` of the node:

```huc
let mut rest: Link = take head.node->next;
head = rest;
```

A plain move out of `next` would leave an empty field for that `drop`.
`head = (old take head.node->next);` does the same in one statement
(HUC0 specification section 6.6.1).

## 6. Copying, relocating, and handing over a whole value

### 6.1 Unwritten bytes can travel, and a missing object cannot

- **Unwritten numbers may travel.** A whole value may be copied,
  relocated, or handed over while some of its scalar data was never
  written. Reading such data as a number is UB.
- **A missing structure may not.** Suppose a field or an element of a HUC
  structure type was never built, or it was moved out and not built
  again. Then the copy, the relocation, or the handover of the enclosing
  value is UB itself. No later read is needed, and no byte has to move.
- **So build the missing part first**
  (HUC0 specification sections 4.9.8 and 6.2).

A [native union](huc0-specification.md#412-native-unions) may be
empty. Inactive members need no construction. A bare union
copy preserves a live Basic member and gives an empty destination
for a live Advanced member. In the `Value` example, pass the owner
to transfer its text. Copying the `data` field alone can leave a
tag claiming a text is present where there is none.

### 6.2 Inline bytes can hold an object that the type does not show

A byte array can be the storage of objects that the program builds in it
(HUC0 specification section 6.7.5).

- **Check the space after the chosen offset.** A `u8[4]` aligned to 8
  still has only four bytes. On a target where `u64` has size and
  alignment 8, a `u8[16]` aligned to 8 can hold one at offset 8.
  At offset 4 the bytes fit but the address is misaligned. At offset
  12 only four bytes remain. Casting the pointer changes neither fact.
  [warn-byte-slot](diagnostics.md#warn-byte-slot) applies to a typed
  load, store, `init_at`, or `drop_at` at a known bad offset.
- **A Basic copy copies bytes.** It builds no object in the copy.
- **A relocation or a handover of an Advanced owner takes the live
  objects along.** That is UB when one of them has a non-relocatable
  type. Make the owner `[norelocate]` too, or keep such an object in
  separate storage that does not move.

For a runtime byte offset, check the space remaining **before** taking
an element address. For example, suppose `offset` has type `usize`
and the target gives `u64` size and alignment 8.

```huc
let [align(8)] mut storage: u8[16];
let capacity: usize = size_of<u8[16]>();
if (offset <= capacity && size_of<u64>() <= capacity - offset &&
    offset % align_of<u64>() == 0) {
    let slot: mut u64* = ptr_as<mut u64*>(&storage[offset]);
    init_at(slot, 1u64);
    use_word(*slot);
}
```

The first comparison protects the subtraction from unsigned wraparound.
The second leaves room for the whole word, excluding the end pointer.
The last check works because the array itself has the required alignment.
Even an aligned slot with enough space needs a value before its first
read.

### 6.3 A fieldwise copy is a promise

`fn [fieldwise] copy(&self) -> T;` copies field by field, and it runs no
`init`. Beside a `drop`, it promises that both objects can be destroyed
(HUC0 specification section 6.6). Nothing checks the promise.

- **Do not declare it when the `drop` releases something that a field
  only names,** such as a file descriptor. Both objects would release it.
- **Do not declare it when a pointer field points into the object
  itself.** The copy would point into the source.
- **Such a type writes a `copy` with a body, or it has none.**

## 7. A base pointer is not the whole object

Below, `base` is a writable pointer to the base part of a live object of
a virtual derived structure (HUC0 specification section 4.10.7):

| Statement | What it does |
|---|---|
| `*base = Base(1);` | Replaces the base part. The object keeps its derived type |
| `init_at(base, Base(1));` | Builds an object that is exactly a `Base`. The derived object is no longer whole |

- **The `init_at` line itself is no UB.** A later method call on the old
  object as its derived type is. So are a use of it as a whole value and
  its automatic cleanup.
- **Use the assignment when the derived object must survive.** Calling
  `drop_at(base)` first is dangerous too. A virtual `drop` destroys
  the whole derived object. Without virtual destruction only the base
  part is destroyed (HUC0 specification section 4.10.10).
- **An array of derived objects is no array of bases.** A base pointer to
  its first element must not be indexed or stepped. Index the derived
  array first, and convert the address of the element
  (HUC0 specification section 4.10.6).
- **A cast down is not checked.** `ptr_as<mut Derived*>(base)` may be
  used only when the object is in fact a `Derived`.

## 8. Jumps and switches

When generating [`goto`](huc0-specification.md#732-labels-and-goto)
and [`switch`](huc0-specification.md#731-switch-statements), decide
which bindings must survive each jump and where a loop should begin.
The shape of the loop can affect the work done on each visit.

### 8.1 A jump ends the bindings it leaves

- **Give each label its own braced block in a large graph.** The locals
  of a block then end on every jump out of it.
- **Check the bindings in scope at the target.** Each must already be
  in scope at the jump. A jump can skip an entire nested block, locals
  included. It cannot skip a `let` whose binding is in scope at the
  target, even with `[noinit]`. Declare shared locals before the first
  label and use `[noinit]` if they will be built later.
- **Moving a declaration outward moves its cleanup too.** A lock can
  stay held or a file stay open until the end of the outer scope.
  Check what waits for its release.
- **A backward jump across a declaration ends the binding.** HUC
  destroys the value only if it is still active. A moved or dropped
  value has no cleanup left. When execution reaches the declaration
  again, a `[noinit]` local starts Inactive. Put the label after the
  declaration to keep the binding.
- **A moved value is gone on the back edge.** If the labeled statement
  moves an Advanced local away, the jump back makes that use an
  **Error**. Build the value again before the jump.

```huc
label retry:
let file: File = open(path);    // destroyed and built again on each jump
if (again()) { goto retry; }
```

**Name the loop you mean.** For a
[loop labeled `rows`](huc0-specification.md#733-labeled-loop-exits),
`continue rows;` from a nested loop skips the rest of the row and
runs the outer updates. `break rows;` finishes the search. A
`goto rows;` would start the outer loop again, including its
initializer. A named exit keeps its destination when another loop
is inserted around it.

**A loop with its test at the bottom.** HUC0 has no `do`/`while`. Put
the body in a nested block and the test after it. A `continue` of the
source loop becomes a jump to the test. The body's locals are cleaned
up before the test runs.

```huc
for (;;) {
    {
        let line: Text = read_line();
        if (skip(&line)) { goto test; }    // the source's `continue`
        process(&line);
    }                                      // `line` ends here
    label test: if (!more()) { break; }
}
```

### 8.2 Prefer one entry for a hot loop

A machine alternates between two actions. The caller chooses the first
one. Printed with jumps, the cycle has two entries.

```huc
fn run(start_right: bool) -> i32 {
    if (start_right) { goto right_side; }
    label left_side: if (!left()) { return 1; }
    label right_side: if (!right()) { return 2; }
    goto left_side;
}
```

A generator can print this graph in three ways. The counts below come
from **C models compiled with Clang 20.1.8**. No HUC0 compiler was
used, and the models contain no owner and no destructor. Each cell
counts the static instructions of a whole function on
x86-64 / AArch64 / RISC-V 64. It measures neither elapsed time nor
the instructions executed for a particular input.

| C function | What the generator prints | `-O0` | `-O2` |
|---|---|---|---|
| `jumps` | Two entry points with direct jumps | 24 / 27 / 29 | 15 / 13 / 13 |
| `state` | One loop with an explicit state variable | 29 / 31 / 32 | 19 / 18 / 19 |
| `duplicate` | Repeat one call site to get a structured loop | 26 / 31 / 33 | 15 / 13 / 13 |

At `-O2` the optimizer kept the state variable in `state`. The other
two forms have equal counts on all three targets. A generator can
trade duplicated source for fewer instructions. Direct jumps let it
express the graph once.

The exact counts depend on the types. With `_Bool` for `b` and for the
results of `left` and `right`, the `-O2` counts are **15 / 13 / 13**
for `jumps`, **18 / 17 / 19** for `state` and **19 / 13 / 13** for
`duplicate`. On x86-64 both copies of the call to `left` remain. A
generator cannot count on them being merged.

**Equal counts can hide different work.** Suppose `left` takes a
product that stays the same across calls, `k * k * k`. The form
`saved` is `jumps` with the product stored in a local before the first
test. `L` is the number of calls to `left` in one invocation.

| Form | Static instructions at `-O2` | Multiplies before the first branch | Multiplies per visit to `left` | Total multiplies |
|---|---|---|---|---|
| `jumps`, two entries | 19 / 17 / 18 | 0 | 2 | `2 * L` |
| `duplicate`, one loop entry | 19 / 17 / 18 | 2 | 0 | 2 |
| `saved`, two entries with an explicit local | 19 / 17 / 18 | 2 | 0 | 2 |

For ten calls to `left`, that is twenty multiplies against two. If
`right` stops the machine before any call to `left`, `jumps` executes
none. Unsigned operands gave the same counts and placement.

The two entries lead to different blocks, so the cycle has no single
first block. The optimizer's
[loop analysis](https://llvm.org/docs/LoopTerminology.html#loopinfo)
finds a loop only in `duplicate`. Passes that rely on it can miss the
chance to move unchanging work out of the other cycle. This is a
property of the graph. A `goto` back to a single loop header need not
have that effect.

- **Prefer a single entry for a hot loop** where the generator can
  arrange one.
- **In a two-entry cycle, compute an unchanging value once before the
  cycle,** as `saved` does. Do so only where the early computation is
  valid on a path that skips the action. Moving a signed product that
  can overflow, a load through a guarded pointer or a call with effects
  ahead of its guard can change behavior.

### 8.3 Use `switch` for coverage and single evaluation

| C function | What the generator prints | `-O0` | `-O2` |
|---|---|---|---|
| `cases` | Eight consecutive case values and a default | 42 / 67 / 49 | 17 / 31 / 19 |
| `chain` | Eight equality tests and the same default | 49 / 66 / 68 | 17 / 31 / 19 |

At `-O0` the compiler's intermediate code (LLVM IR) had one multiway
branch, a `switch`, in `cases` and eight tests in `chain`. At `-O2`
both functions had one `switch` in the IR. Clang lowered both to a
jump table on x86-64 and RISC-V 64 and to a tree of comparisons on
AArch64. On each target the optimized instruction counts were equal.

- **Print a `switch` to get the coverage check and one evaluation of
  the selector.** With a chain of tests, save the selector in a local
  to evaluate it once. The chain supplies no coverage check.
- **Do not count on a jump table.** The backend chooses how to
  dispatch. Even full coverage does not promise a table, or the absence
  of a range test in the machine code.
- **Leave out `else` when each enum value needs explicit handling.**
  Adding a distinct value then gives a missing-case error. An alias
  such as `Kind::word` is already covered by `case Kind::name`.
- **Check an incoming integer before `enum_as`.** An `else` arm cannot
  catch a value that is no member of the enum. Producing that value
  was already UB (HUC0 specification section 5.5).

### 8.4 Reproducing the counts

Save the first model as `model.c`. The helper bodies must be in another
translation unit, so that the compiler cannot replace the calls with
their results.

```c
extern int left(void), right(void);

int jumps(int b) {
    if (b) goto right_side;
left_side:
    if (!left()) return 1;
right_side:
    if (!right()) return 2;
    goto left_side;
}

int state(int b) {
    for (;;) {
        if (b) {
            if (!right()) return 2;
        } else {
            if (!left()) return 1;
        }
        b = !b;
    }
}

int duplicate(int b) {
    if (!b && !left()) return 1;
    while (right()) {
        if (!left()) return 1;
    }
    return 2;
}

extern int f0(void), f1(void), f2(void), f3(void);
extern int f4(void), f5(void), f6(void), f7(void);

int cases(unsigned x) {
    switch (x) {
    case 0: return f0();
    case 1: return f1();
    case 2: return f2();
    case 3: return f3();
    case 4: return f4();
    case 5: return f5();
    case 6: return f6();
    case 7: return f7();
    default: return -1;
    }
}

int chain(unsigned x) {
    if (x == 0) return f0();
    if (x == 1) return f1();
    if (x == 2) return f2();
    if (x == 3) return f3();
    if (x == 4) return f4();
    if (x == 5) return f5();
    if (x == 6) return f6();
    if (x == 7) return f7();
    return -1;
}
```

Use the [target flags](abi-comparison.md#131-compilers-and-flags) and
the [counting convention](abi-comparison.md#32-counting-instructions).
For example, compile the x86-64 model with Clang 20.1.8.

```sh
clang-20 --target=x86_64-linux-gnu -std=c17 -O2 -S model.c \
    -fno-asynchronous-unwind-tables -fno-stack-protector -o model.s
```

Repeat at `-O0` and for `--target=aarch64-linux-gnu` and
`--target=riscv64-linux-gnu -march=rv64gc`. Count instruction lines from
each function label to its `.Lfunc_end`. Exclude comments, directives,
labels, data and jump tables. Count a pseudo-instruction as printed.
To compare dispatch, add `-emit-llvm` and change the output to
`model.ll`. Compare the `switch` and conditional branches in the IR
with the comparisons and indirect jumps in `model.s`.

For the second table, compile this file in the same way at `-O2`. Use
values of `k` for which both signed products fit in `long`.

```c
extern int left(long), right(void);

int jumps(int b, long k) {
    if (b) goto right_side;
left_side:
    if (!left(k * k * k)) return 1;
right_side:
    if (!right()) return 2;
    goto left_side;
}

int duplicate(int b, long k) {
    if (!b && !left(k * k * k)) return 1;
    while (right()) {
        if (!left(k * k * k)) return 1;
    }
    return 2;
}
```

For `saved`, copy `jumps`, insert `long cube = k * k * k;` before the
first `if` and call `left(cube)`. In the assembly, find both multiplies
relative to the branch back to the left action. A static count alone
misses the difference. To see the loop analysis, add `-emit-llvm` to
write `cycle.ll` and run this command.

```sh
opt-20 -passes='print<loops>' -disable-output cycle.ll
```

**Checking behavior.** Record which of `left` and `right` ran, and make
a chosen call return zero. With both starting sides and stops 1
through 64, the three forms of the first model gave the same trace and
result. With `k` from −9 through 9 as well, the three forms of the
second model agreed on all 2,432 traces, results and arguments to
`left`. `cases` and `chain` agreed for inputs 0 through 255 and for
the largest `unsigned`. These runs used x86-64 at `-O0` and `-O2`.

## 9. Other boundaries

- **Globals are built in order.** An initializer that names a later
  global is an error. A read of a later global through a function
  compiles, and it is UB. That holds also when the later value is a
  constant that is in the program's data already. Globals are destroyed
  in the reverse order. So the `drop` of a global must not use a global
  that was declared later. [warn-global-order](diagnostics.md#warn-global-order)
  can show a chain of direct calls. Put what others depend on first
  (HUC0 specification section 2.2.2).
- **Keep an address distinct from a load.** In the
  [global table](huc0-specification.md#223-constant-initializers),
  `&table[3].value` is a symbol plus a field and element offset.
  `&row->value` reads a stored pointer, even if `row` is fixed.
  Only the first form can initialize a global in a library without
  `main`. A self-link such as `&ring[which()]` needs startup for the
  call. The array supplies storage, so the call must compute the index
  without reading the array being initialized.
- **Use `&a[N]` for the end of an array of `N` elements.** It gives
  the same pointer as `&a[0] + N`. Forming `&a[N].field`, reading
  `a[N]`, or storing there still needs an element and is UB. For a
  matrix, `&grid[row][cols]` can end a valid row. `&grid[rows][0]`
  already indexes a missing row (HUC0 specification section 4.7.4).
- **`[noalias]` binds readers too.** A helper may read through a pointer
  derived from the annotated parameter. If memory accessed through that
  parameter is modified during the call, a read through an independent
  pointer is UB, even through a read-only pointer. Two readers of memory
  nobody modifies are allowed. Indirect calls carry the same promise
  (HUC0 specification section 4.9.7).
- **A function value may be called through another type only where the
  two types differ in pointers alone.** The number of parameters and the
  calling convention must match. Each parameter and the result must have
  the same type in both, or a raw pointer type in both. So a pointer
  parameter cannot be called as an integer of pointer size: the cast
  compiles, and the call is UB. The pointer that is passed must still
  point at what the function expects
  (HUC0 specification section 4.11.12).
- **That rule is for calls that HUC0 code makes.** A callback that C
  calls must have exactly the signature that C expects. Cast the context
  pointer inside the callback. If C keeps that pointer, the context must
  stay alive, and at the same address, until the last call
  ([C integration](c-integration.md#63-callbacks-and-function-pointers)).
- **A cast adds no permission.** Writing a fixed place through a pointer
  that a cast made writable is UB. For a typed read, the pointer must be
  compatible with the object it accesses. A base pointer can reach a
  live base part. The specification also permits byte access through
  `u8*` and `c8*` (HUC0 specification sections 5.3 and 5.5).
- **Use [`bit_as`](huc0-specification.md#551-reinterpreting-bits-with-bit_as)
  to inspect a numeric representation.** For `x: f32`,
  `bit_as<u32>(x) >> 31` gives its sign bit, even for negative zero.
  Reading `*ptr_as<u32*>(&x)` through the incompatible pointer is UB.
  When converting an array of bytes, write every byte first and check
  the target byte order against the wire format.
- **Use [`offset_of`](huc0-specification.md#674-target-layout-queries)
  for a field's position.** Knowing the byte offset of a packed field
  gives no alignment guarantee. Access an under-aligned field by name.
- **C code must leave the usual way.** A `longjmp` across a HUC0 frame is
  UB. So is a return from a C function that C declares as not returning
  (HUC0 specification section 9).

## 10. What a compiler can tell you

- **Required error.** Reading a directly named root whose tracked state
  is Inactive or MaybeActive is a compile-time error. In an Advanced
  assignment this includes reading the destination local by name
  after cleanup. A raw pointer can end a lifetime without updating that
  state (HUC0 specification section 6.12).
- **Warnings by default.** The [ten checks](diagnostics.md#default-warnings)
  include a move before cleanup, an escaping address, a later global,
  and an access that does not fit its byte slot. Each entry gives the
  message, a triggering example and a repair. A warning can point to
  valid code. For example, passing the address of a result slot is legal
  if the callee never accesses the result through it.
- **Read the notes.** For
  [warn-empty-cleanup](diagnostics.md#warn-empty-cleanup), look for
  the earlier move or destruction and the path to cleanup.
  A single change at the point of extraction may fix several exits.
- **Aliases can hide a dependency.** A compiler that flags
  `self.name = Text(self.name.size());` can still miss the same read
  through a pointer saved earlier. Check what the pointer reaches at
  the time of the read.
- **Maybe a report at run time.** A checking mode may report a use of a
  dead pointer, an invalid handover, and an access to a reserved
  destination, on the path that runs. A clean run says nothing about
  another path.
