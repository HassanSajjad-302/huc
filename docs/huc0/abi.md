# HUC0 ABI

An application binary interface (ABI) describes how compiled code lays
out values, passes arguments, and returns results. HUC0 specifies the
observable lifetime of each value. The compiler chooses a private
calling convention for calls between HUC functions. Calls to C and
`callconv(c)` functions use the target's C convention. GPU entry points
use the target's kernel convention.

The HUC0 measurements below use **C models of the planned lowering**.
The other columns come from compiling C, C++, and Rust probes.
[Section 6.4](#64-assignment-order-in-t1-and-t4) isolates assignment
order with a standalone example. [Section 9](#9-how-the-numbers-were-measured)
gives the measurement method.

## 1. Summary

The callee owns its by-value parameters. A four-byte file handle with
a `drop` can travel in a register. A non-relocatable object of the same
size keeps its construction address and travels by address. Returning a
relocatable value can invalidate pointers into it even when no bytes
move. These distinctions matter both for the code a compiler can emit
and for the pointers a program can use after a call.
[HUC0 value transfer](huc0-specification.md#62-destructive-relocation-initialization)

## 2. What belongs to the ABI

| Part | What HUC0 has | Where it is fixed |
|---|---|---|
| Sizes, alignment, and field offsets | Fields in declaration order, with the alignment and padding of the target. `align`, `pack`, and `bits` change them | HUC0 specification sections 4.6, 4.9.5, and 4.9.6 |
| A base part | Laid out as a first field, at offset 0 | HUC0 specification section 4.10.3 |
| A virtual structure | One hidden pointer at offset 0, and one read-only table for each structure | HUC0 specification section 4.10.3, and section 13.8 of the [compiler architecture](../compiler-architecture.md) |
| A function value | A plain one is a code address. A `fn [virtual]` value occupies 32 bits. The native plan encodes the byte offset plus one, reserving zero for null | HUC0 specification section 4.11.10 and [compiler architecture section 13.9](../compiler-architecture.md#139-function-values) |
| A call between HUC0 functions | Section 3 of this document | Partly by the language, partly by the compiler plan |
| A call to C, and a `callconv(c)` function | The C convention of the target, as Clang classifies it | [C integration](c-integration.md), sections 5.1 and 6.2 |
| A GPU entry point | A function marked `callconv(gpu_kernel)` has the kernel convention of its GPU target. HUC0 code cannot call it directly | HUC0 specification section 4.9.7 |
| Symbol names | Not fixed. Only `main` and a function that is exported to C need a name outside the program | Section 13.5 of the compiler architecture |
| Exceptions | None. No HUC0 function is left by unwinding | HUC0 specification section 11 |

## 3. How a value crosses a call

### 3.1 What the language fixes

- A direct constructor sees its immediate destination. A non-relocatable
  object also keeps that place across calls.
- Fresh relocatable arguments (including owned receivers) are handed to
  their parameters at call entry, after all arguments have been bound.
  Relocatable results are handed over at each return, before other cleanup.
  Earlier pointers into the handed-over value must not access it afterward.
- A relocatable local marked `[result]` ends at handover without destruction.
  A marked non-relocatable local occupies the caller's place. Other cleanups
  may change the result, and the caller must receive a live object.
  Returning an unmarked local follows the ordinary copy or relocation rules.
- A call returning a relocatable non-scalar reserves its result storage.
  Before return, the callee may access live parts through the result or
  pointers derived from it. During the remaining cleanup nobody may
  access the result. Basic assignment evaluates its right side in a
  separate result while the left side stays live. A scalar result
  reserves no caller storage.

For a relocatable Advanced `Table`, the position of `old` decides what
the factory may read. Suppose `rebuild` reads the table it receives by
pointer and returns an independent replacement.

| Assignment to a mutable local | What the factory receives | Where the call returns its result |
|---|---|---|
| `table = rebuild(old &table);` | A pointer to the destination. Reading through it during the call is undefined | The reserved destination `table` |
| `table = rebuild(&(old table));` | A pointer to the live owner moved into a hidden local | The vacated destination `table` |
| `table = (old rebuild(&table));` | A pointer to the original live table | A separate replacement, later relocated into `table` |

See HUC0 specification sections 6.2 and 7.8, and the
[handover examples](guidelines.md#32-a-call-hands-a-fresh-value-over) in
the programming guidelines.

### 3.2 The private native convention

| Value | By-value argument | Result |
|---|---|---|
| Scalar | Scalar value | Scalar value |
| Non-relocatable | Address of the parameter's final place | Final destination address; independent aliases may reach the live object |
| Relocatable, register-eligible aggregate | Registers | Registers |
| Other relocatable aggregates | Address of storage now owned by the callee | Reserved result address |

Use the target C convention's register eligibility for a plain record of
the same layout. Apply it also to arrays and to C structures and unions
between HUC functions. Basic and relocatable Advanced types are classified
alike. The packing of registers is private and must preserve unwritten
scalar data without evaluating it. There is no portable two-word cutoff:
natural alignment, field classes and target all matter (section 5).

### 3.3 An example

A `File` holding a single `i32` can return its handle in a register. Its
destructor is not called at handover; the caller owns the returned file.
A non-relocatable structure of exactly the same size travels by address.

These are the two functions of row H1. The appendix has the structure
`File`:

```huc
fn open(path: c8*) -> File {
    return File(c::sys_open(path));
}

fn peek(path: c8*) -> i32 {
    let f: File = open(path);
    return c::sys_read(f.fd);
}
```

The same two functions in C, with the convention written out:

```c
int open(const char *path) {
    return sys_open(path);              /* the one field, in a register */
}

int peek(const char *path) {
    File f = { open(path) };            /* `f` needs no memory */
    int value = sys_read(f.fd);         /* the return value is bound first */
    if (f.fd >= 0) sys_close(f.fd);     /* then `f` is ended, once */
    return value;
}
```

With `[norelocate]` on `File`, `peek` passes the address of `f` and
`open` builds the file there.

```c
void open(File *result, const char *path) {
    result->fd = sys_open(path);        /* built in the `f` of the caller */
}
```

For the original **relocatable** `File`, passing an existing mutable
local to `finish(file)` relocates its value into the by-value parameter.
The parameter now owns the handle. The caller can initialize the Inactive
local again with `file = open(path);`. A pointer saved to its storage can
be used to construct a new object there. The compiler may reuse that storage
for the parameter only if the program cannot observe the difference
(HUC0 specification sections 6.2 and 6.4).

### 3.4 A local that the function returns

For a marked relocatable local the compiler may build directly into a
register result, into the result address, or in its own storage first.
For a scalar whose address is taken, for example, it may need an addressable
local and then load the result. Source-level lifetime at return is the same.
For an indirect relocatable aggregate result, the backend may mark the
hidden pointer **parameter** `noalias`. A helper may receive a pointer
derived from the result, even via a global, so an additional guarantee
against capture requires its own proof. A non-relocatable result permits
independent aliases to reach the live object. The compiler needs a
separate reason to promise exclusive access there.
[LLVM parameter attributes](https://llvm.org/docs/LangRef.html#parameter-attributes)

## 4. The rules beside C, C++, and Rust

The register and cleanup rows describe the naturally aligned integer records
and owners measured on the three Linux targets in section 5.1. Other
layouts and targets have their own classifications.

| Question | HUC0 | C | C++ | Rust |
|---|---|---|---|---|
| Who fixes the convention | The compiler. It is private | The platform | The platform, with the Itanium C++ ABI on these targets | The compiler. It is private, and it may change with each release |
| One or two naturally aligned integer words, plain record | Registers for the tested relocatable layouts | In registers | In registers | In registers |
| The same layouts with cleanup | Same classification if relocatable. Non-relocatable values travel by address | — | The ordinary owners use an address. Clang's `trivial_abi` owners use registers | In registers |
| A three-word integer structure as an argument | The address of a parameter place that the caller filled | The caller copies it to the stack, or to a place whose address it passes | As C. With cleanup: the address of a temporary | The address of a place |
| Who ends a by-value argument | The called function | — | The caller, after the call. With `trivial_abi`: the called function | The called function |
| Transfer of an existing owner into a parameter | Destructive relocation. The source slot becomes inactive | A struct copy leaves the source intact | These owners have move constructors. The source remains an object and its destructor runs later | A move deinitializes the source place |
| Indirect aggregate result in the probes | Relocatable results reserve the destination. A non-relocatable result permits independent access once live | Clang emits a `noalias` result pointer | Clang emits a `noalias` result pointer | rustc emits a `noalias` result pointer |
| Address of a fresh result across calls | Guaranteed for non-relocatable values | — | Same-type prvalues initialize the result directly. Eligible trivial types permit extra transport temporaries | No address guarantee |
| A returned local is built in the caller's place | Promised for a non-relocatable local marked `[result]` | Up to the compiler | Allowed, never required | Not promised |
| `x = make();` for the owning types in the probes | Destroy the old value, then receive the factory result in `x` | — | The factory builds a temporary. The move assignment operator chooses when to release the old resource | Evaluate the replacement, drop the old value, then move in the replacement |
| Unwinding | None | None | Exceptions | A panic unwinds, or it ends the program |

- **Clang's `trivial_abi`** permits eligible classes to use the underlying
  C calling convention. For these owners the callee destroys the
  by-value parameter. The attribute can also permit omission of a copy
  constructor call. [Clang attribute reference](https://clang.llvm.org/docs/AttributeReference.html#trivial-abi)
- A HUC0 owner need not opt in to register transport. Its relocatability and
  layout, not whether it has a destructor, decide the native classification.

## 5. The conventions, measured

### 5.1 How a structure travels

Each probe takes or returns a single record. The tables classify its
LLVM signature. Register eligibility describes these isolated probes.
A longer signature can exhaust the available argument registers.

- **R:** in registers.
- **S:** the caller copies the bytes to the stack.
- **A:** the caller passes an address.
- **A\*:** a hidden result pointer marked `noalias` in the probe, or
  eligible for that attribute in the HUC plan.

For example, Clang lowers the plain three-`i64` parameter on x86-64 to a
`byval` pointer to a stack copy (**S**). On AArch64 and RISC-V 64 it
passes an ordinary address (**A**). The result on all three uses a
`noalias` pointer with `sret` (**A\***). The two attributes express
different facts. `sret` identifies result storage and `noalias` describes
access through the pointer. [LLVM parameter attributes](https://llvm.org/docs/LangRef.html#parameter-attributes)

Each cell is x86-64 / AArch64 / RISC-V 64. The HUC0 column applies the
planned convention in section 3 to relocatable examples.

As a by-value parameter:

| A structure of | HUC0 | C, and C++ with no destructor | C++ with a destructor | C++ with `trivial_abi` | Rust with no `Drop` | Rust with `Drop` |
|---|---|---|---|---|---|---|
| 4 bytes: one `i32` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 8 bytes: one `i64` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 16 bytes: two `i64` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 24 bytes: three `i64` | A / A / A | S / A / A | A / A / A | S / A / A | A / A / A | A / A / A |
| 64 bytes: eight `i64` | A / A / A | S / A / A | — | — | A / A / A | — |
| 32 bytes: four `f64` | A / R / A | S / R / A | — | — | A / A / A | — |

As a result:

| A structure of | HUC0 | C, and C++ with no destructor | C++ with a destructor | C++ with `trivial_abi` | Rust with no `Drop` | Rust with `Drop` |
|---|---|---|---|---|---|---|
| 4 bytes: one `i32` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 8 bytes: one `i64` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 16 bytes: two `i64` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 24 bytes: three `i64` | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* |
| 64 bytes: eight `i64` | A* / A* / A* | A* / A* / A* | — | — | A* / A* / A* | — |
| 32 bytes: four `f64` | A* / R / A* | A* / R / A* | — | — | A* / A* / A* | — |

- A non-relocatable HUC0 type instead uses an address on all these targets,
  and its result does not have the independent-alias restriction.
- In these C++ probes, adding a user-provided destructor makes even the
  four-byte record indirect. For the tested owners, Clang's `trivial_abi`
  restores the plain record classification. The Rust probes have the same
  classification with and without `Drop`.
- The naturally aligned integer records up to two words travel in registers
  on all three targets. For the four-`f64` record, AArch64's C convention
  uses floating-point registers, and the measured Rust convention uses an
  address. These results illustrate the layout rule in section 3.2.

### 5.2 Another target

For C, as a parameter and as a result:

| Target | 8 bytes | 16 bytes | 24 bytes |
|---|---|---|---|
| Windows x64 | R and R | A and A* | A and A* |

The two-`i64` record travels in registers on the three targets of
section 5.1 and through an address on Windows x64.

### 5.3 Who ends a by-value argument

The table counts **static call sites** for `int_free` in H4 and
`buffer_free` in T2. A conditional call site counts once whether or
not a given execution reaches it.

| A by-value argument | Calls of its cleanup | HUC0 | C++ | C++ with `trivial_abi` | Rust |
|---|---|---|---|---|---|
| A fresh `Box` (row H4) | In the caller | 0 | 1 | 0 | 0 |
| A fresh `Box` (row H4) | In the called function | 1 | 0 | 1 | 1 |
| An existing `Text` (row T2) | In the caller | 0 | 2 | — | 0 |
| An existing `Text` (row T2) | In the called function | 1 | 0 | — | 1 |

- In H4, ordinary C++ puts the cleanup in the caller. The other
  three probes put it in the callee.
- In T2, the C++ caller destroys the by-value parameter and the local
  it moved from. The move constructor clears the local's data pointer.
  If it stays null, the second destructor skips `buffer_free`. Two
  sites in the assembly can therefore release just one buffer. HUC0
  and Rust move out of the local and leave one cleanup in the callee.

## 6. What a call costs

Read each triple as **x86-64 / AArch64 / RISC-V 64**. A cell counts
static assembly instructions in the functions named for the row in the
appendix. It includes both sides of branches and excludes external
callees. R3 counts one loop body. The [measurement method](#94-what-is-counted)
defines the counting boundary.

### 6.1 Small values

`File` holds one `i32`, and its cleanup closes the file. `Box` holds one
pointer, and its cleanup frees it. `Pair` holds two `i64` and has no
cleanup.

| Row | Operation | HUC0 | C++ | C++ with `trivial_abi` | Rust |
|---|---|---|---|---|---|
| H1 | A function returns a `File`. The caller reads it and ends it | 14 / 16 / 17 | 24 / 25 / 29 | 14 / 16 / 26 | 14 / 16 / 24 |
| H2 | `h->file = open(path);` | 17 / 15 / 18 | 27 / 29 / 31 | 13 / 17 / 26 | 17 / 16 / 24 |
| H3 | The result of `open` goes to a function that takes it over | 17 / 20 / 22 | 27 / 27 / 31 | 17 / 20 / 33 | 17 / 20 / 28 |
| H4 | A `Box` is passed by value | 7 / 10 / 11 | 17 / 18 / 19 | 7 / 10 / 11 | 7 / 10 / 11 |
| H5 | A function builds a `File` in a named local and returns it. The caller reads it and ends it | 21 / 25 / 27 | 26 / 25 / 30 | 21 / 25 / 30 | 21 / 25 / 29 |
| P1 | A `Pair` is passed by value | 3 / 3 / 3 | 3 / 3 / 3 | — | 3 / 3 / 3 |
| P2 | A `Pair` is returned, and the caller adds its fields | 8 / 8 / 9 | 8 / 8 / 9 | — | 8 / 8 / 9 |

H1, H3, and H5 match both Rust and Clang's `trivial_abi` on x86-64 and
AArch64. The lower counts for these rows come entirely from RISC-V 64.
There the HUC0 model returns the `File` field as a scalar `i32`, the same
type as `sys_open` returns, so `open` is a single tail jump. Changing just
the C model's return type to a one-field record makes Clang emit eight
instructions, including two shifts to clear the upper 32 bits. The
`trivial_abi` factory also takes eight instructions and the Rust factory
takes six. All three return the handle in a register. H4, whose field is
a pointer, has identical counts for HUC0, `trivial_abi`, and Rust on
every target.

H2 also measures assignment order. On x86-64 the `trivial_abi` version
opens the new file first and can tail-call `sys_close` on the old handle.
The HUC0 model keeps the path and the destination across the old handle's
cleanup, then opens the new file. The complete row takes 13 instructions
for `trivial_abi` and 17 each for HUC0 and Rust.

### 6.2 A value of three words

`Text` owns a buffer. Its pointer, length, and capacity occupy 24 bytes
on these targets. Ordinary C++, Rust, and the HUC0 model pass this
owner by address.

| Row | Operation | HUC0 | C++ | Rust |
|---|---|---|---|---|
| T1 | `*x = make();` | 10 / 12 / 13 | 21 / 22 / 23 | 16 / 18 / 19 |
| T2 | An existing local goes to a function that reads it and ends it | 27 / 30 / 32 | 30 / 32 / 33 | 27 / 30 / 32 |
| T3 | A fresh value goes to a function that reads it and ends it | 21 / 24 / 24 | 19 / 22 / 21 | 21 / 24 / 24 |
| T4 | A fresh value goes to a function that keeps it, with `h->text = t;` | 33 / 31 / 35 | 29 / 29 / 30 | 33 / 31 / 35 |
| T5 | A structure with an owning field is built | 13 / 18 / 16 | 18 / 22 / 23 | 16 / 17 / 16 |
| T6 | A function builds a local in two steps and returns it | 6 / 9 / 10 | 8 / 11 / 11 | 18 / 17 / 18 |

| Row | Form | x86-64 | AArch64 | RISC-V 64 |
|---|---|---|---|---|
| T5 | HUC0 | 13 | 18 | 16 |
| T5 | C++, with a constructor | 18 | 22 | 23 |
| T5 | C++, as an aggregate | 13 | 18 | 16 |
| T5 | Rust | 16 | 17 | 16 |

| Row | Form | x86-64 | AArch64 | RISC-V 64 |
|---|---|---|---|---|
| T6 | HUC0, with `[result]` | 6 | 9 | 10 |
| T6 | HUC0, no mark | 17 | 17 | 18 |
| T6 | C++ | 8 | 11 | 11 |
| T6 | Rust | 18 | 17 | 18 |

- **T1.** The HUC0 model drops the old text and passes the destination
  directly to the factory. The C++ and Rust probes first receive a
  temporary. Section 6.4 isolates the effect of that order.
- **T2 and T3.** The callee consumes its argument in HUC0 and Rust.
  With an existing local, C++ also accounts for the moved-from local
  (section 5.3). With a fresh argument the C++ callee can simply load
  the length and return. The caller runs the destructor.
- **T4.** The argument already exists when `keep` begins. HUC0 and
  Rust release the old buffer before installing the new text. Ownership
  of the new buffer passes to the field. This C++ move assignment
  installs the new text first, so the release can be a tail call.
- **T5.** A fieldwise init constructs the text in its field. The C++
  aggregate matches that count. The constructor taking text by value
  adds a move.
- **T6.** The marked model builds directly in result storage. The
  unmarked model and the measured Rust code transfer the three words
  from local storage. The heap characters stay in their allocation.

### 6.3 The place of a result

In R1–R5 the unmarked model builds the local separately. The marked model
uses reserved result storage for each relocatable aggregate, Basic or Advanced.
The last column uses the same plain records and explicit helper calls
compiled as C and as C++. R2 calls `table_drop` followed by `table_init`
on failure. A C++ class with its own move assignment can give different
results.

| Row | Operation | HUC0, no mark | HUC0, with `[result]` | C and C++ |
|---|---|---|---|---|
| R1 | Two calls fill a value of 24 bytes | 17 / 17 / 18 | 6 / 9 / 10 | 8 / 11 / 11 |
| R2 | An early exit builds another value | 30 / 27 / 30 | 24 / 21 / 26 | 22 / 22 / 22 |
| R3 | One round of a loop that changes fields and calls a function | 7 / 8 / 8 | 7 / 8 / 8 | 7 / 7 / 7 |
| R4 | 16 numbers are computed from an input, 64 bytes | 14 / 9 / 49 | 14 / 9 / 49 | 15 / 9 / 49 |
| R5 | 4096 bytes are filled by a function in another file | 15 / 15 / 18 | 1 / 1 / 1 | 6 / 3 / 6 |

R2 also changes the source on the failure path. The unmarked function
returns a fresh `Table(0)` and then cleans up its local. The marked
function first destroys the failed table and builds `Table(0)` in
its place. This row measures both placement and cleanup order.

In R5 the marked model avoids a 4096-byte copy. In R3 and R4, ruling out
independent accesses lets the compiler keep fields in registers or vectorize.
For R3 on the three targets, the model with no result attributes takes
11 / 13 / 14 instructions, with `noalias` alone 10 / 10 / 11, and with
`noalias` plus the valid result attributes 7 / 8 / 8.

A separate probe returns a `[result]` local of type `i64` in a register.
A guard holds the local's address. Handover at `return` ends the local
before the guard runs its cleanup, so the compiler may delay the load.
The whole function takes 15 / 13 / 14 instructions when it loads the
result before cleanup and 12 / 12 / 11 when it loads afterward.

### 6.4 Assignment order in T1 and T4

**T1 prepares a fresh value.** The following assignments use the same
HUC calling convention. Assume `x` is a fixed pointer to a live,
writable `Text`. The factory makes an independent owner and leaves the
destination storage valid.

| HUC0 statement | Where the factory writes | Instructions on x86-64 / AArch64 / RISC-V 64 |
|---|---|---|
| `*x = make();` | The vacated destination, after cleanup | 10 / 12 / 13 |
| `*x = (old make());` | A separate result, before cleanup | 16 / 18 / 19 |

The first wrapper can end in a tail call. The second needs the new
descriptor to survive cleanup, then copies its 24 bytes into the slot.
Both buffers can be live at once. If the old and new buffers each own
8 MiB independently, their peak live payload is 8 MiB in the first
order and 16 MiB in the second. This counts requested payload bytes,
excluding allocator overhead. The extra transfer copies the descriptor
only. With a 4096-byte inline owner, the corresponding out-of-line
factory probe instead emits a 4096-byte copy on all three targets.

To reproduce T1, compile this C translation unit to assembly with the
target and flags in section 9.2. Count `direct` and `prepared`
separately. Both external functions stay opaque.

```c
typedef struct { char *data; unsigned long len, cap; } Text;
void make_text(Text *result);
void buffer_free(char *data);

static inline void drop_text(Text *t) {
    if (t->data) buffer_free(t->data);
}

void direct(Text *dst) {
    drop_text(dst);
    make_text(dst);
}

void prepared(Text *dst) {
    Text next;
    make_text(&next);
    drop_text(dst);
    *dst = next;
}
```

When the new value needs just one number from the old one, saving
that number before assignment can avoid keeping two owners alive.
When a copy might read the destination itself, the entire copy needs
to finish first. [Examples for potentially equal indices](guidelines.md#22-two-indices-may-select-the-same-element)

**T4 receives an existing parameter.** The new text is already in
`keep` when it executes `h->text = t;`. On AArch64, the HUC model
emits 16 instructions for `store` and 15 for `keep`. Ordinary C++
takes 19 and 10 respectively. Its move assignment releases the old
buffer last, so the callee can finish with a tail call.

HUC can also install the new text before releasing the old buffer.

```huc
fn keep_late(h: mut Holder*, mut t: Text) -> void {
    let previous: Text = h->text;
    init_at(&h->text, t);
}                               // previous releases its buffer here
```

With the same caller and parameter convention, the combined count
changes from **33 / 31 / 35** to **24 / 25 / 26**. The extraction
empties the field, so ordinary assignment on the next line would try
to destroy an empty slot. `init_at` fills it directly. This version
requires a valid move of the old text and a new text independent of the
old buffer. The old text's destructor runs on `previous` after the field
holds the replacement. A destructor that observes its own address or
inspects the holder can distinguish the two programs.

## 7. What a program can observe

In `make_record`, the field `n` is a writable `i32` initialized to 1.
`Stamp` saves the pointer it receives. Its `drop` runs after return binding
and executes `*self.slot = 2;`. What value of `n` does the caller receive?

```huc
fn make_record() -> Record {
    let [result] mut record: Record = Record(1);
    let stamp: Stamp = Stamp(&record.n);
    return record;
}
```

The answer depends on the type of `Record` and whether the declaration
includes `[result]` (HUC0 specification section 7.8).

| The returned local | The caller receives |
|---|---|
| `[result]`, non-relocatable | 2. The cleanup changes the caller's live object |
| `[result]`, relocatable (Basic or Advanced) | Undefined: the store uses a pointer to the ended local |
| No mark, Basic | 1. The value is copied before cleanup |
| No mark, relocatable Advanced | 1. The return relocates the record. The guard stores 2 in the vacated local storage |
| No mark, non-relocatable | Compile-time error. Returning the named local would require relocation |

After an ordinary relocation, `stamp` still holds a writable pointer to
storage for an `i32`. Its store initializes a new scalar there. The old
`Record` stays inactive, and the caller's record holds 1. If the guard used
`*self.slot += 1;`, the read of the ended scalar would be undefined.
For a marked relocatable local, even the plain store through the saved
pointer is undefined after handover (HUC0 specification sections 4.9.8,
6.2, and 6.12).

The C++ version returns a named local. Named return value optimization
(NRVO) permits construction of that local directly in the result
object. On x86-64 the probe records the returned number. For class
types it also checks whether the local's address matched the caller's
address. The label “the caller's object” denotes a match. The
“no elision” runs use `-O2 -fno-elide-constructors`.
[C++ copy elision](https://eel.is/c++draft/class.copy.elision)

| Type of the local | Clang `-O0` | Clang `-O2` | Clang, no elision | GCC `-O0` | GCC `-O2` | GCC, no elision |
|---|---|---|---|---|---|---|
| `int` | 1 | 1 | 1 | 1 | 1 | 1 |
| `Small` | 2 | 2 | 1 | 1 | 1 | 1 |
| `Pair` | 2 | 2 | 1 | 1 | 1 | 1 |
| `Large` | 2, the caller's object | 2, the caller's object | 1 | 2, the caller's object | 2, the caller's object | 1 |
| `Owner` | 2, the caller's object | 2, the caller's object | 1 | 2, the caller's object | 2, the caller's object | 1 |

- **`Small` has 4 bytes and `Pair` has 16:** both return in registers.
  `Large` has 64 bytes, and `Owner` has a destructor.
- For `Small` and `Pair`, Clang returns 2 without an address match.
  Returning 2 therefore does not establish that the caller and callee
  observed the same address. C++ permits transport temporaries for
  eligible trivial types. [C++ temporary objects](https://eel.is/c++draft/class.temporary)
- For this program, changing `-O0` to `-O2` gives identical results
  within each compiler. Disabling optional elision changes several rows.

## 8. Where HUC0 stands

- **Level:** the same count on each target.
- **Ahead:** fewer or equal instructions on each target, and fewer on at
  least one.
- **Behind:** the reverse.
- **Mixed:** ahead on one target, and behind on another.

Row T5 uses the constructor-based C++ comparison. T6 uses the marked
HUC0 model. A dash means that this comparison did not include that
variant. The ratings apply to the instruction counts of the specified
functions. A change in model, source idiom, or target can change a rating.

| Row | Against C++ | Against C++ with `trivial_abi` | Against Rust |
|---|---|---|---|
| H1 | Ahead | Ahead | Ahead |
| H2 | Ahead | Mixed | Ahead |
| H3 | Ahead | Ahead | Ahead |
| H4 | Ahead | Level | Level |
| H5 | Ahead | Ahead | Ahead |
| P1 | Level | — | Level |
| P2 | Level | — | Level |
| T1 | Ahead | — | Ahead |
| T2 | Ahead | — | Level |
| T3 | Behind | — | Level |
| T4 | Behind | — | Level |
| T5 | Ahead | — | Mixed |
| T6 | Ahead | — | Ahead |

For these models H1–H5 are ahead of plain C++ and P1–P2 are level.
In H1, H3, and H5, the “Ahead” rating against both Rust and `trivial_abi`
comes from the RISC-V 64 model's scalar convention. On x86-64 and AArch64
those rows tie. For the three-word `Text`, HUC0 and Rust tie in T2–T4,
and plain C++ has fewer instructions in T3 and T4.

HUC0 does not promise "runtime performance better than equivalent
optimized C or C++" (HUC0 specification section 1.2). This document
shows where a rule of the language decides the cost.

## 9. How the numbers were measured

### 9.1 Compilers

| Tool | Version | Used for |
|---|---|---|
| Clang | 24.0.0git, local build at `fcc02241c15c` | C, C++, and the HUC0 models, on x86-64 |
| Clang | 20.1.8 | The same, on AArch64 and RISC-V 64 |
| rustc | 1.97.0, with LLVM 22.1.6 | Rust |
| GCC | 15.2.0 | The second C++ compiler of section 7 |

The newer Clang build has the x86 back end only, so the other two
targets use Clang 20.1.8.

### 9.2 Targets and flags

| Target | Clang | rustc |
|---|---|---|
| x86-64 | `--target=x86_64-linux-gnu` | `x86_64-unknown-linux-gnu` |
| AArch64 | `--target=aarch64-linux-gnu` | `aarch64-unknown-linux-gnu` |
| RISC-V 64 | `--target=riscv64-linux-gnu -march=rv64gc` | `riscv64gc-unknown-linux-gnu` |

- **C and the HUC0 models:**
  `-O2 -fno-asynchronous-unwind-tables -fno-stack-protector`.
- **C++ cost probes** add `-std=c++20 -fno-exceptions -fno-rtti`.
  Section 7 uses a separate C++20 program at the settings in its table.
- **Rust:** edition 2021, with `-C opt-level=2 -C panic=abort`,
  `-C codegen-units=1`, and `-C force-unwind-tables=no`. A panic ends
  the program, so no code for unwinding is counted.
- **Frame pointers** use each compiler's target defaults.

### 9.3 The models

- **HUC0 functions are modeled in C.** Small handles travel as scalar
  values. For an indirect result the model takes an ordinary first
  pointer argument and returns `void`. In the marked R1–R5 runs the
  driver adds `noalias`, `nonnull`, `writable`, `dead_on_unwind`,
  `dereferenceable(size)`, and `align` to that argument in LLVM IR
  before optimization. Size and alignment come from the modeled record.
  Section 6.3 also compares subsets of these attributes in R3.
- **A scalar is passed as a C scalar.**
- **A relocation is a copy of the structure.** The source gets no
  cleanup.
- **Resource cleanup** in the handle and text probes uses an inline
  test followed by an external call when the resource is present.
  The table probes R1 and R2 use external helpers.
- **The measured callers and callees** are compiled in separate files
  or Rust crates. Operations such as `sys_open`, `sys_close`,
  `buffer_free`, and construction of `Text` are external declarations.
  Only the instructions calling them count.
- **The C++ owners** use inline move constructors and destructors. The
  move assignment operators in H2 and T4 install the replacement before
  releasing the old resource. The Rust probes inline `Drop` and keep
  the measured function calls out of line.

### 9.4 What is counted

- **An instruction** is a line of the assembly listing after excluding
  blanks, labels, directives, and comments. A pseudo-instruction counts
  as printed, even if it expands to multiple machine instructions.
- **A cell counts the caller and each called function** that the
  appendix shows for the row.
- **Row R3 counts one round of the loop:** the instructions from the
  label that a backward branch names, to that branch.

### 9.5 Measurement procedure

The measurements were made on x86-64 Linux on 2026-12-11.

1. **Compile each model for each target,** to assembly text.
2. **Count the instructions of each function.**
3. **Add the caller and the called functions** of the row.
4. **For section 5.1, read the signatures** in the LLVM output. The HUC
   model follows the C register classification, replacing by-value stack
   copies with indirect parameter addresses. For the plain records,
   cross-check the C probes as C++20 with C linkage. Do the same for
   the C control functions in R1–R5.
5. **For section 7, build and run** the C++ program with both
   compilers.

In the original working copy, `python3 tmp/abi-comparison/measure.py --check`
checks the main measurement tables against a fresh build. The driver
uses the C controls for the shared plain-record columns. To repeat the
C++20 cross-check, compile `probe.c` and `result_place.c` as C++ with
C linkage. The driver and models live outside version control.
Section 6.4 includes the complete C source for the T1 comparison.
The T4 variant uses the same `store` caller with `keep_late`. Its model
functions are `huc_store_late` and `huc_keep_late`.

### 9.6 Limits

- **Static counts** give the size of the listed instruction sequences.
  They give no weight to branch frequency or cache behavior. A call to
  `memcpy` counts once even when it copies 4096 bytes.
- **Indirect results** can change tail-call opportunities. On System V
  x86-64 the C function must return the result address in `rax`. The
  T6 C++ wrapper therefore has work after its final `void` helper.
  AArch64 passes the result address in `x8`. RISC-V requires no return
  of that address, though the measured RISC-V C++ wrapper still calls
  the helper and returns. The HUC model's ordinary pointer argument
  permits a tail call in T6 on all three targets.
  [x86-64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/low-level-sys-info.tex),
  [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst),
  [RISC-V calling convention](https://github.com/riscv-non-isa/riscv-elf-psabi-doc/blob/master/riscv-cc.adoc)
- **Inlining changes the comparison.** A HUC0 program is one
  translation unit (HUC0 specification section 2). Seeing the callee
  can let the optimizer inline a function or prove that an address
  never escapes. Either can eliminate work counted in these probes.
- **Toolchains matter.** Each target uses one Clang build and one
  rustc build for the cost tables. The versions of LLVM differ.
- **Three Linux targets are measured.** Section 5.2 shows that another
  target has other rules.
- **Exceptions are off.** With exceptions, C++ also emits cleanup code
  for the case that a call throws. HUC0 has no exceptions.
- **C++ and Rust code can be written in other ways.**

## Appendix: the HUC0 code of each row

Each block is an independent excerpt. Assume the required C declarations
and supporting types are visible. The bodies of external helpers and
the definitions completing HUC forward declarations are omitted.

Small values:

```huc
struct File {
    let fd: i32;

    fn [fieldwise] init(&mut self, fd: i32);

    fn drop(&mut self) -> void {
        if (self.fd >= 0) {
            c::sys_close(self.fd);
        }
    }
}

struct Box {
    let p: mut i32*;

    fn [fieldwise] init(&mut self, p: mut i32*);

    fn drop(&mut self) -> void {
        if (self.p != null) {
            c::int_free(self.p);
        }
    }
}

struct Pair {
    let a: i64;
    let b: i64;

    fn [fieldwise] init(&mut self, a: i64, b: i64);
}

struct Holder {
    let id: i64;
    let mut file: File;

    fn [fieldwise] init(&mut self, id: i64, file: File);
}

// H1: `peek` and `open`
fn open(path: c8*) -> File {
    return File(c::sys_open(path));
}

fn peek(path: c8*) -> i32 {
    let f: File = open(path);
    return c::sys_read(f.fd);
}

// H2: `reopen` and `open`
fn reopen(h: mut Holder*, path: c8*) -> void {
    h->file = open(path);
}

// H3: `open_finish`, `open`, and `finish`
fn finish(f: File) -> i32 {
    return c::sys_read(f.fd);
}

fn open_finish(path: c8*) -> i32 {
    return finish(open(path));
}

// H4: `pass_box` and `use_box`
fn use_box(b: Box) -> i32 {
    return *b.p;
}

fn pass_box(q: mut i32*) -> i32 {
    return use_box(Box(q));
}

// H5: `peek_logged` and `open_logged`
fn open_logged(path: c8*) -> File {
    let [result] file: File = File(c::sys_open(path));
    c::log_fd(file.fd);
    return file;
}

fn peek_logged(path: c8*) -> i32 {
    let f: File = open_logged(path);
    return c::sys_read(f.fd);
}

// P1: `pass_pair` and `use_pair`
fn use_pair(p: Pair) -> i64 {
    return p.a + p.b;
}

fn pass_pair(a: i64, b: i64) -> i64 {
    return use_pair(Pair(a, b));
}

// P2: `sum_pair` and `make_pair`
fn make_pair(a: i64) -> Pair {
    return Pair(a, a + 1);
}

fn sum_pair(a: i64) -> i64 {
    let p: Pair = make_pair(a);
    return p.a + p.b;
}
```

A value of three words:

```huc
struct Text {
    let data: mut c8*;
    let len: usize;
    let cap: usize;

    fn init(&mut self, s: c8*);

    fn drop(&mut self) -> void {
        if (self.data != null) {
            c::buffer_free(self.data);
        }
    }
}

struct Holder {
    let id: i64;
    let mut text: Text;

    fn [fieldwise] init(&mut self, id: i64, text: Text);
}

struct Packet {
    let tag: i32;
    let payload: Text;

    fn [fieldwise] init(&mut self, tag: i32, payload: Text);
}

fn make() -> Text;
fn touch(t: mut Text*) -> void;
fn fill(t: mut Text*) -> void;
fn use_packet(p: mut Packet*) -> void;

// T1: `assign` alone
fn assign(x: mut Text*) -> void {
    *x = make();
}

// T2: `existing` and `consume`
fn consume(t: Text) -> i64 {
    return as<i64>(t.len);
}

fn existing() -> i64 {
    let mut t: Text = Text("x");
    touch(&t);
    return consume(t);
}

// T3: `fresh` and `consume`
fn fresh() -> i64 {
    return consume(Text("x"));
}

// T4: `store` and `keep`
fn keep(h: mut Holder*, mut t: Text) -> void {
    h->text = t;
}

fn store(h: mut Holder*) -> void {
    keep(h, Text("x"));
}

// T5: `build_packet` alone
fn build_packet() -> void {
    let mut p: Packet = Packet(7, Text("x"));
    use_packet(&p);
}

// T6: `build` alone. The row with no mark has no `[result]`.
fn build(s: c8*) -> Text {
    let [result] mut t: Text = Text(s);
    fill(&t);
    return t;
}
```

The place of a result. Each function is shown with the mark, and it is
counted alone:

```huc
// R1. `Table` has three words and a `drop`, so it is Advanced.
fn make_table(n: usize) -> Table {
    let [result] mut table: Table = Table(n);
    table.fill();
    return table;
}

// R2. With no mark, the branch is `return Table(0);`.
fn parse(text: c8*) -> Table {
    let [result] mut table: Table = Table(8);
    if (!scan(&table, text)) {
        table = Table(0);
    }
    return table;
}

// R3. `[nocopy]` makes `Sum` Advanced.
struct [nocopy] Sum {
    let mut a: i64;
    let mut b: i64;
    let mut c: i64;

    fn [fieldwise] init(&mut self, a: i64, b: i64, c: i64);
}

fn sum(n: i32) -> Sum {
    let [result] mut sum: Sum = Sum(0, 0, 0);
    for (let mut i: i32 = 0; i < n; i += 1) {
        sum.a += weigh(i);
        sum.b += 1;
        sum.c ^= as<i64>(i);
    }
    return sum;
}

// R4. The array is `[noinit]`. So `Matrix()` builds the structure, and
// it writes none of the 16 numbers.
struct [nocopy] Matrix {
    let [noinit] mut e: f32[16];

    fn [fieldwise] init(&mut self);
}

fn scale(a: Matrix*, k: f32) -> Matrix {
    let [result] mut m: Matrix = Matrix();
    for (let mut i: usize = 0; i < 16; i += 1) {
        m.e[i] = a->e[i] * k;
    }
    return m;
}

// R5. A block of 4096 bytes, built in the same way.
struct [nocopy] Block {
    let [noinit] mut bytes: u8[4096];

    fn [fieldwise] init(&mut self);
}

fn make_block(seed: i32) -> Block {
    let [result] mut block: Block = Block();
    prepare(&block, seed);
    return block;
}
```

In R4 and R5 the structure is built by its `init`, as every HUC0
structure must be (HUC0 specification section 4.9.8). Only the array
inside it is left unwritten, so no code runs for the `init`.

The `[nocopy]` on the R3 to R5 structures makes them Advanced. Removing
it makes them Basic but does not change their eligibility for the marked
relocatable-result convention.

The register probe of section 6.3. `Stamp` keeps the pointer that it is
given, and its `drop` calls an outside function with that pointer:

```huc
fn make_count() -> i64 {
    let [result] mut count: i64 = 0;
    c::set_long(&count);
    let stamp: Stamp = Stamp(&count);
    return count;
}
```

The `return` ends `count`. So the cleanup of `stamp` must not use the
pointer, and the compiler may load the result after that cleanup.

## Sources

| Subject | Document |
|---|---|
| C++ parameters and results | [Itanium C++ ABI](https://itanium-cxx-abi.github.io/cxx-abi/abi.html), the parts on a type that is not trivial for the purposes of calls |
| `trivial_abi` | [Clang attribute reference](https://clang.llvm.org/docs/AttributeReference.html#trivial-abi) |
| C++ copy elision | [C++ working draft, copy elision](https://eel.is/c++draft/class.copy.elision) and [temporary objects](https://eel.is/c++draft/class.temporary) |
| Rust moves and assignment | [The Rust Reference, moves](https://doc.rust-lang.org/reference/expressions.html#moved-and-copied-types) and [assignment order](https://doc.rust-lang.org/reference/expressions/operator-expr.html#basic-assignments) |
| LLVM parameter attributes | [LLVM Language Reference](https://llvm.org/docs/LangRef.html#parameter-attributes) |
| The Rust convention | [The Rust Reference, external blocks](https://doc.rust-lang.org/reference/items/external-blocks.html) |
| x86-64 | [System V x86-64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI) |
| AArch64 | [Procedure Call Standard for the Arm 64-bit Architecture](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst) |
| RISC-V 64 | [RISC-V calling conventions](https://github.com/riscv-non-isa/riscv-elf-psabi-doc/blob/master/riscv-cc.adoc) |
