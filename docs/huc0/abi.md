# HUC0 ABI

An ABI is what compiled code agrees on below the source text: how a value
is laid out in memory, and how a call hands over its arguments and gets
its result. This document describes the ABI of HUC0. Most of it is about
calls, because that is where the value model of HUC0 decides the cost.
Its second half compares HUC0 with C, C++, and Rust.

Three things hold for the whole document:

- **The calling convention is private.** HUC0 code calls HUC0 code by a
  convention that belongs to the compiler. One compiler builds the whole
  program, so nothing outside depends on that convention, and it may
  change from one release to the next. The specification lists
  "a stable HUC-to-HUC binary ABI" as future work
  (HUC0 specification section 11). Three kinds of call have a fixed
  convention. A call to C, and a function marked `callconv(c)`, use the
  C convention of the target. A GPU entry point, marked
  `callconv(gpu_kernel)`, uses the kernel convention of its GPU.
- **It has two sources.** Some parts follow from rules of the language,
  and every compiler must keep them. Other parts are choices of the
  compiler plan. Section 3 says which is which.
- **No HUC0 compiler exists yet.** The numbers in sections 5 to 8 come
  from small C programs that stand for the code that a HUC0 compiler
  would emit. Section 9 gives the method.

## 1. Summary

HUC0 separates ownership from transport. The callee owns its by-value
parameters, and `drop` does not force a small relocatable owner into memory.
A non-relocatable object, on the other hand, keeps its construction address
even if it would otherwise fit in one register. The [language rules](huc0-specification.md)
specify when pointers may be used; neither source code nor the C ABI depends
on the private choice of registers or memory.

## 2. What belongs to the ABI

| Part | What HUC0 has | Where it is fixed |
|---|---|---|
| Sizes, alignment, and field offsets | Fields in declaration order, with the alignment and padding of the target. `align`, `pack`, and `bits` change them | HUC0 specification sections 4.6, 4.9.5, and 4.9.6 |
| A base part | Laid out as a first field, at offset 0 | HUC0 specification section 4.10.3 |
| A virtual structure | One hidden pointer at offset 0, and one read-only table for each structure | HUC0 specification section 4.10.3, and section 13.8 of the [compiler architecture](../compiler-architecture.md) |
| A function value | A plain one is a code address. A `fn [virtual]` one is a table offset of 32 bits | HUC0 specification section 4.11, and section 13.9 of the compiler architecture |
| A call between HUC0 functions | Section 3 of this document | Partly by the language, partly by the compiler plan |
| A call to C, and a `callconv(c)` function | The C convention of the target, as Clang classifies it | [C integration](c-integration.md), sections 5.1 and 6.2 |
| A GPU entry point | A function marked `callconv(gpu_kernel)` has the kernel convention of its GPU target. HUC0 code cannot call it directly | HUC0 specification section 4.9.7 |
| Symbol names | Not fixed. Only `main` and a function that is exported to C need a name outside the program | Section 13.5 of the compiler architecture |
| Exceptions | None. No HUC0 function is left by unwinding | HUC0 specification section 11 |

The rest of this document is about the fifth row.

## 3. How a value crosses a call

### 3.1 What the language fixes

- A direct constructor sees its immediate destination. A non-relocatable
  object also keeps that place across calls.
- Fresh relocatable arguments (including owned receivers) are handed to
  their parameters at call entry, after all arguments have been bound.
  Relocatable results are handed over at each return, before other cleanup.
  Earlier pointers into the handed-over value must not access it afterward.
- A marked relocatable local ends at handover without destruction. A marked
  non-relocatable local occupies the caller's place. Other locals' cleanups
  may change the result, and the caller must receive a live object.
  Returning an unmarked local follows the ordinary copy or relocation rules.
- A call returning a relocatable non-scalar reserves its result storage.
  Before return, the result and pointers derived from it may access it;
  during remaining cleanup nobody may. Basic assignment's RHS uses a separate
  result, not the live LHS. A scalar result reserves no storage.

