# HUC0 ABI reference

*An application binary interface (ABI) describes how compiled code lays
out values, passes arguments and returns results. Calls between HUC
functions use HUC0's native calling convention by default. Calls to C
and to `callconv(c)` functions use the target's C convention.*

## 1. Scope and stability

This reference describes HUC0's native ABI on **x86-64 Linux** and the
lifetime rules that apply across calls. The [language specification](huc0-specification.md)
defines what a program may observe. The native calling convention and
internal symbol names can change between HUC releases.

| Question | Where to look |
|---|---|
| How is a value represented in memory? | [Data layout](#2-data-layout) |
| Does a call use registers or an address? | [Native calling convention](#3-native-calling-convention) |
| Who owns the argument, and when may a pointer access it? | [Ownership and lifetime](#4-ownership-and-lifetime-across-calls) |
| Where is a returned local constructed? | [Result storage](#5-result-storage-and-result-locals) |
| How does a call select an implementation? | [Function values and dispatch](#6-function-values-and-virtual-dispatch) |
| Which convention applies at a C boundary? | [C interoperability](#7-c-interoperability) |
| How do these rules affect a program? | [Worked examples](#8-worked-examples) |

The [companion study](abi-comparison.md) compares generated code with
C, C++ and Rust and explains how to reproduce the measurements.

HUC0 compiles a program as [one translation unit](huc0-specification.md#2-program-structure).
Rebuild native callers and callees together. Use the target C convention
for an external interface. The [compiler architecture](../compiler-architecture.md#135-names-translation-units-and-artifacts)
describes linkage and the hosted `main` entry point. The language also
defines [GPU kernel entry points](huc0-specification.md#497-function-and-parameter-attributes)
under the target's kernel convention. HUC0 code cannot call them
directly. The x86-64 backend does not implement GPU kernels.

## 2. Data layout

HUC0 stores a value of type `T` inline in its containing object. Use
`size_of<T>()` and `align_of<T>()` for the size and required alignment on
the selected target. Use
[`offset_of<T>(.field)`](huc0-specification.md#674-target-layout-queries)
for an inline field's byte offset. HUC0 and the embedded C compiler use the same
[target description](../compiler-architecture.md#131-runtime-representation).

### 2.1 Sizes and alignments on x86-64 Linux

Both columns give bytes. These are the sizes and alignments of values
in memory. The [calling convention](#3-native-calling-convention)
determines how they travel across a call.

| Type | Size | Alignment |
|---|---:|---:|
| `bool`, `c8`, `i8`, `u8` | 1 | 1 |
| `i16`, `u16` | 2 | 2 |
| `i32`, `u32`, `f32` | 4 | 4 |
| `i64`, `u64`, `f64`, `isize`, `usize` | 8 | 8 |
| Raw data pointer, plain function value or C function pointer | 8 | 8 |
| Virtual method slot (`fn [virtual]`) | 4 | 4 |

A [closed enum](huc0-specification.md#411-closed-enums) has the size,
alignment and signedness of its declared representation. Pass and return
it as that scalar in native calls. For example, `enum Kind : u8` takes
one byte in memory. An alias adds a name without changing the bits or
adding a tag. Only named values are valid.

### 2.2 Composite values

| Construct | Layout rule |
|---|---|
| [Structure](huc0-specification.md#46-structures) | Fields follow declaration order, with target alignment and padding. |
| Empty native structure | One byte by default. Explicit alignment still determines size and array stride. |
| [Array](huc0-specification.md#472-layout) `T[N]` | Size is `N * size_of<T>()`. Alignment is `align_of<T>()`. The element stride includes the element's own padding. |
| [Base part](huc0-specification.md#4103-layout) | The base occupies offset zero. The derived fields follow it. A plain hierarchy adds no hidden pointer. |
| Virtual structure | One hidden pointer at offset zero selects the type's read-only method table. Derived structures share the pointer. Size and alignment include it. |
| [Native union](huc0-specification.md#412-native-unions) | All members start at offset zero. Round the largest size up to the union alignment. There is no implicit tag. |
| [C record or union](c-integration.md#41-type-mapping-rules) | Clang supplies the target layout, including the layout of C bit-fields. |
| [Active state](../compiler-architecture.md#134-explicit-lifetimes-and-cleanup) | Any flag needed for conditional cleanup lives outside the value. It contributes no field or padding to `T`. |

[`align` and `pack`](huc0-specification.md#495-alignment-and-packing)
control alignment and field offsets. An explicit alignment on a local
or global affects that storage alone. A structure's alignment is part
of its type. An under-aligned field may require an aligned temporary
when a call produces its value. A [bit-field](huc0-specification.md#496-bit-fields)
has no independently addressable slot.

## 3. Native calling convention

HUC0 classifies each parameter and the result by type.
A destructor alone does not change the classification. A
four-byte owner can travel in a register, while a non-relocatable
object of the same size keeps its construction address.

| Value | By-value argument | Result |
|---|---|---|
| Scalar | Scalar value | Scalar value |
| Non-relocatable aggregate | Address of the parameter's final place | Address of the caller's final destination |
| Relocatable native structure with no fields, base or virtual table pointer | No machine argument | No machine result |
| Register-eligible relocatable aggregate | One or more values in registers or on the stack | Register value or values |
| Other relocatable aggregate | Address of storage owned by the callee for this parameter | Address of reserved result storage |

### 3.1 Argument classification

Omitting the transport of an [empty structure](../../tests/execute/empty-abi.huc0)
preserves argument evaluation, construction, handover and cleanup.
The value has an address when needed. This rule applies to a whole
parameter or result and removes no fields from enclosing objects.

For other relocatable aggregates the [native classifier](../../src/huc0/Abi.cpp)
asks how the target would **return** a C record with the same fields and
layout. It makes this decision for each type independently. For an
array use a record containing one array field. Use the corresponding
union for a native union, including when nested.

For example, as the sole argument on x86-64 Linux, a structure
containing only a union of `f64` and `f32` travels in `xmm0`.
Replacing that member with an equally sized and aligned eight-byte
array changes the argument register to `rdi`. Classify using every
declared union member, independently of which one is live.

**Register allocation.** Integer and pointer arguments use `rdi`, `rsi`,
`rdx`, `rcx`, `r8` and `r9` in order. Floating-point arguments use
`xmm0` through `xmm7`. An indirect result uses the first integer
register. When a register class runs out, remaining parts of that
class go on the stack. For example, after five `i64` arguments, a
naturally aligned pair of `i64` fields uses `r9` and one stack slot.
The C convention puts the whole pair on the stack in this case.
A record of three `i64` fields travels by address.

Register preservation and stack alignment follow the
[System V x86-64 ABI](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/low-level-sys-info.tex).
The callee preserves
`rbx`, `rbp`, `r12` through `r15` and restores `rsp`. The caller aligns
the stack to at least 16 bytes immediately before the call.

**Narrow scalars.** Only the declared bits of a native argument or
result are significant. A consumer that needs a wider integer extends
it. For example, a function that accepts a `u8` and returns it as a
`u32` zero-extends the low byte. At a C boundary follow the target
classification for the complete signature (section 7). Register packing
must preserve unwritten scalar data without evaluating it.

A by-value parameter passed by address still owns its value. A parameter
declared `T*` receives a pointer value and observes the pointee. See
[section 4](#4-ownership-and-lifetime-across-calls).

### 3.2 Result classification

For a register result the caller receives the value directly, using
`rax` and then `rdx` for integer parts and `xmm0` and then `xmm1` for
floating-point parts. For an
indirect native result on x86-64 Linux, the caller passes the
[destination address](#53-storage-for-an-indirect-result) as the first
ordinary machine argument, before any receiver and other arguments.
The callee writes the result there and returns no value in registers.
In particular, it need not return the destination address in `rax`.

Direct calls, calls through native function values and virtual dispatch
all start from this signature-based convention. A caller need not see
the body or know whether it uses `[result]`. When the compiler can
rewrite every call to a private function, it may change the machine
signature or remove the call. For example, a caller can
[keep a returned field](abi-comparison.md#63-private-calls-and-inlining)
and pass only the pointer that the callee needs for cleanup.

Suppose a factory takes two `u64` arguments and passes
both to the initializer of a record containing three `u64` words.
The factory receives the destination in `rdi` and the integers in
`rsi` and `rdx`. The initializer expects its receiver and arguments in
those same registers. If no work remains after initialization, the
factory can finish with a jump to the initializer. See also the
[T6 example](abi-comparison.md#61-x86-64-linux-compiler-results).

## 4. Ownership and lifetime across calls

**Language rules.** The callee owns its by-value parameters. The
[parameter rules](huc0-specification.md#69-function-parameters) apply
regardless of how the compiler transports those parameters.

| Source of a by-value argument | Effect of binding |
|---|---|
| Existing Basic value | Copy the value. The source stays live. |
| Eligible existing Advanced value | Relocate it. The source becomes Inactive without cleanup. The parameter takes over cleanup. |
| Existing non-relocatable value | Ordinary transfer is a compile-time error. A fresh construction or an explicit `copy`, when available, can initialize a parameter. |
| Fresh value | Construct in the immediate destination. A non-relocatable value retains that address across the call. |

1. Bind each argument before starting the next, from left to right.
   An owned receiver is the first by-value parameter. A borrowed
   receiver supplies an observer.
2. At call entry, hand over all fresh relocatable arguments together.
   A later argument can still observe an earlier fresh argument before
   this point.
3. Bind the result at `return`, before destroying return-expression
   temporaries and remaining active locals. Hand over a relocatable
   result at this point.
4. The callee cleans up each parameter it still owns before it returns.
   HUC0 has no exception unwinding.

At each [handover](huc0-specification.md#62-destructive-relocation-initialization),
pointers derived from the value before handover lose permission to access
it, even if its address stays the same. They can still be copied or
compared. A pointer stored in a field that points into a separate allocation
follows that allocation's lifetime. Returning a pointer never extends
the lifetime of its pointee.

See the [worked handover cases](guidelines.md#32-a-call-hands-a-fresh-value-over)
and the [rules for relocated roots](huc0-specification.md#612-checked-use-of-relocated-roots).

**Native unions.** Use the
[member transfer table](huc0-specification.md#412-native-unions)
at each union. Register transport and indirect storage give the same
result. A bare union cannot hand over an Advanced payload. A
relocatable Advanced owner can transfer a live relocatable payload
once. No member tag, test or scan is required.

### 4.1 Indirect argument storage

The caller supplies a slot of the parameter's size and alignment.
For a relocatable by-value parameter, the callee has exclusive access
to the entire slot from call entry. A machine load within the slot can
precede the branch that decides whether a field is needed. Evaluating
an unwritten scalar in HUC0 remains
[undefined behavior](huc0-specification.md#62-destructive-relocation-initialization).

The callee can share pointers derived from the parameter with helpers.
A Basic copy leaves the original accessible.
For a relocation, the caller's vacated storage can be reused under the
[usual rules](huc0-specification.md#62-destructive-relocation-initialization).

The guarantee covers the slot itself. Pointers stored in the value may
still refer to data reached by other arguments. A non-relocatable
parameter keeps its construction address, so even the slot can have a
live alias. In the [argument test](../../tests/abi/arguments.huc0), the
constructor saves its address and the second argument passes it back.
Writing through that pointer must change the first parameter.

## 5. Result storage and result locals

### 5.1 The caller's destination

**Language rules.** A call returning a relocatable non-scalar reserves
its destination for the duration of the call. This covers structures,
arrays and unions, including imported C records. The callee can use
live parts of the result through the value under construction or
pointers derived from it. Independent access to that storage is
undefined behavior. After handover, nobody may access the result
during the callee's remaining cleanup. Scalar results reserve no
caller storage.

A non-relocatable result occupies its final place across calls.
Independent aliases may reach the object once it is live. Other
cleanups may change it. A live result must remain when the call finishes.

In a Basic assignment the old destination stays live while the right side
evaluates into a separate result. In an [Advanced assignment](huc0-specification.md#63-destroy-first-advanced-assignment)
a factory can build in the destination after cleanup. See
[the `old` examples](#82-choosing-what-a-factory-can-read).

### 5.2 Returning a named local

The [`[result]` attribute](huc0-specification.md#78-a-local-that-is-the-functions-result-result)
applies to a local of exactly the function's result type. In its scope
every `return` must name that local. It must contain a live value at
return. The mark affects the local's lifetime and placement. It leaves
the function type and calling convention unchanged.

| Returned local | Effect at return |
|---|---|
| Unmarked Basic | Copy the value. The local remains live until ordinary cleanup. |
| Unmarked relocatable Advanced | Relocate the eligible value. The local becomes Inactive without destruction. |
| Unmarked non-relocatable | Returning the named local is a compile-time error. |
| Marked relocatable, Basic or Advanced | Hand over the value and end the local without destruction before other cleanup. Its address can differ from the caller's result address. |
| Marked non-relocatable | The local is the caller's result object. Later cleanup can change it. The caller must receive a live value. |

The compiler may eliminate a copy or relocation if it preserves all
observable effects. Even a register result may need addressable local
storage during construction. [The guard example](#83-cleanup-after-return-binding)
shows why identical addresses alone cannot establish which accesses
are valid.

### 5.3 Storage for an indirect result

For an indirect native result of type `T`, the caller supplies storage
for the whole value, aligned to at least `align_of<T>()`. This obligation
also applies when forwarding a destination through another call. It is
independent of the callee's choice of result local.

For a **nonempty relocatable result**, the following guarantees hold even
when the callee builds the value elsewhere before transferring it. They
follow from the language rules for
[exclusive result storage](huc0-specification.md#62-destructive-relocation-initialization)
and [supplied storage](huc0-specification.md#67-manually-managed-storage).
A program that obeys those rules has nothing more to do.

| When | Guarantee |
|---|---|
| At entry | The caller supplies a valid, non-null pointer. All `size_of<T>()` bytes, including padding, are accessible even if the callee never builds a result. |
| Before the callee runs any user code | A non-atomic read and write-back of those same bytes must be possible without a trap, observable side effect or data race. |
| Throughout the call | The destination is reserved as in [section 5.1](#51-the-callers-destination). Independent pointers cannot access it. A helper may receive a pointer derived from the result, even through a global. |
| On return | Handover ends access by the callee before its remaining cleanup. The caller may use the result once the call finishes. |

For example, a text owner containing a pointer, length and capacity
occupies 24 bytes here. The guarantee covers those 24 bytes. The text
buffer has its own lifetime and access rules. The storage guarantee
requires no actual read, write-back or zeroing. It gives HUC code no
permission to read an unwritten scalar.

If the intended location cannot meet these conditions, use suitable
temporary storage for a relocatable result and preserve the source
rules for placing the value. For example, the
[packed record test](../../tests/execute/packed-aggregate.huc0)
receives a 40-byte record in aligned storage before copying it into
a field one byte from the start of its container.

A **non-relocatable result** requires its final address and permits
independent access once live. The exclusive access and entry write-back
guarantees above do not follow for that case.

No defined execution unwinds through a HUC frame, including at a
[C boundary](c-integration.md#65-non-local-exits). There is no exceptional
return on which the caller can observe a partially written result.
This rule leaves normal return and its cleanup obligations unchanged.

## 6. Function values and virtual dispatch

| Function value | Representation and call |
|---|---|
| Plain `fn` | A code address. The call uses its native signature. |
| `fn [callconv(c)]` | A code address. The call uses the target C convention. |
| `fn [virtual]` | A method-table slot with the size and alignment of `u32`. The caller supplies a receiver and dispatches through its table. |

The [native representation](../compiler-architecture.md#139-function-values)
encodes a virtual slot as the byte offset of the entry plus one. Zero
means null. The encoded value must be below 2³¹. The slot contains
neither a receiver nor a code address.

A call through a slot uses the receiver's hidden pointer to find the
table, then selects the entry. The caller supplies an indirect result
address before the receiver, as for a direct call. An exact method
call can select the implementation directly. See the
[dispatch rules](huc0-specification.md#4105-which-calls-dispatch),
[virtual function values](huc0-specification.md#41110-a-type-for-virtual-methods-only-fn-virtual)
and the [slot example](../../tests/execute/slots.huc0).

## 7. C interoperability

The function's calling convention determines how a call crosses the
boundary. The same C record can travel through a native HUC function
and a C function in different ways.

| Interface | Convention |
|---|---|
| A native HUC function using a C record | Classify the record under [section 3](#3-native-calling-convention). |
| A function declared in an `extern "C"` block | Use [Clang's classification](c-integration.md#51-direct-calls) of the C signature, including parameter extensions and aggregate transport. |
| A HUC-defined `callconv(c)` function | Use the [target C ABI](c-integration.md#62-c-abi-functions) from the start. Its supported signatures exclude records, unions and arrays by value. |
| A callback or exported function | A [callback](c-integration.md#63-callbacks-and-function-pointers) can be passed by address. [`export`](c-integration.md#64-exports) also makes the C name available for linking. |

A native union cannot occur in a `callconv(c)` signature, even
through a type alias or typed pointer. Native classification as a
plain union grants no C type identity.

A native enum cannot appear in a `callconv(c)` signature, including
through a type alias or typed pointer. It cannot be a variadic argument
of a C call either. Pass the representation type instead and check
incoming values before [`enum_as`](huc0-specification.md#55-casts).
An imported C enum keeps its mapped integer type.

Clang can give an empty C record size zero as an extension. HUC0
permits a pointer to it. A use requiring its object layout gets
[err-c-type](diagnostics.md#err-c-type). A forward declaration with
no visible definition still gets [err-c-incomplete](diagnostics.md#err-c-incomplete).

In the [boundary test](../../tests/abi/boundary.huc0), `Big` holds
three C `long` fields. A native call on x86-64 Linux passes pointers
to the result and the bound parameter. The separately compiled
[C function](../../tests/abi/boundary.c) `exchange` receives a stack
copy of the same record. It writes the result into caller-supplied
storage and must return that address in `rax` under the
[System V AMD64 return convention](https://www.ucw.cz/~hubicka/papers/abi/node10.html).
The native HUC0 callee has no obligation to return the address.

A C [`longjmp` across a HUC frame](c-integration.md#65-non-local-exits)
has undefined behavior. Foreign code must not unwind through HUC frames.

## 8. Worked examples

### 8.1 Returning an owner

This excerpt uses the `File` type from the
[small-value example](../../tests/abi/costs/handles.huc0). It holds
one `i32` and closes a nonnegative descriptor in `drop`.

```huc
fn open(path: c8*) -> File {
    return File(c::sys_open(path));
}

fn peek(path: c8*) -> i32 {
    let f: File = open(path);
    return c::sys_read(f.fd);
}
```

In the native convention `open` can return the field in a register.
Handover leaves `peek` responsible for the file. It binds the value
from `sys_read` before closing the descriptor. With `[norelocate]` on
`File`, `peek` instead passes the address of `f` to `open`. The
constructor sees that address.

For the relocatable type, passing an existing mutable local to
`finish(file)` by value hands cleanup to the parameter. The caller
can initialize its Inactive local again with `file = open(path);`.
A saved writable pointer to the vacated storage can construct a new
object there while the storage is valid. That operation alone does not
update the local's cleanup flag. See [ordinary relocation](huc0-specification.md#64-bitwise-relocation-of-advanced-values)
and [manual storage](huc0-specification.md#67-manually-managed-storage).

### 8.2 Choosing what a factory can read

For a relocatable Advanced `Table`, suppose `rebuild` reads the table
it receives by pointer and returns an independent replacement. Each
`old` operand runs before destination selection and cleanup.

| Assignment to a mutable local | What the factory receives | Where the call returns its result |
|---|---|---|
| `table = rebuild(old &table);` | A pointer to the destination. Reading through it during the call is undefined | The reserved destination `table` |
| `table = rebuild(&(old table));` | A pointer to the live owner moved into a hidden local | The vacated destination `table` |
| `table = (old rebuild(&table));` | A pointer to the original live table | A separate replacement, later relocated into `table` |

The first form saves only an address. The second moves the owner into
a temporary. The third finishes the entire call early. See
[what `old` saves](guidelines.md#23-check-what-old-saves).

### 8.3 Cleanup after return binding

The following program returns a non-relocatable `Record`. The guard
`stamp` saves a pointer to its field. When the guard runs, the field
belongs to the caller's live result, so the caller sees 2.

```huc
module guard;

struct [norelocate] Record {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
}

struct Stamp {
    let slot: mut i32*;
    fn [fieldwise] init(&mut self, slot: mut i32*);
    fn drop(&mut self) -> void {
        *self.slot = 2;
    }
}

fn make_record() -> Record {
    let [result] mut record: Record = Record(1);
    let stamp: Stamp = Stamp(&record.n);
    return record;
}

fn main() -> i32 {
    let r: Record = make_record();
    return r.n == 2 ? 0 : 1;
}
```

The table gives the caller's value of `r.n` for each variant. For a
Basic `Record`, remove `[norelocate]`. For a relocatable Advanced
`Record`, replace it with `[nocopy]`. The check in `main` expects the
first row.

| The returned local | The caller receives |
|---|---|
| `[result]`, non-relocatable | 2. The cleanup changes the caller's live object |
| `[result]`, relocatable (Basic or Advanced) | Undefined behavior. The store uses a pointer to the ended local. |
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

For the corresponding C++ experiment with and without copy elision,
see [observable effects of cleanup](abi-comparison.md#9-observable-effects-of-cleanup).
