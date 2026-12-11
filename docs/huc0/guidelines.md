# HUC0 programming guidelines

When reading a replacement or a call, ask: **What gets destroyed? What
still has to be read? Who owns it until that read finishes?** HUC0 tracks
the state of named locals, but not ownership through arbitrary pointers.
The practices below make those lifetimes visible. They are advice, not
additional language rules.

The examples below are independent. `File`, `Text`, and `Table` are
relocatable Advanced owners. **Error** means the compiler must reject the
code. **UB** means the language does not define that execution; a trap is
not required. A comparison for which the language permits *either* answer
is neither an error nor UB. See the [specification's UB summary](huc0-specification.md#10-undefined-behavior-summary)
for the broader list.

## Prefer a named local to `old`

If a replacement needs something from the old value, give it a name on the
line before the assignment. Save the smallest value that can stand on its
own. Here that is a count, so there is no need to copy the whole text:

```huc
let count: usize = text.size();
text = Text(count);
```

Use `(old expr)` sparingly. It helps in an expression such as a field
initializer where there is no place for a local declaration. In an
ordinary statement, a local makes the order of the read and the cleanup
explicit. Don't split an expression mechanically: a temporary owner
created in the first statement dies at its semicolon. If the second
statement needs that owner, name the owner, not a pointer or view into it.

### When two indices might select the same element

For an array of Advanced `Text` values, `items[i] = copy items[j];`
destroys element `i` **before** copying element `j`. If the indices are
equal, the copy reads a destroyed object. If assigning an element to
itself should do nothing, say so:

```huc
if (i != j) {
    items[i] = copy items[j];
}
```

If the operation should make a fresh copy even when the indices are equal,
or you cannot tell whether two accesses overlap, prepare the copy first:

```huc
let mut replacement: Text = copy items[j];
items[i] = replacement;
```

Here `Text` owns its copied characters. The local is independent of the
element about to be destroyed; saving `&items[j]` instead would not help.
Different indices establish distinct elements **of the same array**, not
of two possibly overlapping views. Even with distinct elements, check
that destroying the destination cannot invalidate data the source borrows.
Ordinary Basic assignment does not drop first: copying an `i32` array
element onto itself needs no guard or local.

### When reading `old`, check exactly what it saves

Suppose `rebuild` borrows a table, reads it, and returns a new one.
For a mutable local `table`, the parentheses change which object it reads:

| Statement | What happens |
|---|---|
| `table = rebuild(&table);` | **Error.** Advanced assignment destroys the old value before the RHS; the tracked local is Inactive when named. |
| `table = rebuild(old &table);` | Passing the address is legal. **Reading through it is UB:** the old table is gone, and the pointer is independent of the new result. |
| `table = rebuild(&(old table));` | Valid. Move the old table into a temporary first. The pointer reaches that live temporary for the call. |
| `table = (old rebuild(&table));` | Valid. Finish the call while the original table is live, then replace it. |

The same distinction applies to a field read:
`init_at(&item, Item(item.id))` ends the old lifetime **before** reading
`id`. Save `item.id` in a local before calling `init_at`; the expression
form `init_at(&item, Item(old item.id))` also saves the scalar first.
Building over a live object with `init_at` is allowed; it skips the old
cleanup. Saving a *view* before cleanup does not save the bytes it borrows.

**A guard outside `old` does not guard its operand.** In
`p != null && (old p->count != 0)`, the field read runs before the null
test. If `p` is null, that read is UB. Remove `old` if early evaluation
isn't needed, or move the guard inside: `(old p != null && p->count != 0)`.
See [evaluation order](huc0-specification.md#51-left-to-right-evaluation)
and [Advanced assignment](huc0-specification.md#63-destroy-first-advanced-assignment).

## Take a new pointer after relocation

```huc
let mut first: File = File(fd);
let saved: File* = &first;
let second: File = first;
inspect(&second);  // reads the live File
inspect(saved);    // UB when inspect reads the old File
```

`saved` still points to the original slot after the transfer. The same
applies to a pointer into a field. If a container grows by relocating its
elements, take a new pointer to the element after growth.

If an object registers its own address, its type needs a stable address.
Here the bus keeps the listener's address to deliver events. The bus must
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

In `let listener: Listener = attach(&bus);`, the registered address is
`&listener`. Without `[norelocate]`, the factory's return would hand over
the listener. A later callback through the registered pointer would then
be undefined. See [non-relocatable types](huc0-specification.md#613-non-relocatable-types).

## A named view does not keep a temporary owner alive

```huc
print(make_text().view());            // valid: print only reads during the call
let view: View = make_text().view();  // this Text dies at the semicolon
print(view);                          // UB when print reads freed characters
```

Here `view()` borrows the receiver, and the returned `Text` owns the
characters. Naming the **view** does not extend the owner's lifetime.
Name the **owner** instead: `let text: Text = make_text();` then borrow
`text.view()` while `text` is live and its buffer is still valid.
See [temporary values](huc0-specification.md#651-temporary-values).

## Handover: a factory return can invalidate a pointer one call earlier

Suppose `Marker` is relocatable. Its initializer writes the address of its
own field into `saved`; `touch_saved` writes 7 to that field through the
saved pointer. `consume` takes the marker by value.

```huc
let mut saved: mut i32* = null;
consume(Marker(&saved), touch_saved(&saved));       // valid: consume receives 7
consume(make_marker(&saved), touch_saved(&saved));  // UB in touch_saved
```

With `Marker(&saved)`, the field is still live in the fresh argument when
`touch_saved` writes it. Handover happens **at entry to `consume`**, after
both arguments have been bound. Inside `consume`, read the field through
the parameter, not through the pointer in `saved`. With `make_marker(&saved)`,
the first handover happens **at the factory's return**, before the write.

Comparing the saved address with the address on arrival is legal; they
may compare equal. Equality does not authorize access through the old
pointer. A pointer *stored in* the marker that points to a separate live
allocation is different: handing over the marker does not move that
allocation. If the marker itself must keep its address across calls, make
its type non-relocatable. See [direct results and handover](huc0-specification.md#62-destructive-relocation-initialization).

### A later local's destructor runs after the result has been bound

Suppose a later local's destructor stores `2` through a pointer saved
from the returned local's writable integer field. The field held `1` at
`return name;`.

| Returned local | What the write means |
|---|---|
| Unmarked Basic | Valid: the local still lives during cleanup. The caller gets the copy containing `1`. |
| Unmarked relocatable Advanced | Valid. The caller gets `1`. The store initializes a scalar in the old local's storage. Reading the old field there would be UB. |
| Marked `[result]`, relocatable (Basic or Advanced) | **UB at the write.** The return ended the local, even if no bytes moved. Write before returning instead. |
| Marked `[result]`, non-relocatable | Valid: the local is the caller's object. The caller gets `2`; cleanup must leave a live result. |

See the [worked example in the ABI guide](abi.md#7-what-a-program-can-observe).

### Same address, different permission to access a result

Inside a factory returning a relocatable `Table`, `fill(&table)` may
update its live `[result]` local before return. But if the caller passed
`outside` pointing to the destination that will receive that table, even
*reading* a field through `outside` is UB during the call. So is
`init_at(outside, ...)`: apparently empty storage can still be reserved.
Storing a pointer and loading it again does not change which path it came
from. Between return and the end of the factory's cleanup, neither path
may access the result. **After the call finishes**, the caller may use its
destination pointer to access the new table.

Two more cases show what counts as a path. Here `shared` is a global
`Table`, and `len` is a writable integer field. `publish` saves the pointer
that it is given in a global, and `tick` stores a number through it:

```huc
fn build_shared() -> Table {
    let [result] mut table: Table = Table(8);
    fill(&shared);          // UB in the call below: not derived from table
    return table;
}

fn build_published() -> Table {
    let [result] mut table: Table = Table(8);
    publish(&table.len);    // the pointer is derived from the result
    tick();                 // valid: the store is in the result
    return table;           // from here on the saved pointer is stale
}

shared = build_shared();    // the destination is `shared` itself
```

- **`&shared` is made inside the factory, but from the name of the
  global.** It does not come from `table`, so it is an independent path.
  `build_shared` is valid in a call that assigns to another table.
- **The published pointer comes from `table`.** So `tick` may use it until
  the `return`. After the call, take a new pointer to the table in the
  caller. The saved one must not be used, even if the address is the same.

The reservation is for a **relocatable non-scalar result**, not every left
side of an assignment. With Basic `x`, `x = compute(&x);` evaluates the
RHS into a separate result: `compute` may read the live `x`. A scalar
result reserves no caller storage. See [result storage](huc0-specification.md#62-destructive-relocation-initialization).

## Manual lifetime: the active flag does not build or destroy an object

```huc
drop_at(&file);          // ends the File; the mutable local still tracks Active
file.[active] = true;    // valid flag assignment; still no File
drop file;               // UB here: cleanup reaches an empty slot
```

To close an ordinary live local early, just use `drop file;`: it destroys
the value **and** updates tracking. After manual destruction, use
`init_at` to rebuild before cleanup, or set `file.[active] = false;` to
cancel cleanup. Conversely, clearing the flag on a live object does not
close its handle; failure to release it can be a leak without being UB.
See [the active flag](huc0-specification.md#77-the-active-flag-of-a-local).

### Moving out a field leaves the enclosing cleanup in place

```huc
let extracted: File = packet.file;    // writable Advanced field; now empty
init_at(&packet.file, File(next_fd));  // restore it before packet's cleanup
```

Omit the second line and cleanup of `packet` will try to destroy the
missing field. Ordinary Advanced assignment to `packet.file` would also
try to destroy it first. If a default replacement is appropriate and
`File()` exists, `let extracted: File = take packet.file;` leaves a live
field in one step. See [relocation](huc0-specification.md#64-bitwise-relocation-of-advanced-values).

### Distinct addresses do not make an Advanced `take` safe

`*dst = take *src;` destroys the old destination before taking the source.
Equal or overlapping slots are invalid. **Even disjoint slots can fail:**
if the destination owns the node containing `*src`, its destructor frees
the node before the read. Checking `dst != src` misses that case.

For an owning list, take the next link *while its node is live*, leaving a
default link there for the node's destructor:

```huc
let mut rest: Link = take head.node->next;
head = rest;
```

Merely moving out `next` would leave a hole for cleanup. This is why
`take`, rather than just an extra local, matters here. See
[taking a value](huc0-specification.md#661-taking-a-value-while-keeping-its-source-live).

## Unwritten bytes can travel; a missing object cannot

A whole-value copy or handover may carry a partly written array of scalar
bytes. Reading an unwritten element *as a scalar* is UB. In contrast, if a
HUC structure field or structure element was never built, or was moved out
and not rebuilt, **the handover itself is UB**. No later field read or
physical movement is needed. Build the missing object before handing over
its owner. See [skipping initialization](huc0-specification.md#498-skipping-initialization).

Inline byte storage has the opposite trap: it may hold a live object that
the owner's type does not name. Handing over an Advanced owner with a live
non-relocatable payload in its inline bytes is UB. Keep the owner
non-relocatable too, or put the payload in separate stable storage. Copying
a Basic byte array copies bytes; it does not construct payload objects in
the copy. See [byte storage](huc0-specification.md#675-byte-arrays-as-object-storage).

## A base pointer is not a whole derived object

Through a writable pointer to the base part of a live virtual derived
object, `*base = Base(...);` updates the base and preserves derived
dispatch. `init_at(base, Base(...));` constructs an actual base instead.
Construction is not the UB: it is the *later* derived method call,
whole-object use, or automatic destruction as the original derived type.
Use assignment if the derived object is supposed to survive.

Likewise, a pointer to the first base part in an array of derived objects
is not a pointer into an array of bases. Index the **derived array** first,
then convert the element's address. See [slicing](huc0-specification.md#4107-slicing)
and [converting pointers](huc0-specification.md#4106-converting-pointers).

## Four other boundaries worth checking

- **Global startup and shutdown.** Reading a later global from an earlier
  global's initializer is UB, even indirectly and even when the later value
  is a literal already present in the binary. Destruction runs in reverse:
  a destructor must not use an already-destroyed dependency. Put the
  dependency first. See [globals](huc0-specification.md#222-globals).
- **One-past pointers.** For an array of length `N`, `&a[0] + N` forms
  a valid end pointer. `&a[N]` tries to index a nonexistent element;
  taking its address is not a workaround. Do not dereference the end
  pointer. See [indexing and addresses](huc0-specification.md#474-indexing-and-addresses).
- **Read-only aliases.** If a function writes a byte through a `[noalias]`
  parameter, reading that byte through an independent pointer during the
  call is UB, even if that pointer is read-only. Two readers of memory
  nobody modifies are allowed. Indirect calls preserve the promise.
  See [parameter attributes](huc0-specification.md#497-function-and-parameter-attributes).
- **Function-pointer casts.** `ptr_as` does not adapt a pointer parameter
  to a pointer-sized integer: the cast can succeed but calling through
  that signature is UB. For a call through a cast plain HUC function value,
  the arity and calling convention must match. Corresponding parameter and
  result types must be identical or both raw pointers; the pointee must
  still support the access. Do not apply that exception
  to C callbacks. Match C's signature and cast the context pointer inside
  the callback; if C retains it, keep the context live and at the same
  address through the last call. See [indirect calls](huc0-specification.md#41112-a-call-through-another-type)
  and [C callbacks](c-integration.md#63-callbacks-and-function-pointers).