See HUC0 specification sections 6.2 and 7.8 and
the [handover examples in the programming guidelines](guidelines.md#handover-a-factory-return-can-invalidate-a-pointer-one-call-earlier).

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

With `[norelocate]` on `File`, the value travels through an address
instead. `peek` passes the address of `f`, and the `File` is built there:

```c
void open(File *result, const char *path) {
    result->fd = sys_open(path);        /* built in the `f` of the caller */
}
```

Passing an existing mutable local `file` to `finish(file)` relocates its
value into the by-value parameter. The parameter now owns the handle. The
caller's local is Inactive and can be initialized again, for example by
`file = open(path);`. A pointer saved to the caller's storage can still
be used to construct a new object there. The compiler may reuse that storage
for the parameter only if the program cannot observe the difference
(HUC0 specification sections 6.2 and 6.4).

### 3.4 A local that the function returns

For a marked relocatable local the compiler may build directly into a
register result, into the result address, or in its own storage first.
For a scalar whose address is taken, for example, it may need an addressable
local and then load the result. Source-level lifetime at return is the same.
For an indirect relocatable aggregate result the backend may mark the result
address `noalias`; publication of a result-derived pointer is still allowed.
Do not infer `nocapture`, or either guarantee for a non-relocatable result.

## 4. The rules beside C, C++, and Rust

The register and cleanup rows describe the naturally aligned integer records
and owners measured on the three Linux targets in section 5.1. Other
layouts and targets have their own classifications.

| Question | HUC0 | C | C++ | Rust |
|---|---|---|---|---|
| Who fixes the convention | The compiler. It is private | The platform | The platform, with the Itanium C++ ABI on these targets | The compiler. It is private, and it may change with each release |
| A structure of up to two words, with no cleanup | Registers if relocatable and register-eligible; otherwise by address | In registers | In registers | In registers |
| A structure of up to two words, with cleanup | Registers by the same rule if relocatable; otherwise by address | — | Through an address. The `trivial_abi` mark of Clang turns that off for one type | In registers |
| A three-word integer structure as an argument | The address of a parameter place that the caller filled | The caller copies it to the stack, or to a place whose address it passes | As C. With cleanup: the address of a temporary | The address of a place |
| Who ends a by-value argument | The called function | — | The caller, after the call. With `trivial_abi`: the called function | The called function |
| A move | A copy of the bytes. The source gets no cleanup | A copy of the bytes | A move constructor runs. The source stays alive, and its destructor runs later | A copy of the bytes. The source gets no cleanup |
| The place of a result | Reserved for a relocatable aggregate; independent aliases allowed for a non-relocatable result | The function's alone | The function's alone | The function's alone |
| A fresh value is built in its final place, across calls | Promised for non-relocatable values only | — | Promised since C++17, except for a value in registers | Not promised |
| A returned local is built in the caller's place | Promised for a non-relocatable local marked `[result]` | Up to the compiler | Allowed, never required | Not promised |
| `x = make();` for an owning type | The old value is ended. Then the new one is built in `x` | — | `make` builds a temporary. Then the assignment operator of the type runs | `make` runs. Then the old value is ended, and the bytes are moved in |
| Unwinding | None | None | Exceptions | A panic unwinds, or it ends the program |

- **`trivial_abi` is a mark of Clang,** and no part of the C++ standard.
  It says that a type may be moved by a copy of its bytes when it is
  passed, and that the called function ends it.
- A HUC0 owner need not opt in to register transport. Its relocatability and
  layout, not whether it has a destructor, decide the native classification.

## 5. The conventions, measured

### 5.1 How a structure travels

The probes are functions that take or return one structure. The table
shows the signature that each compiler gave each function, as its LLVM
code has it.

- **R:** in registers.
- **S:** the caller copies the bytes to the stack.
- **A:** the caller passes an address.
- **A\*:** a result address that the compiler marks as the function's
  alone.

Each cell is x86-64 / AArch64 / RISC-V 64. The HUC0 column describes
relocatable examples under section 3; it is a plan, not compiler output.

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

The table counts the places where the cleanup function is called: in
the caller, and in the called function.

| A by-value argument | Calls of its cleanup | HUC0 | C++ | C++ with `trivial_abi` | Rust |
|---|---|---|---|---|---|
| A fresh `Box` (row H4) | In the caller | 0 | 1 | 0 | 0 |
| A fresh `Box` (row H4) | In the called function | 1 | 0 | 1 | 1 |
| An existing `Text` (row T2) | In the caller | 0 | 2 | — | 0 |
| An existing `Text` (row T2) | In the called function | 1 | 0 | — | 1 |

- **In C++ the caller ends the argument.** With `trivial_abi`, in Rust,
  and in HUC0 the called function does.
- **C++ ends two objects for one moved value.** In row T2 the caller
  moves a local into the argument. It then ends the argument, and later
  the local that it moved from. HUC0 and Rust end one object.

## 6. What a call costs

Each cell counts the instructions of the caller and of each called
function of the row, on x86-64 / AArch64 / RISC-V 64. The appendix has
the HUC0 code of each row, and it names those functions.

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
a pointer, has identical counts in all three columns on every target.

H2 also measures assignment order. On x86-64 the `trivial_abi` version
opens the new file first and can tail-call `sys_close` on the old handle.
The HUC0 model keeps the path and the destination across the old handle's
cleanup, then opens the new file. The complete row takes 13 instructions
for `trivial_abi` and 17 each for HUC0 and Rust.

### 6.2 A value of three words

`Text` owns a buffer: a pointer, a length, and a capacity. It is larger
than two words, so C++, Rust, and HUC0 all pass it through an address.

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

- **T1: HUC0 builds in place.** C++ builds a temporary, runs the move
  assignment, and ends the temporary. Rust returns into a temporary,
  ends the old value, and copies.
- **T2, T3, and T4: HUC0 and Rust have the same counts.** Both pass the
  address of a place, both move by a copy of the bytes, and in both the
  called function ends the value.
- **T2: C++ is behind.** Its caller ends the argument and the local that
  it moved from (section 5.3).
- **T3: C++ is ahead.** The called function only reads, and its caller
  ends the value. In HUC0 and Rust the called function ends it, so that
  function needs a frame.
- **T4: C++ is ahead.** Its move assignment stores the new text first
  and frees the old buffer last, so that free is a jump. HUC0 and Rust
  end the old value first, and they keep their pointers across that
  cleanup.
- **T5: HUC0 is level with a C++ aggregate.** A fieldwise init builds
  the text in its field. A C++ constructor that takes the text by value
  moves it once more.
- **T6: with `[result]`, nothing is copied.** The HUC0 count is one or
  two instructions below the C++ one. The causes differ by target, and
  none of them is a rule of HUC0 or of C++ (section 9.6). With no mark
  the local is relocated at the `return`. Rust copies too.

### 6.3 The place of a result

In R1–R5 the unmarked model builds the local separately. The marked model
uses reserved result storage for each relocatable aggregate, Basic or Advanced.

| Row | Operation | HUC0, no mark | HUC0, with `[result]` | C and C++ |
|---|---|---|---|---|
| R1 | Two calls fill a value of 24 bytes | 17 / 17 / 18 | 6 / 9 / 10 | 8 / 11 / 11 |
| R2 | An early exit builds another value | 30 / 27 / 30 | 24 / 21 / 26 | 22 / 22 / 22 |
| R3 | One round of a loop that changes fields and calls a function | 7 / 8 / 8 | 7 / 8 / 8 | 7 / 7 / 7 |
| R4 | 16 numbers are computed from an input, 64 bytes | 14 / 9 / 49 | 14 / 9 / 49 | 15 / 9 / 49 |
| R5 | 4096 bytes are filled by a function in another file | 15 / 15 / 18 | 1 / 1 / 1 | 6 / 3 / 6 |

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

C++ leaves it to the compiler. This table is from a C++ program that was
built and run on x86-64. A cell also says where the local was the
caller's object:

| Type of the local | Clang `-O0` | Clang `-O2` | Clang, no elision | GCC `-O0` | GCC `-O2` | GCC, no elision |
|---|---|---|---|---|---|---|
| `int` | 1 | 1 | 1 | 1 | 1 | 1 |
| `Small` | 2 | 2 | 1 | 1 | 1 | 1 |
| `Pair` | 2 | 2 | 1 | 1 | 1 | 1 |
| `Large` | 2, the caller's object | 2, the caller's object | 1 | 2, the caller's object | 2, the caller's object | 1 |
| `Owner` | 2, the caller's object | 2, the caller's object | 1 | 2, the caller's object | 2, the caller's object | 1 |

- **`Small` has 4 bytes and `Pair` has 16:** both return in registers.
  `Large` has 64 bytes, and `Owner` has a destructor.
- **Clang and GCC differ for a value in registers,** and both are
  right. C++ allows a compiler to build the local in the caller's
  place, and it never requires that
  ([copy elision](https://eel.is/c++draft/class.copy.elision)).
- **The optimization level changes nothing here.**

## 8. Where HUC0 stands

- **Level:** the same count on each target.
- **Ahead:** fewer or equal instructions on each target, and fewer on at
  least one.
- **Behind:** the reverse.
- **Mixed:** ahead on one target, and behind on another.

Row T6 is taken with the `[result]` mark.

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
| Clang | 24.0.0git, a build of the LLVM main branch | C, C++, and the HUC0 models, on x86-64 |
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
- **C++:** the same, with `-std=c++20 -fno-exceptions -fno-rtti`. Each
  C++ function is `noexcept`, so no code for exceptions is counted.
- **Rust:** edition 2021, with `-C opt-level=2 -C panic=abort`,
  `-C codegen-units=1`, and `-C force-unwind-tables=no`. A panic ends
  the program, so no code for unwinding is counted.
- **No flag touches the frame pointer.** Each compiler keeps the default
  of the target. Clang and rustc agree on each of the three: no frame
  pointer on x86-64 and RISC-V 64, and one in each function that calls
  another on AArch64.

### 9.3 The models

- **A HUC0 function is modelled in C.** Register-eligible fields travel as
  scalars; an indirect result is passed as the first argument and the
  function returns nothing. The marked indirect-result model gives the
  address the attributes that its lifetime and access rules support.
- **A scalar is passed as a C scalar.**
- **A relocation is a copy of the structure.** The source gets no
  cleanup.
- **The cleanup is the same code in each language:** one test, and one
  call of an outside function. It is inline at each place where a value
  ends.
- **A caller and the function that it calls are in two files.** For
  Rust they are in two crates. So the compiler cannot look from one
  into the other.
- **A function of the system stands outside.** `sys_open`, `sys_close`,
  `buffer_free`, the constructor of `Text`, and similar functions are
  declared and never defined. They are not counted.
- **C++ uses the usual form of an owning type:** a move constructor that
  empties its source, a move assignment, and a destructor, all inline.
- **Rust uses a `Drop`,** inline, and functions that are never inlined.

### 9.4 What is counted

- **An instruction** is a line of the assembly text that is not empty,
  not a label, not a directive, and not a comment.
- **A cell counts the caller and each called function** that the
  appendix shows for the row.
- **Row R3 counts one round of the loop:** the instructions from the
  label that a backward branch names, to that branch.

### 9.5 Measurement procedure

The numbers were measured on 2026-12-11, on x86-64 Linux:

1. **Compile each model for each target,** to assembly text.
2. **Count the instructions of each function.**
3. **Add the caller and the called functions** of the row.
4. **For section 5.1, read the signature** that the compiler gave each
   probe in its LLVM code.
5. **For section 7, build and run** the C++ program with both
   compilers.

The original working copy keeps the script and models under
`tmp/abi-comparison/`, outside version control. In that checkout,
`python3 tmp/abi-comparison/measure.py --check` rebuilds the probes and
checks this document's tables against the measurements. Instruction counts
depend on the compiler build and flags in addition to the target ABI.
The appendix describes the HUC0 cases.

### 9.6 Limits

- **An instruction count is not a time.** It is a fair measure for a
  difference of a few instructions around a call. It says nothing about
  a cache, and a copy of 4096 bytes counts as one call.
- **The HUC0 columns are models.** A real compiler may emit other code.
  Each model is written the plain way, with no trick.
- **For an indirect result** the model passes its address first and returns
  nothing. C and C++ pass that
  address by the rule of the target, and three things follow. On x86-64
  the function must hand the address back, so its last call is no jump.
  On AArch64 the address has a register of its own, which saves an
  instruction in some rows and costs one in others. On RISC-V 64 the
  compiler makes no jump of the last call of such a function: that is a
  limit of LLVM, and no rule of the target. The models have none of
  these effects.
- **The numbers are for a call that stays a call.** A HUC0 program is
  one translation unit (HUC0 specification section 2), so its compiler
  often sees the called function. It may then inline a small function,
  or learn that the function keeps no pointer, and the convention then
  costs less or nothing. The models keep the caller and the called
  function apart, as a large function, a function value, and a virtual
  call do. For C, C++, and Rust, two files are the usual case.
- **One compiler stands for each language on each target.** The three
  compilers hold three versions of LLVM.
- **Three Linux targets are measured.** Section 5.2 shows that another
  target has other rules.
- **Exceptions are off.** With exceptions, C++ also emits cleanup code
  for the case that a call throws. HUC0 has no exceptions.
- **C++ and Rust code can be written in other ways.**

## Appendix: the HUC0 code of each row

Each block is a program of its own. Where a function is shown with no
body, its definition is left out here: it follows in the same file, or
the function comes from an imported module.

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
| Rust moves and assignment | [The Rust Reference, destructors](https://doc.rust-lang.org/reference/destructors.html) |
| The Rust convention | [The Rust Reference, external blocks](https://doc.rust-lang.org/reference/items/external-blocks.html) |
| x86-64 | [System V x86-64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI) |
| AArch64 | [Procedure Call Standard for the Arm 64-bit Architecture](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst) |
| RISC-V 64 | [RISC-V calling conventions](https://github.com/riscv-non-isa/riscv-elf-psabi-doc/blob/master/riscv-cc.adoc) |
