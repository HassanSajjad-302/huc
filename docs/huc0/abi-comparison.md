# The cost of ownership transfer in HUC0, C++ and Rust

*This study compares calling conventions, cleanup and generated code.
The [HUC0 ABI reference](abi.md) describes the rules for writing and
calling HUC0 functions.*

## 1. Abstract

How much code does it take to transfer ownership across a call? This
study examines small resource owners, a three-word buffer descriptor
and functions that build their results in several steps.

On **x86-64 Linux**, returning, reading and closing a file (H1) takes
14 instructions in HUC0, 24 in ordinary C++ and 14 in Rust. Clang's
`trivial_abi` variant also takes 14. The file fits in a register.

All three languages pass a fresh 24-byte text owner (T3) by address.
Which compiler emits the fewest instructions depends on
[what it can do with the call](#63-private-calls-and-inlining).

| T3 on x86-64 Linux | HUC0 | C++ | Rust | Fewest instructions |
|---|---:|---:|---:|---|
| Fixed signature, `-O2` | 21 | 19 | 21 | C++ |
| Private, no inlining, `-O2` | 15 | 19 | 21 | HUC0 |
| Private, no inlining, `-O3` | 15 | 14 | 16 | C++ |
| Private, inlining allowed, `-O2` or `-O3` | 14 | 14 | 14 | Tie |

These **static instruction counts** describe the code emitted for
specific functions. They give no overall ranking of runtime speed.
The [three-target comparison](#102-comparing-the-three-target-models)
uses **C models of HUC0** on x86-64, AArch64 and RISC-V 64.

## 2. Research questions

| Question | Evidence |
|---|---|
| Which values travel in registers, and who runs cleanup? | [Calling conventions](#4-calling-conventions-and-cleanup) |
| Can a small owner with a destructor travel in a register? | [File handles, boxes and pairs](#5-small-owners-and-pairs) |
| How do the counts change for a three-word owner? | [Text transfers](#6-transferring-a-three-word-owner) |
| When does marking a result local remove a copy? | [Result placement](#7-result-placement-and-return-value-optimization) |
| Can assignment order change the code or the peak live payload? | [Assignment order](#8-assignment-order-and-peak-memory) |
| Can a program observe when a result was bound? | [Cleanup after return](#9-observable-effects-of-cleanup) |

For a summary across probes, see [results and discussion](#10-results-and-discussion).
For the sources and commands, see [reproduction](#13-reproduction-and-source-programs).

## 3. Experimental method

### 3.1 What each table measures

| Evidence | Source of the HUC0 column | Other columns |
|---|---|---|
| Native x86-64, sections 5.1, 6.1 and 7.1 | Instructions decoded from object files emitted by `huc lower` at `-O2` | The single-target C++ and Rust counts in sections 5.1 and 6.1 use the x86-64 entries of the corresponding comparison probes. |
| Private calls and argument loops, sections 6.3 and 6.4 | Native x86-64 objects at `-O2`, plus `-O3` for private calls | C++ and Rust objects at the same levels, with the same symbol boundaries. |
| Three Linux targets, sections 4–8 | A C model of the HUC0 calling convention, compiled for each target | Clang compiles the C and C++ probes. `rustc` compiles the Rust probes. |
| Observable behavior, section 9 | Consequences of the HUC0 lifetime rules | An x86-64 C++ program run with Clang and GCC, with and without optional copy elision. |

Triples in the model tables read **x86-64 / AArch64 / RISC-V 64**.
A dash indicates an unmeasured variant. The
[tracked HUC0 probes](../../tests/abi/README.md) cover 13 call-cost
rows, the unmarked T6 control, two additional builds of T2–T4,
three argument loops and both forms of five
result-placement rows. The [toolchain versions](#131-compilers-and-flags)
and compilation boundaries differ across languages.

### 3.2 Counting instructions

The instruction counts cover the functions named for each row. H1 includes
`peek` and `open`. T1 includes only `assign`. Both arms of a branch
count, and a jump or call to an external helper counts once. The
helper's body is outside the measurement.

- **Native objects.** The [HUC0 runner](../../tests/abi/measure.py)
  reads `llvm-objdump -drt` output. It counts decoded instructions from
  the start of each ELF function symbol up to its declared byte length.
  Relocations and alignment padding between functions contribute nothing.
  For each R3 function, count from the target of the backward conditional
  branch through that branch, inclusive. The loop must contain one call
  to `weigh`. Missing symbols, incomplete disassembly and an ambiguous
  loop fail the run. The [C++ and Rust controls](#137-private-calls-and-loop-controls)
  in sections 6.3 and 6.4 use the same ELF symbol rule.
- **Assembly listings.** Count instruction lines in the compiler's assembly
  listing, excluding blanks, labels, directives and comments. A
  pseudo-instruction counts as printed even if it expands to multiple
  machine instructions. R3 counts one loop body, from the label named
  by a backward branch through that branch.

Each HUC0 input is one translation unit. The baseline uses `[noinline]`
and an exported address lookup to keep the native signatures available.
The lookup function contributes no instructions to the rows.
[Section 6.3](#63-private-calls-and-inlining) varies these two controls.
The runner counts the emitted objects directly, without translating
the sources to C or editing LLVM IR.

### 3.3 Constructing the three-target models

The C models make the [native argument and result convention](abi.md#3-huc0-calling-convention) explicit.

- **Scalars and small handles** travel as C scalars.
- **Indirect results** use an ordinary first pointer argument and
  a `void` return. For the marked R1–R5 models, the driver supplies the
  [result-storage guarantees](abi.md#53-storage-for-an-indirect-result)
  in LLVM IR before optimization. It adds six attributes to that
  argument. `align` and `dereferenceable(size)` carry the modeled
  record's alignment and size. `nonnull` states that the destination
  is not null. `noalias` states exclusive access during the call.
  `writable` permits a read and write-back at entry. `dead_on_unwind`
  states that nothing depends on result writes along an unwind path.
  Section 7.2 varies the facts supplied for R3. In native HUC0 these
  guarantees apply to eligible results with or without the mark.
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

## 4. Calling conventions and cleanup

### 4.1 Rules for the types in this study

The integer records used here have natural alignment. The ownership
examples use a file descriptor, a pointer to a boxed integer and a
text descriptor. The [HUC0 reference](abi.md#4-ownership-and-lifetime-across-calls)
explains when each owner changes hands.

| Question | HUC0 | C | C++ | Rust |
|---|---|---|---|---|
| Which convention applies | The HUC0 calling convention | The platform C ABI | The platform ABI with the Itanium C++ ABI on these targets | Rust's native convention, which can change between releases |
| One or two naturally aligned integer words, plain record | Registers for the tested relocatable layouts | In registers | In registers | In registers |
| The same layouts with cleanup | Same classification if relocatable. Non-relocatable values travel by address | — | The ordinary owners use an address. Clang's `trivial_abi` owners use registers | In registers |
| A three-word integer structure as an argument | The address of a parameter place that the caller filled | The caller copies it to the stack, or to a place whose address it passes | As C. With cleanup: the address of a temporary | The address of a place |
| Who ends a by-value argument | The called function | — | The caller, after the call. With `trivial_abi`: the called function | The called function |
| Transfer of an existing owner into a parameter | Destructive relocation. The source slot becomes empty | A struct copy leaves the source intact | These owners have move constructors. The source remains an object and its destructor runs later | A move deinitializes the source place |
| Indirect aggregate result in the probes | Relocatable results reserve the destination. A non-relocatable result permits independent access once live | Clang assumes exclusive access to modified result bytes | Same as C | rustc assumes exclusive access to modified result bytes |
| Address of a fresh result across calls | Guaranteed for non-relocatable values | — | Same-type prvalues initialize the result directly. Eligible trivial types permit extra transport temporaries | No address guarantee |
| A returned local is built in the caller's place | Promised for a non-relocatable local marked `[result]` | Up to the compiler | Allowed, never required | Not promised |
| `x = make();` for the owning types in the probes | Destroy the old value, then receive the factory result in `x` | — | The factory builds a temporary. The move assignment operator chooses when to release the old resource | Evaluate the replacement, drop the old value, then move in the replacement |
| Unwinding | None | None | Exceptions | A panic unwinds, or it ends the program |

- **Clang's `trivial_abi`** permits eligible classes to use the underlying
  C calling convention. For these owners the callee destroys the
  by-value parameter. The attribute can also permit omission of a copy
  constructor call. [Clang attribute reference](https://clang.llvm.org/docs/AttributeReference.html#trivial-abi)
- A HUC0 owner need not opt in to register transport. Its relocatability and
  layout decide the native classification.

### 4.2 Transport of a single record on three targets

The HUC0 entries model the [register classification](abi.md#31-argument-classification)
for relocatable records. The [native compiler tests](../../tests/unit/CodeGen.cpp)
also check selected HUC0 signatures on x86-64 Linux and the location
of cleanup in H4 and T2.

Each probe takes or returns a single record. The tables classify its
compiled signature. Register eligibility describes these isolated probes.
A longer signature can exhaust the available argument registers.

- **R** means register transport.
- **S** means the caller copies the bytes to the stack.
- **A** means the caller passes an address.
- **A\*** means the caller passes a result address and the compiler
  can exclude independent accesses to the result bytes modified through
  that address during the call.

For example, Clang passes a plain three-`i64` parameter as a stack copy
on x86-64 (**S**) and by address on AArch64 and RISC-V 64 (**A**).
Returning the same record uses **A\*** on all three. The address
determines where the result goes. The star describes which other
pointers may access those bytes.

**By-value parameters**

| A structure of | HUC0 model | C, and C++ with no destructor | C++ with a destructor | C++ with `trivial_abi` | Rust with no `Drop` | Rust with `Drop` |
|---|---|---|---|---|---|---|
| 4 bytes: one `i32` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 8 bytes: one `i64` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 16 bytes: two `i64` | R / R / R | R / R / R | A / A / A | R / R / R | R / R / R | R / R / R |
| 24 bytes: three `i64` | A / A / A | S / A / A | A / A / A | S / A / A | A / A / A | A / A / A |
| 64 bytes: eight `i64` | A / A / A | S / A / A | — | — | A / A / A | — |
| 32 bytes: four `f64` | A / R / A | S / R / A | — | — | A / A / A | — |

**Results**

| A structure of | HUC0 model | C, and C++ with no destructor | C++ with a destructor | C++ with `trivial_abi` | Rust with no `Drop` | Rust with `Drop` |
|---|---|---|---|---|---|---|
| 4 bytes: one `i32` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 8 bytes: one `i64` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 16 bytes: two `i64` | R / R / R | R / R / R | A* / A* / A* | R / R / R | R / R / R | R / R / R |
| 24 bytes: three `i64` | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* | A* / A* / A* |
| 64 bytes: eight `i64` | A* / A* / A* | A* / A* / A* | — | — | A* / A* / A* | — |
| 32 bytes: four `f64` | A* / R / A* | A* / R / A* | — | — | A* / A* / A* | — |

- The model passes a non-relocatable HUC0 type by address on all three
  targets. Independent aliases may reach the result once it is live.
- In these C++ probes, adding a user-provided destructor makes even the
  four-byte record indirect. For the tested owners, Clang's `trivial_abi`
  restores the plain record classification. The Rust probes have the same
  classification with and without `Drop`.
- The plain, naturally aligned integer records up to two words travel in
  registers on all three targets. For the four-`f64` record, AArch64's C convention
  uses floating-point registers, and the measured Rust convention uses an
  address. These results illustrate why size alone cannot determine register eligibility.

### 4.3 Windows x64 as a C control

The C probes also compare parameter and result transport on Windows.

| Target | 8 bytes | 16 bytes | 24 bytes |
|---|---|---|---|
| Windows x64 | R and R | A and A* | A and A* |

The two-`i64` record travels in registers on the three targets of
section 4.2 and through an address on Windows x64.

### 4.4 Who destroys a by-value argument?

The table counts **static call sites** for `int_free` in H4 and
`buffer_free` in T2. A conditional call site counts once whether or
not a given execution reaches it.

| A by-value argument | Calls of its cleanup | HUC0 model | C++ | C++ with `trivial_abi` | Rust |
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

## 5. Small owners and pairs

`File` holds one `i32`, and its cleanup closes the file. `Box` holds one
pointer, and its cleanup frees it. `Pair` holds two `i64` and has no
cleanup.

### 5.1 x86-64 Linux compiler results

The [small-value probes](../../tests/abi/costs/handles.huc0) use
out-of-line functions. Numbers beside the HUC0 function names give
their individual contributions to the total.

| Row | Operation | HUC0 functions | HUC0 | C++ | C++ with `trivial_abi` | Rust |
|---|---|---|---:|---:|---:|---:|
| H1 | Return, read and close a file | `peek` 13 + `open` 1 | 14 | 24 | 14 | 14 |
| H2 | Replace a file field | `reopen` 16 + `open` 1 | 17 | 27 | 13 | 17 |
| H3 | Pass a returned file to a consumer | `open_finish` 5 + `open` 1 + `finish` 11 | 17 | 27 | 17 | 17 |
| H4 | Pass a box by value | `pass_box` 1 + `use_box` 6 | 7 | 17 | 7 | 7 |
| H5 | Return a named file, read it and close it | `peek_logged` 13 + `open_logged` 8 | 21 | 26 | 21 | 21 |
| P1 | Pass a pair by value | `pass_pair` 1 + `use_pair` 2 | 3 | 3 | — | 3 |
| P2 | Return a pair and add its fields | `sum_pair` 5 + `make_pair` 3 | 8 | 8 | — | 8 |

H1 shows how a [four-byte owner](abi.md#81-returning-an-owner) can
use a register even though it has a destructor. The HUC0 factory is a
single tail jump to `sys_open`. The caller owns the result and closes
the file. Ordinary C++ uses an indirect return for this owner.
Clang's `trivial_abi` brings the H1 count down to the HUC0 and Rust
count. P1 and P2 provide a control with no cleanup. All three languages
use the same number of instructions for each of those rows.

H2 also measures assignment order. On x86-64 the `trivial_abi` version
opens the new file first and can tail-call `sys_close` on the old handle.
HUC0 keeps the path and the destination across the old handle's
cleanup, then opens the new file. The complete row takes 13 instructions
for `trivial_abi` and 17 each for HUC0 and Rust.

### 5.2 Three-target models for small values

The HUC0 column uses a C model. The other columns give the compiled
probes. Each cell is **x86-64 / AArch64 / RISC-V 64**.

| Row | Operation | HUC0 model | C++ | C++ with `trivial_abi` | Rust |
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

## 6. Transferring a three-word owner

`Text` owns a buffer. Its pointer, length, and capacity occupy 24 bytes
on these targets. Ordinary C++, Rust, and HUC0 pass this
owner by address.

### 6.1 x86-64 Linux compiler results

The [text probes](../../tests/abi/costs/buffers.huc0) count the
functions named in the third column. T5 uses the C++ constructor form.
The last row isolates the effect of removing `[result]` in HUC0.

| Row | Operation | HUC0 functions | HUC0 | C++ | Rust |
|---|---|---|---:|---:|---:|
| T1 | Replace text with a factory result | `assign` | 10 | 21 | 16 |
| T2 | Consume an existing text | `existing` 17 + `consume` 10 | 27 | 30 | 27 |
| T3 | Consume a fresh text | `fresh` 11 + `consume` 10 | 21 | 19 | 21 |
| T4 | Assign a by-value text parameter to a field | `store` 15 + `keep` 18 | 33 | 29 | 33 |
| T5 | Construct a packet with a text field | `build_packet` | 13 | 18 | 16 |
| T6 | Fill and return a local marked `[result]` | `build` | 6 | 8 | 18 |
| T6-unmarked | Fill and return an unmarked local | `build_unmarked` | 17 | — | — |

T2 and T3 show why the source of the argument matters. With an existing
owner, the C++ caller accounts for both the parameter and the moved-from
local ([section 4.4](#44-who-destroys-a-by-value-argument)). With a fresh
argument its callee can simply read the length and return. The caller
runs the destructor. In T3 the HUC0 constructor passes one destination
address and a string to `text_init`.

T4 and T5 have different outcomes even though both put a `Text` into
another structure. T4 replaces a live field, so [cleanup order](#82-t4-and-the-timing-of-cleanup)
matters. T5 initializes a new field. Using a C++ aggregate in T5 takes
13 instructions on x86-64, the same as HUC0. The constructor form
takes 18.

In T6 the marked function forwards its destination to `text_init` and
finishes with a jump to `fill`. The unmarked function transfers the
three-word descriptor from local storage after `fill` returns. The
[HUC0 calling convention](abi.md#32-result-classification) lets `fill` return
directly to the original caller. A wrapper required to return the
destination address in `rax` would still have work to do after `fill`.

### 6.2 Three-target models for text

The HUC0 column uses a C model. Each cell is **x86-64 / AArch64 / RISC-V 64**.
The separate tables below vary the C++ initialization form in T5
and the HUC0 result mark in T6.

| Row | Operation | HUC0 model | C++ | Rust |
|---|---|---|---|---|
| T1 | `*x = make();` | 10 / 12 / 13 | 21 / 22 / 23 | 16 / 18 / 19 |
| T2 | An existing local goes to a function that reads it and ends it | 27 / 30 / 32 | 30 / 32 / 33 | 27 / 30 / 32 |
| T3 | A fresh value goes to a function that reads it and ends it | 21 / 24 / 24 | 19 / 22 / 21 | 21 / 24 / 24 |
| T4 | A fresh value goes to a function that keeps it, with `h->text = t;` | 33 / 31 / 35 | 29 / 29 / 30 | 33 / 31 / 35 |
| T5 | A structure with an owning field is built | 13 / 18 / 16 | 18 / 22 / 23 | 16 / 17 / 16 |
| T6 | A function builds a local in two steps and returns it | 6 / 9 / 10 | 8 / 11 / 11 | 18 / 17 / 18 |

| Row | Form | x86-64 | AArch64 | RISC-V 64 |
|---|---|---|---|---|
| T5 | HUC0 model | 13 | 18 | 16 |
| T5 | C++, with a constructor | 18 | 22 | 23 |
| T5 | C++, as an aggregate | 13 | 18 | 16 |
| T5 | Rust | 16 | 17 | 16 |

| Row | Form | x86-64 | AArch64 | RISC-V 64 |
|---|---|---|---|---|
| T6 | HUC0 model, with `[result]` | 6 | 9 | 10 |
| T6 | HUC0 model, no mark | 17 | 17 | 18 |
| T6 | C++ | 8 | 11 | 11 |
| T6 | Rust | 18 | 17 | 18 |

In T1 the model releases the old buffer and gives the factory the
destination address. The C++ and Rust probes first receive a temporary.
Section 8 isolates the cost of that order. In T6 both the unmarked
model and the Rust probe transfer the three-word descriptor from local
storage. The heap characters remain in their allocation.

### 6.3 Private calls and inlining

What if the compiler can see every call to `consume` and `keep`?
The [HUC0 probes](../../tests/abi/costs/buffers.huc0) remove the two
callee address lookups. In the [C++ and Rust controls](#137-private-calls-and-loop-controls)
the same functions are private to one file or crate. Each compiler
sees caller and callee together. The callers stay externally visible.

Each cell gives **instructions / code bytes** on x86-64 Linux.
**Bold** marks the fewest instructions in each row, including ties.
Count the caller and any surviving callee. With inlining allowed,
`-O2` and `-O3` give the same counts.

| Operation | Private callee | HUC0 | C++ | Rust |
|---|---|---:|---:|---:|
| T2, existing text | `-O2`, no inlining | **18** / 67 | 32 / 121 | 27 / 95 |
| T2 | `-O3`, no inlining | **18** / 67 | 22 / 86 | 19 / 71 |
| T2 | Inlining allowed | **17** / 62 | 22 / 86 | **17** / 65 |
| T3, fresh text | `-O2`, no inlining | **15** / 56 | 19 / 65 | 21 / 67 |
| T3 | `-O3`, no inlining | 15 / 56 | **14** / 51 | 16 / 59 |
| T3 | Inlining allowed | **14** / 51 | **14** / 51 | **14** / 53 |
| T4, replace a field | `-O2`, no inlining | 33 / 98 | **29** / 100 | 33 / 100 |
| T4 | `-O3`, no inlining | 33 / 98 | **29** / 100 | 33 / 100 |
| T4 | Inlining allowed | **18** / 66 | 22 / 87 | **18** / 68 |

**T2 and T3.** With the [callee addresses exposed](#61-x86-64-linux-compiler-results),
HUC0 emits 27 / 92 for T2 and 21 / 65 for T3. With private calls,
argument promotion at `-O2` lets the caller keep the length and pass
only the data pointer to `consume`. The callee releases the buffer and
returns no machine value. In T2 the caller reads the length **after**
the opaque `touch` call.

The C++ count for T2 is 32 at `-O2`, compared with 30 in section 6.1.
Here the caller keeps the data pointer in `r14` across the call.
Saving and restoring that register adds two instructions.

At `-O3` Rust also shortens the private calls. Clang eliminates
`consume` altogether. Its only job in C++ is to return the length,
since the caller runs the destructor. Forbidding inlining still
allows the optimizer to remove a redundant call.

**T4.** HUC0 needs all three fields. It emits 33 / 98 with the address
exposed or private, and 18 / 66 after inlining. The
[order of replacement and cleanup](#82-t4-and-the-timing-of-cleanup)
differs between the C++ and HUC0 probes.

### 6.4 Reading an argument in a loop

The [loop probes](../../tests/abi/costs/arguments.huc0) take a record
by value. Each cell counts **instructions / code bytes** for the whole
function on x86-64 Linux at `-O2`, including checks and scalar tails.

| Probe | Operation | HUC0 | C++ | Rust |
|---|---|---:|---:|---:|
| A1, three `i64` fields | Update an integer array in place | 54 / 225 | 55 / 225 | 54 / 225 |
| A2, sixteen `f32` elements | Transform two possibly overlapping arrays | 72 / 280 | 73 / 280 | 72 / 280 |
| A3, five `i32` fields | Add `r.step` for each positive element | 45 / 162 | 46 / 162 | 45 / 162 |

HUC0 and Rust tie in every row. C++ uses one extra instruction to
locate the argument on the stack. The code sizes match in each row.

**A1 and A2.** The callee has exclusive access to the
[argument slot](abi.md#41-indirect-argument-storage). Writes to the
array in A1 cannot change the record. The scalar loop reuses both
fields and the main vector loop takes 27 instructions. In A2 the
compiler still has to check for overlap between the two arrays.

**A3.** The 20-byte slot is readable at entry. The compiler can load
`r.step` once before testing any elements. All three vector loops use
**11 instructions per eight elements**. For the 1,000-element input in
the [argument test](../../tests/abi/arguments.huc0), the loop runs 125
times with no scalar tail. Counting just this path through `above`
gives 1,400 instructions in HUC0 and Rust (125 × 11 + 25) and 1,401 in
C++ (125 × 11 + 26). This excludes the caller and test harness.

## 7. Result placement and return-value optimization

The [result-local rules](abi.md#52-returning-a-named-local) give the
compiler freedom to choose the address of a marked relocatable local.
The five probes test when that freedom affects generated code. The
calling convention is identical for both forms of each function.

### 7.1 x86-64 Linux compiler results

The [result-placement probes](../../tests/abi/costs/results.huc0)
count one whole function per cell except for R3, which counts one
loop body. The unmarked functions have the suffix `_unmarked`.

| Row | Function | Operation | No mark | With `[result]` |
|---|---|---|---:|---:|
| R1 | `make_table` | Initialize and fill a 24-byte table | 17 | 6 |
| R2 | `parse` | Replace a table on scan failure | 30 | 24 |
| R3 | `sum` | Accumulate three fields across a call to `weigh` | 7 | 7 |
| R4 | `scale` | Multiply 16 floats by a scalar | 14 | 14 |
| R5 | `make_block` | Fill 4096 bytes in an external helper | 1 | 1 |

- **R1 and R2.** The marked functions construct the table directly in
  result storage. R2 also changes cleanup order. On failure the unmarked
  function returns a fresh `Table(0)` and then cleans up its local.
  The marked function first destroys the failed table and constructs
  `Table(0)` in its place.
- **R3 and R4.** Both R3 loops keep the fields in registers and store
  the results outside the loop. Both R4 functions use four packed
  multiplies, each operating on four floats.
- **R5.** Both functions jump directly to the helper. An unmarked local
  has its own lifetime, but here the compiler can eliminate the copy.
  In the [cleanup control](../../tests/abi/results.huc0), a guard
  writes to the vacated local after return binding. The caller's block
  must retain the value it received. See [the guard example](abi.md#83-cleanup-after-return-binding).

### 7.2 Three-target models for result placement

Each cell is **x86-64 / AArch64 / RISC-V 64**. The unmarked HUC0
model builds the local separately. The marked model uses reserved
result storage for each relocatable aggregate, Basic or Advanced.
The last column uses the same plain records and explicit helper calls
compiled as C and as C++. R2 calls `table_drop` followed by `table_init`
on failure. A C++ class with its own move assignment can give different
results.

| Row | Operation | HUC0 model, no mark | HUC0 model, with `[result]` | C and C++ |
|---|---|---|---|---|
| R1 | Two calls fill a value of 24 bytes | 17 / 17 / 18 | 6 / 9 / 10 | 8 / 11 / 11 |
| R2 | An early exit builds another value | 30 / 27 / 30 | 24 / 21 / 26 | 22 / 22 / 22 |
| R3 | One round of a loop that changes fields and calls a function | 7 / 8 / 8 | 7 / 8 / 8 | 7 / 7 / 7 |
| R4 | 16 numbers are computed from an input, 64 bytes | 14 / 9 / 49 | 14 / 9 / 49 | 15 / 9 / 49 |
| R5 | 4096 bytes are filled by a function in another file | 15 / 15 / 18 | 1 / 1 / 1 | 6 / 3 / 6 |

In R5 only the marked model avoids a 4096-byte copy. The unmarked
model omits the storage guarantees that let the native x86-64 compiler
forward the destination in both cases.

For the marked R3 model, changing which facts reach the optimizer
changes the number of instructions in the loop body.

| Facts supplied about the destination | x86-64 | AArch64 | RISC-V 64 |
|---|---:|---:|---:|
| Ordinary pointer alone | 11 | 13 | 14 |
| Exclusive access | 10 | 10 | 11 |
| All the guarantees in [section 3.3](#33-constructing-the-three-target-models) | 7 | 8 | 8 |

These three configurations show the effect of the guarantees together.
They cannot establish which individual facts each target needs.

### 7.3 A register result and a guard

A separate model returns a `[result]` local of type `i64` in a register.
A guard holds the local's address. Handover at `return` ends the local
before the guard runs its cleanup, so the compiler may delay the load.
The whole function takes 15 / 13 / 14 instructions when it loads the
result before cleanup and 12 / 12 / 11 when it loads afterward.

## 8. Assignment order and peak memory

Only H2, T1 and T4 replace a live Advanced owner among the thirteen
call-cost rows. The following controls use C models to vary the order
of operations while holding the calling convention fixed.

### 8.1 T1 and the cost of preparing a fresh value

Assume `x: mut Text*` is a fixed binding pointing to a live `Text`. The factory
makes an independent owner and leaves the destination storage valid.

| HUC0 statement | Where the factory writes | Model instructions on x86-64 / AArch64 / RISC-V 64 |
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
target and flags in [section 13.1](#131-compilers-and-flags). Count `direct` and `prepared`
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

### 8.2 T4 and the timing of cleanup

The new text is already in `keep` when it executes `h->text = t;`.
On AArch64, the HUC0 model emits 16 instructions for `store` and
15 for `keep`. Ordinary C++
takes 19 and 10 respectively. Its move assignment releases the old
buffer last, so the callee can finish with a tail call.

A HUC0 program can also install the new text before releasing the old buffer.

```huc
fn keep_late(h: mut Holder*, mut t: Text) -> void {
    let previous: Text = h->text;
    init_at(&h->text, t);
}                               // previous releases its buffer here
```

With the same caller and parameter convention, the combined model
count changes from **33 / 31 / 35** to **24 / 25 / 26**. The extraction
empties the field, so ordinary assignment on the next line would try
to destroy an empty slot. `init_at` fills it directly. This version
requires a valid move of the old text and a new text independent of the
old buffer. The old text's destructor runs on `previous` after the field
holds the replacement. A destructor that observes its own address or
inspects the holder can distinguish the two programs.

## 9. Observable effects of cleanup

### 9.1 A guard writes through a saved pointer

In the [HUC0 guard example](abi.md#83-cleanup-after-return-binding),
the local holds 1 when the function returns. A destructor then writes 2
through a pointer to the local's field. The question is whether the
caller sees 1 or 2, or whether the write is valid at all.

For an unmarked Basic local, the caller already has a copy. For an
unmarked relocatable Advanced local the write initializes the vacated
storage. The caller gets 1 in either case. For a marked non-relocatable
local, the guard updates the caller's live object and the caller gets 2.
For a marked relocatable local the store has undefined behavior. These
outcomes follow from the lifetime rules. No measurement of an undefined
execution is needed.

### 9.2 C++ with and without optional copy elision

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

- `Small` has 4 bytes and `Pair` has 16. Both return in registers.
  `Large` has 64 bytes, and `Owner` has a destructor.
- For `Small` and `Pair`, Clang returns 2 without an address match.
  Returning 2 therefore does not establish that the caller and callee
  observed the same address. C++ permits transport temporaries for
  eligible trivial types. [C++ temporary objects](https://eel.is/c++draft/class.temporary)
- For this program, changing `-O0` to `-O2` gives identical results
  within each compiler. Disabling optional elision changes several rows.

## 10. Results and discussion

### 10.1 Comparing the x86-64 Linux measurements

The table summarizes the [seven small-value rows](#51-x86-64-linux-compiler-results)
and [six text rows](#61-x86-64-linux-compiler-results) at `-O2`.
Bold numbers count the probes in each group.

| Comparison on x86-64 | Fewer HUC0 instructions | Equal | More HUC0 instructions |
|---|---|---|---|
| C++ | **9** · H1–H5, T1–T2, T5–T6 | **2** · P1–P2 | **2** · T3–T4 |
| C++ with `trivial_abi` | **0** | **4** · H1, H3–H5 | **1** · H2 |
| Rust | **3** · T1, T5–T6 | **10** · H1–H5, P1–P2, T2–T4 | **0** |

T5 uses the C++ constructor. Aggregate initialization ties HUC0.
T6 uses the marked HUC0 local. The [private calls](#63-private-calls-and-inlining),
[argument loops](#64-reading-an-argument-in-a-loop), unmarked T6 and
R1–R5 are outside these totals.

**Memory accesses.** The next table covers the same functions. Count
each instruction that reads or writes memory once. Leave out pushes,
pops and all calls, including calls that read their target from memory.

| Comparison on x86-64 | Fewer HUC0 accesses | Equal | More HUC0 accesses |
|---|---|---|---|
| C++ | **9** · H1–H5, T1–T2, T4–T5 | **4** · P1–P2, T3, T6 | **0** |
| C++ with `trivial_abi` | **0** | **5** · H1–H5 | **0** |
| Rust | **2** · T1, T6 | **11** · H1–H5, P1–P2, T2–T5 | **0** |

H1 takes no access in HUC0 and Rust. It takes three in C++, where the
file travels through memory. T4 takes five accesses in HUC0 and Rust
and seven in C++, although C++ uses fewer instructions there. HUC0 uses
more pushes and pops than C++ in H2 and T2–T4.

### 10.2 Comparing the three-target models

These ratings compare the **HUC0 C model** with each compiled probe
in [section 5.2](#52-three-target-models-for-small-values) and
[section 6.2](#62-three-target-models-for-text). HUC0 compiler results
are available [on x86-64 Linux](#101-comparing-the-x86-64-linux-measurements).

**Fewer** and **more** refer to HUC0 instructions. **Tie** means equal
counts on all three targets. When a cell names specific targets, the
others tie. RV64 means RISC-V 64. A dash means the variant was not
measured.

| Row | Against C++ | Against C++ with `trivial_abi` | Against Rust |
|---|---|---|---|
| H1, return and close | **Fewer on all** | Fewer on RV64 only | Fewer on RV64 only |
| H2, replace a file | **Fewer on all** | More on x86-64, fewer on AArch64 and RV64 | Fewer on AArch64 and RV64 |
| H3, pass a returned file | **Fewer on all** | Fewer on RV64 only | Fewer on RV64 only |
| H4, pass a box | **Fewer on all** | Tie | Tie |
| H5, return a named file | Fewer on x86-64 and RV64 | Fewer on RV64 only | Fewer on RV64 only |
| P1, pass a pair | Tie | — | Tie |
| P2, return a pair | Tie | — | Tie |
| T1, replace text | **Fewer on all** | — | **Fewer on all** |
| T2, consume existing text | **Fewer on all** | — | Tie |
| T3, consume fresh text | **More on all** | — | Tie |
| T4, replace a field | **More on all** | — | Tie |
| T5, construct a packet | **Fewer on all** | — | Fewer on x86-64, more on AArch64 |
| T6, return a marked local | **Fewer on all** | — | **Fewer on all** |

H1, H3 and H5 **tie Rust and `trivial_abi` on x86-64 and AArch64**.
Their RV64 counts depend on the
[model's scalar return type](#52-three-target-models-for-small-values).
T5 uses the C++ constructor. With aggregate initialization it ties the
model on all three targets. T6 uses the marked HUC0 local.

## 11. Limitations

- **Static counts** give the size of the listed instruction sequences.
  They give no weight to branch frequency or cache behavior. A call to
  `memcpy` counts once even when it copies 4096 bytes.
- **Indirect results** can change tail-call opportunities. For a
  memory-class result on System V x86-64, the C convention requires
  the callee to return the result address in `rax`. The
  T6 C++ wrapper therefore has work after its final `void` helper.
  AArch64 passes the result address in `x8`. RISC-V requires no return
  of that address, though the measured RISC-V C++ wrapper still calls
  the helper and returns. The HUC model's ordinary pointer argument
  permits a tail call in T6 on all three targets. The HUC0 compiler
  uses that ordinary pointer for the native x86-64 call.
  [x86-64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/low-level-sys-info.tex),
  [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst),
  [RISC-V calling convention](https://github.com/riscv-non-isa/riscv-elf-psabi-doc/blob/master/riscv-cc.adoc)
- **Inlining changes the comparison.** A HUC0 program is one
  translation unit (HUC0 specification section 2). Seeing the callee
  can let the optimizer inline a function or prove that an address
  never escapes. Either can eliminate work counted in these probes.
- **Toolchains matter.** HUC0 and Clang use LLVM 23 on x86-64, the
  other Clang targets use LLVM 20 and Rust uses LLVM 22. The model
  comparisons compile caller and callee separately. The private-call
  comparisons put both in one translation unit or crate.
- **Target coverage differs.** Native HUC0 measurements cover x86-64
  Linux. The three-target tables explore other calling conventions.
  Section 4.3 gives an additional C example on Windows.
- **Exceptions are off.** With exceptions, C++ also emits cleanup code
  for the case that a call throws. HUC0 has no exceptions.
- **Source choices matter.** Changing T5 from a constructor to
  aggregate initialization changes the C++ count on every target.

The rows have no workload weights. A short sequence can contain an
expensive call, and two exits can increase the static count even when
each execution takes just one exit. The measurements do not establish
the speed of a complete program.

## 12. Conclusions

A small owner can keep register transport and deterministic cleanup.
In the file probes, where the destructor runs and how the handle
travels explain much of the difference between ordinary C++ and HUC0.
Clang's `trivial_abi` results show how much depends on the selected
calling convention.

For the three-word owner, the order of destruction and construction
can decide whether a second buffer must coexist with the first. The
same convention can therefore favor HUC0 in T1 and ordinary C++ in T4.
Assignment order also affects what a destructor can observe.

Marking a relocatable local with `[result]` changes when its lifetime
ends. In R1 it also reduces the x86-64 HUC0 wrapper from 17 instructions
to 6. In R5 both HUC0 wrappers forward the destination in a single
jump, while the unmarked C model copies the block. The lifetime rule
alone does not determine the generated code.

## 13. Reproduction and source programs

### 13.1 Compilers and flags

| Tool | Version | Used for |
|---|---|---|
| HUC0 | `huc` 0.1.0, LLVM/Clang 23.1.5 | Native HUC0 objects in sections 5.1, 6.1, 6.3, 6.4 and 7.1 |
| `llvm-objdump` | 23.1.5 | Disassembly and symbol sizes for those objects |
| Clang | 23.1.5, from the HUC build | C, C++, and the HUC0 models on x86-64 |
| Clang | 20.1.8 | The same, on AArch64 and RISC-V 64 |
| rustc | 1.97.0, with LLVM 22.1.6 | Rust |
| GCC | 15.2.0 | The second C++ compiler of section 9.2 |

For the native probes the runner invokes `huc lower` once per input file with
`--target x86_64-unknown-linux-gnu --cpu x86-64 -O2 --emit-obj` and a
fresh output directory. The compiler needs no definitions for the
external helpers because the measurement stops before linking.

The three-target comparison uses the following settings.

| Target | Clang | rustc |
|---|---|---|
| x86-64 | `--target=x86_64-linux-gnu` | `x86_64-unknown-linux-gnu` |
| AArch64 | `--target=aarch64-linux-gnu` | `aarch64-unknown-linux-gnu` |
| RISC-V 64 | `--target=riscv64-linux-gnu -march=rv64gc` | `riscv64gc-unknown-linux-gnu` |

- **C and the HUC0 models** use
  `-O2 -fno-asynchronous-unwind-tables -fno-stack-protector`.
- **C++ cost probes** add `-std=c++20 -fno-exceptions -fno-rtti`.
  Section 9.2 uses a separate C++20 program at the settings in its table.
- **Rust** uses edition 2021, with `-C opt-level=2 -C panic=abort`,
  `-C codegen-units=1`, and `-C force-unwind-tables=no`. A panic ends
  the program, so no code for unwinding is counted.
- **Frame pointers** use each compiler's target defaults.

### 13.2 Running the measurements

**HUC0 on x86-64 Linux.** To reproduce the 33 `-O2` counts in sections 5.1,
6.1, 6.3, 6.4 and 7.1, use a [configured release build](../../README.md#building-the-compiler)
with testing enabled. Run these commands from the repository root.

```sh
cmake --build build/release --target measure-abi
ctest --test-dir build/release -R '^abi-counts$' --output-on-failure
```

The build target prints each function's contribution and saves the IR,
objects, disassembly and `counts.json` in a fresh directory under
`build/release/tests/abi/`. CTest checks every function against the
[recorded counts](../../tests/abi/costs/x86_64.json). A change in one
function cannot cancel a change in another. Investigate differences in
the saved disassembly before revising a baseline.

The [standalone procedure](../../tests/abi/README.md#standalone-use)
needs Python 3.8 or later, a prebuilt `huc` and `llvm-objdump`. With the two
executables on `PATH`, run `python3 tests/abi/measure.py --check`.
There is no dependency on the LLVM source tree or on another language's
compiler for this check.

For the `-O3` runs and the C++ and Rust comparison method, see
[section 13.7](#137-private-calls-and-loop-controls).

**Three-target comparison.** The repository contains the HUC0
measurement suite. The comparison driver and the C, C++ and Rust
programs for all three targets are outside that suite. The commands
above verify the native HUC0 counts only.

1. Compile the model and comparison programs to assembly for each target.
2. Count instructions in each function and add the functions for the row.
3. For section 4.2, read the signatures in the LLVM output. The HUC
   model follows the C register classification, replacing by-value stack
   copies with indirect parameter addresses. For the plain records,
   cross-check the C probes as C++20 with C linkage. Do the same for
   the C control functions in R1–R5.
4. For section 9.2, build and run the C++ program with both compilers.

[Section 8.1](#81-t1-and-the-cost-of-preparing-a-fresh-value)
includes the complete C source for the T1 comparison. The
[T4 variant](#82-t4-and-the-timing-of-cleanup) uses the same
`store` caller with `keep_late`.

### 13.3 Small owners and pairs

The full [handles.huc0](../../tests/abi/costs/handles.huc0) defines
H1–H5 and P1–P2. The HUC0 excerpts below omit the measurement attributes,
address lookups and some helper declarations. Use the linked source
files for exact builds.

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

The following C sketch spells out the register transport and cleanup
for H1. Assume a `File` record with one `int fd` field and declarations
for the three `sys_` helpers.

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

For a non-relocatable `File` the factory would instead receive the
address of the caller’s `f` as the destination.

```c
void open(File *result, const char *path) {
    result->fd = sys_open(path);        /* built in the `f` of the caller */
}
```

### 13.4 Text transfers

The full [buffers.huc0](../../tests/abi/costs/buffers.huc0) defines
T1–T6 and the unmarked T6 control. The excerpt abbreviates the C
helper calls. In the measured program the fields of `Text` use
`[noinit]`. The inlined initializer passes
the address of the whole object and the string to `text_init`, which
supplies the three initial field values.

```huc
struct Text {
    let [noinit] mut data: mut c8*;
    let [noinit] mut len: usize;
    let [noinit] mut cap: usize;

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

### 13.5 Result placement

The [result-placement program](../../tests/abi/costs/results.huc0)
contains both forms of R1–R5. The excerpts show the marked forms.
Each row counts one function, with the loop-only boundary for R3.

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

### 13.6 Register result control

In the model from [section 7.3](#73-a-register-result-and-a-guard),
`Stamp` keeps the pointer it receives. Its `drop` passes that pointer
to an external helper.

```huc
fn make_count() -> i64 {
    let [result] mut count: i64 = 0;
    c::set_long(&count);
    let stamp: Stamp = Stamp(&count);
    return count;
}
```

Handover ends `count` before the cleanup of `stamp`. The helper must not
access the ended local through the pointer. The compiler may defer the
result load until after cleanup.

### 13.7 Private calls and loop controls

**HUC0.** The runner saves both variants of the
[private calls](#63-private-calls-and-inlining) at `-O2` along with
the [argument loops](#64-reading-an-argument-in-a-loop). To compile
the same private calls at `-O3`, run these commands from the repository
root on x86-64 Linux with `huc` and `llvm-objdump` on `PATH`.

```sh
out=$(mktemp -d)
python3 -I tests/abi/measure.py --check --keep "$out"
for source in "$out"/huc-abi-*/buffers_*.huc0
do
    huc lower "$source" --target x86_64-unknown-linux-gnu --cpu x86-64 \
        -O3 --emit-obj --out-dir "$out/o3"
done
llvm-objdump -dt "$out"/o3/*.o
```

**C++ and Rust.** The comparison programs are maintained separately.
Use one C++20 translation unit or one Rust 2021 library crate with the
external helpers in [buffers.huc0](../../tests/abi/costs/buffers.huc0).
Keep the callers visible and make `consume` and `keep` private. Compile
at levels 2 and 3, once with inlining disabled on just those two
functions and once with inlining allowed. Use `-fno-exceptions -fno-rtti`
for C++ and `-C panic=abort -C codegen-units=1` for Rust.

For A1–A3 use the record layouts and loop bodies in
[arguments.huc0](../../tests/abi/costs/arguments.huc0). Allow the two
array pointers in A2 to overlap. The Rust probes use wrapping integer
arithmetic. Compare inputs on which the HUC0 signed operations are defined.

**Counting.** Sum the following symbols, using each symbol's own section,
start and size. Rust functions can start at offset zero in separate
sections. A callee eliminated by the optimizer contributes zero.

| Probe | Symbols to count |
|---|---|
| T2 | `existing` and `consume` |
| T3 | `fresh` and `consume` |
| T4 | `store` and `keep` |
| A1, A2, A3 | `number`, `apply`, `above` respectively at `-O2` |

For the A3 path count, follow the branches for `n = 1000` from entry
to return. Count the vector loop through its backward branch 125
times. The path skips the empty-input return and the scalar body.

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
