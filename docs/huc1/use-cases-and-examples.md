# HUC Use Cases and Detailed Examples

Status: design guide

Applies to: the current HUC design; release 0.1 may implement only a subset

Related: [Implementation plan](../implementation-plan.md)

This guide explains what HUC is useful for and how its runtime and staging
features work together. It includes small examples of individual rules and
larger examples that resemble real applications.

The HUC1 compiler is planned. The HUC0 compiler can already run
[the standalone declarations example](../huc0/examples/declarations-and-impl.huc0).
As staging features are implemented, check each example by running it or
comparing its generated HUC0 with the expected output.

Separate source files live in [examples/](examples/):

- [Staging and generics](examples/phases.huc1)
- [Expression arguments and insertion](examples/expression-arguments.huc1)
- [Code builders, names and strings](examples/code-builders.huc1)
- [Variadic arguments, tuples and callbacks](examples/variadics.huc1)
- [Array inference](examples/array-inference.huc1)
- [Declarations, `impl`, and receivers](examples/declarations-and-impl.huc1)
- [Definition and completeness contexts](examples/completeness-contexts.huc1)
- [Abstract bases and the property queries](examples/abstract-base-queries.huc1)

## 1. Reading the examples

### 1.1 Core versus probable library APIs

The following syntax and behavior describe language rules, not library proposals:

- runtime `let`, generic `let name<T: auto>`, and compiler-only `let1`;
- isolated module compiler state with later-import-wins merging;
- `mut`;
- values stored directly and raw `T*` pointers;
- unary `&` for taking the address of any addressable data slot;
- `ptr_as` for explicit raw-pointer and integer-address casts;
- [`bit_as<T>(value)`](huc1-specification.md#583-bit-reinterpretation-and-field-offsets)
  for equal-sized numeric representations, including fixed arrays;
- closed enums, explicit aliases, `enum_as` and exhaustive `switch`
  statements, plus block-scoped labels, restricted `goto` and
  [named loop exits](huc1-specification.md#582-labels-after-preparation);
- [native unions](huc1-specification.md#584-native-unions) for
  overlapping typed storage and
  [constant initializers](huc1-specification.md#585-constant-initializers)
  for global data and links;
- `init_at` and `drop_at` for manually managed value lifetimes;
- `take place` to copy Basic values or extract and refill Advanced slots;
- fixed arrays `T[N]`, array literals, and aligned `[noinit]` byte storage;
- `[noinit]` for a local, a field, or a global that is built later;
- `size_of<T>()`, `align_of<T>()` and
  [`offset_of<T>(.field)`](huc1-specification.md#field-offsets)
  for target layout in both languages;
- `is_basic<T>()`, `is_relocatable<T>()`, `is_copyable<T>()` and
  `is_default_initializable<T>()` for type properties;
- ordinary `fn`, deferred `fn name<>()`, and parameterized `fn name<T: auto>`;
- ordinary `struct`, deferred `struct Name<>`, and parameterized `struct Name<T: auto>`;
- `if1`, `else if1`, `for1` and `while1`;
- `@` for compiler execution, `fn1` for builders and `#` to call them;
- braced code, `$` substitutions, name literals and `: { … }` for caller blocks;
- `import`, `pub import`, `import1` and the
  [compiler-supplied modules](huc1-specification.md#21-bootstrap-boundary);
- constructors named `init`;
- `copy` expressions, `copy` and `drop` methods, the `drop` statement, and
  the active flag of a local or direct field, set as `x.[active] = true;` or
  `x.[active] = false;`;
- the `[nocopy]` and `[norelocate]` type attributes, and `[fieldwise]` on
  `init` and on `copy`;
- family specialization with structural angle patterns;
- `meta::error(message)` for explicit compile-time diagnostics.

The compiler supplies the [`std` library](../../lib/std.huc1) and the
[`meta` interface](../../lib/meta.huc1). Import `std` for its public
names. Every HUC1 file can use `meta::` without an import. The examples
use `app.io`, `app.fs`, `app.text`, `app.collections`, `app.net`,
`app.result` and `app.memory` for illustrative APIs outside the bundled
library. Their allocator contracts, error types and names are provisional.

Read the [value rules](../huc0/huc0-specification.md#11-how-to-read-the-rules)
for cleanup state, lifetime and pointer permissions. The [HUC1 introduction](huc1-specification.md#11-source-levels-and-preparation)
explains selection, preparation and printing.

- A [family](huc1-specification.md#12-uniform-generic-families)
  declares binders. A request fills them with angle arguments
  and selects a specialization. A [list binder](huc1-specification.md#variadic-families)
  takes zero or more entries.
- A **program body** becomes HUC0. The compiler prepares and runs
  a **compiler body** for each compiler call.
- **Materialization** writes a compiler value as valid HUC0 source.

### 1.2 What “not achievable elsewhere” means

Other languages can often produce the same machine code using preprocessors,
macros, compiler plugins, external generators, or build scripts. This guide
does not claim that these results are possible only in HUC.

The useful distinction is:

- **Direct HUC expression:** the behavior is part of ordinary HUC syntax and
  has one specified selection, ownership, and generation model.
- **Simulation elsewhere:** comparable behavior normally needs a different
  mechanism, such as a macro language, build script, template trick, plugin, or
  convention.
- **HUC-specific rules:** HUC promises a particular combination of features
  and behavior, even when individual pieces exist elsewhere.

Notable HUC-specific combinations are:

1. One specialization model for structures, functions, builders and variables.
2. A generic `let` specialization that chooses the variable’s complete declaration,
   including a different type or mutation permission.
3. Typed compile-time conditions at module and type-body scope whose discarded
   bodies are never parsed.
4. Builders declared with `fn1` that return fragments. Insert them with
   `#` and inspect the HUC0 that the HUC0 compiler parses.
5. A generic `fn` that can supply both a program body and a compiler
   body. Prefix a call with `@` to run it in the compiler.
6. Fixed bindings and read-only pointers by default. Put `mut` on
   the name to allow reassignment or in the type to write through
   a pointer.

## 2. Use-case catalog

The examples below cover these use cases:

| Area | Use case |
|---|---|
| Runtime | Fixed-by-default local and field storage |
| Runtime | Mutable scalar, pointer slot, and pointee permissions |
| Runtime | Non-owning observation without lifetime tracking |
| Runtime | Explicit address-taking with unary `&` |
| Runtime | Deterministic cleanup at scope exit |
| Runtime | Full-expression temporary lifetimes without observer lifetime extension |
| Runtime | Consumption through an Advanced by-value parameter |
| Runtime | Advanced-containing structures and destructive relocation |
| Runtime | Ordinary copying of Basic values |
| Runtime | Explicit deep copying with `copy` expressions and `copy` methods |
| Runtime | A custom `copy` method opting a type into the Advanced category |
| Runtime | Fixed, non-overridable destructive relocation |
| Runtime | Destroy-first assignment, `old` for a part that needs the old value, and reinitialization |
| Runtime | Address-dependent values, self-pointers, and stable storage |
| Runtime | Constructor-required fixed fields |
| Runtime | Deterministic default initialization |
| Runtime | Read-only and writable methods |
| Runtime | User `drop` plus automatic reverse field cleanup |
| Runtime | Direct correspondence with common C++20 RAII value types |
| Runtime | Left-to-right calls and expressions |
| Runtime | Checked conditional relocation without a borrow checker |
| Runtime | File, socket, and graphics-resource wrappers |
| HUC1 | Global declaration selection |
| HUC1 | Compile-time selection of structure layout |
| HUC1 | Discarding code that is not valid for the selected target |
| HUC1 | Repeating declarations and statements with compile-time loops |
| HUC1 | Structure primary, partial, and full specialization |
| HUC1 | Function partial specialization |
| HUC1 | Variable specialization with different resulting types |
| HUC1 | Body-level compile-time checks and explicit diagnostics |
| HUC1 | Family argument deduction |
| HUC1 | Program calls and compiler calls |
| HUC1 | Ordinary-function calls from compiler execution, with structures, pointers, and floats |
| HUC1 | Compile-time data persisting in `let1` storage across calls |
| HUC1 | Identical floating-point results at compile time and run time |
| HUC1 | In-place construction in raw storage during compile-time execution |
| HUC1 | Turning compile-time data into runtime code with `for1` and `@` |
| HUC1 | Undefined behavior and leaks reported as compile-time errors |
| HUC1 | Compiler-only helper functions and state |
| HUC1 | Local insertion in program and compiler bodies. Module actions while preparing the program |
| Pipeline | One flattened HUC1-to-HUC0 translation unit, with module namespaces |
| Pipeline | Standalone hand-written HUC0 |
| Pipeline | LLVM IR with explicit evaluation sequencing and cleanup |
| Systems | Target-specific layouts without preprocessor directives |
| Systems | Small-buffer and pointer-shape specialization |
| Systems | Embedded register-map generation |
| Systems | Protocol packet and codec generation |
| Systems | Command and plugin registries |
| Systems | ECS component storage generation |
| Future compiler API | Reflection-driven serialization |
| Future compiler API | RPC and schema generation |
| Future compiler API | Documentation, lint, and source-query tools |

## 3. Runtime examples

These examples describe HUC0 runtime behavior. Runtime snippets without compiler
constructs, generic declarations, or family requests use HUC0 syntax. Snippets using probable
generic library spellings such as `Vector<T>` or `Result<T, E>` are HUC1
source: staging replaces each request with the name of a concrete type before the
same runtime semantics are checked by HUC0.

### 3.1 Fixed-by-default values

```huc
module examples.fixed_values;

fn calculate() -> i32 {
    let base: i32 = 40;
    let mut adjustment: i32 = 2;

    adjustment += 1;
    adjustment -= 1;

    // base += 1; // error: base is fixed
    return base + adjustment;
}
```

`let` declares storage. It does not mean the value can be changed. Use `mut`
to allow changes.

The expected result is `42`. A backend may map `base` to a C `const` local,
but the HUC rule still applies if a backend uses another representation.

### 3.2 Pointer permission layers

```huc
module examples.pointer_permissions;

struct Counter {
    let mut value: i32;

    fn init(&mut self) {
    }

    fn read(&self) -> i32 {
        return self.value;
    }

    fn increment(&mut self) -> void {
        self.value += 1;
    }
}

fn observe(counter: Counter*) -> i32 {
    return counter->read();
}

fn mutate(counter: mut Counter*) -> void {
    counter->increment();
}

fn example() -> i32 {
    let mut counter: Counter = Counter();

    let fixed_readonly: Counter* = &counter;
    let fixed_writable: mut Counter* = &counter;
    let mut reseatable_readonly: Counter* = &counter;
    let mut reseatable_writable: mut Counter* = &counter;

    mutate(fixed_writable);
    reseatable_readonly = null;
    reseatable_writable = &counter;
    mutate(reseatable_writable);

    return observe(fixed_readonly);
}
```

This returns `2`.

Important distinctions:

- `mut` inside the type controls access to the pointee.
- `mut` before the binding name controls the pointer slot.
- Taking the address of a value does not relocate it.
- None of the raw pointers keep the `Counter` alive.

Address-taking is explicit and never overloadable. Unary `&` works with any
addressable data slot, regardless of the type stored there. Variables, fields,
elements, and dereferenced storage all follow the same rule; pointer slots
are not a special case. The normal lifetime and access rules still apply.

```huc
fn inline_address_example() -> i32 {
    let mut counter: Counter = Counter();
    let observer: mut Counter* = &counter;
    observer->increment();
    return counter.read();
}
```

Unary `&` preserves pointee permission, so a fixed `Counter` would produce
`Counter*` and the writable `counter` above produces `mut Counter*`.
Unary `&` adds one pointer level when applied to a pointer slot. Prefix `&`
takes an address; binary `&` remains bitwise AND. Neither operation depends on
spacing.

Pointer slots use the same address-taking operator. Integer addresses, when
needed, use an explicit cast:

```huc
fn pointer_slot_address_example() -> void {
    let mut counter: Counter = Counter();
    let mut pointer: Counter* = &counter;
    let slot: mut Counter** = &pointer;
    let address: usize = ptr_as<usize>(slot);
    let restored: mut Counter** = ptr_as<mut Counter**>(address);
    *restored = null; // changes pointer, not counter
    // No address-taking or cast here transfers a Counter.
}
```

A function can receive `slot` directly; the integer round trip is
optional. Its integer form carries no access permissions or lifetime metadata.
Taking a fixed slot's address is also permitted, but writing actually fixed
storage remains undefined behavior after a cast. The caller is responsible
for storage lifetime, alignment, valid access, and cleanup. Pointer chains
remain ordinary non-owning pointer types.

Copying a raw pointer leaves its source unchanged, including when null. It
does not transfer or extend the pointee's lifetime.

### 3.3 Observation and consumption

```huc
module examples.consume;

struct [nocopy] FileHandle {
    let mut native: i32;

    fn init(&mut self, native: i32) : native = native {
    }

    fn valid(&self) -> bool {
        return self.native >= 0;
    }

    fn drop(&mut self) -> void {
        if (self.native >= 0) {
            probable_os_close(self.native);
            self.native = -1;
        }
    }
}

fn inspect(file: FileHandle*) -> bool {
    return file->valid();
}

fn consume(file: FileHandle) -> void {
    if (file.valid()) {
        probable_log_file(&file);
    }
} // FileHandle.drop closes the transferred handle

fn run(native: i32) -> bool {
    let mut file: FileHandle = FileHandle(native);
    let was_valid: bool = inspect(&file);
    consume(file); // file becomes inactive
    return was_valid;
}
```

`inspect(&file)` observes the value. `consume(file)` transfers the
Advanced value and its cleanup obligation. The caller's source slot requires
`mut` on the name.

Using `file` after `consume(file)` is a compile-time error. HUC does not
prevent saving the raw pointer from `inspect`, though. Using that pointer after
the source is transferred would access an empty slot, which is undefined
behavior.

### 3.4 Advanced-containing structures

Using the `FileHandle` type from the preceding example:

```huc
struct Session {
    let id: i32;
    let input: FileHandle;
    let output: FileHandle;

    fn init(&mut self, id: i32, mut input: FileHandle, mut output: FileHandle)
        : id = id,
          input = input,
          output = output,
    {
    }
}

fn run(input_handle: i32, output_handle: i32) -> void {
    let mut source: Session =
        Session(10, FileHandle(input_handle), FileHandle(output_handle));
    let destination: Session = source;
}
```

`Session` is Advanced because its fields include Advanced values.
The move ends the lifetimes of `source` and its fields without running
their cleanup. The compiler marks `source` as `Inactive`. There is no
need to clear its bytes.
At scope exit, `destination.output` is destroyed before `destination.input`.
A move from a writable direct Advanced field cancels only that
field's cleanup. Restore it before passing the whole session onward.

### 3.5 Explicit deep copy

```huc
module examples.buffer_copy;

import app.memory as memory;

struct ByteBuffer {
    let mut data: mut u8*;
    let size: usize;

    fn init(&mut self, size: usize)
        : data = memory::allocate_zeroed_bytes(size),
          size = size,
    {
    }

    fn copy(&self) -> ByteBuffer {
        let mut result: ByteBuffer = ByteBuffer(self.size);
        memory::copy_bytes(result.data, self.data, self.size);
        return result;
    }

    fn drop(&mut self) -> void {
        memory::free_raw_bytes(self.data, self.size);
    }
}

fn duplicate(source: ByteBuffer*) -> ByteBuffer {
    return copy *source;
}
```

The pointer passed to `duplicate` must designate a live buffer. The explicit
`copy` calls the `copy` method, which duplicates the bytes into independent
storage. Both buffers may then be destroyed independently. Ordinary binding
instead transfers the Advanced value without calling that method.

Copying a raw `ByteBuffer*` alone copies only its address; it neither copies
the buffer nor keeps it alive.

### 3.6 Required field initialization and defaults

```huc
module examples.configuration;

struct Configuration {
    let port: i32;
    let secure: bool;
    let mut accepted_connections: i32;
    let mut scratch: u8*;

    fn init(&mut self, port: i32, secure: bool)
        : port = port,
          secure = secure,
    {
        // accepted_connections becomes 0.
        // scratch becomes null.
    }
}

fn create() -> Configuration {
    return Configuration(443, true);
}
```

Removing either `port(port)` or `secure(secure)` is a compile-time error:
these fields are fixed and have no declaration initializers. Omitted mutable
fields receive the defaults specified by the language.

Initializer entries must appear in field declaration order and execute in
that same order.

### 3.7 User cleanup plus field cleanup

The following probable standard-library wrapper owns a native graphics object
and a heap allocation:

```huc
module examples.texture;

import app.memory as memory;

struct [nocopy] PixelBuffer {
    let mut bytes: mut u8*;
    let size: usize;

    fn init(&mut self, size: usize)
        : bytes = memory::allocate_raw_bytes(size),
          size = size,
    {
    }

    fn drop(&mut self) -> void {
        memory::free_raw_bytes(self.bytes, self.size);
        self.bytes = null;
    }
}

struct [nocopy] Texture {
    let mut gpu_id: u32;
    let staging: PixelBuffer;

    fn init(&mut self, gpu_id: u32, mut staging: PixelBuffer)
        : gpu_id = gpu_id,
          staging = staging,
    {
    }

    fn drop(&mut self) -> void {
        if (self.gpu_id != 0) {
            probable_gpu_delete_texture(self.gpu_id);
            self.gpu_id = 0;
        }
    }
}
```

When `Texture` is destroyed:

1. `Texture.drop` releases the native GPU object.
2. `staging` is destroyed.
3. `PixelBuffer.drop` releases the byte allocation.
4. Remaining fields are cleaned in reverse declaration order.

### 3.8 Custom copy, fixed relocation, and custom destruction

HUC lets a type define three lifecycle methods:

| Declaration | What it customizes |
|---|---|
| `fn init(...)` | Construction |
| `fn copy(&self) -> T` | Explicit `copy` of an Advanced structure |
| `fn drop(&mut self) -> void` | Cleanup before automatic field destruction |

[Relocation](../huc0/huc0-specification.md#64-bitwise-relocation-of-advanced-values)
moves an Advanced value's representation and ends the source lifetime.
No source `drop` or field cleanup runs. The compiler cancels cleanup
of a directly moved local, parameter or tracked field. A move through
a pointer, array index or union member leaves any cleanup due.
The program must restore a live value or prevent that cleanup.

Relocation calls no user code. Advanced assignment performs the
cleanup due on the destination before moving or copying into it.
The compiler rejects `x = x;` for an Advanced local. Through a pointer
the same overlap has undefined behavior. The compiler rejects a read
it can prove reaches an empty slot. Use `old` to evaluate an operand
before destruction, or prepare a separate replacement first.

```huc
module examples.native_lease;

struct NativeLease {
    let mut handle: i32;
    let identity: u64;

    fn init(&mut self, handle: i32, identity: u64)
        : handle = handle,
          identity = identity,
    {
    }

    fn copy(&self) -> NativeLease {
        return NativeLease(
            probable_duplicate_handle(self.handle),
            self.identity,
        );
    }

    fn drop(&mut self) -> void {
        if (self.handle >= 0) {
            probable_close_handle(self.handle);
            self.handle = -1;
        }
    }
}

fn lifecycle() -> void {
    let mut original: NativeLease = NativeLease(
        probable_open_handle(),
        1001,
    );

    let duplicate: NativeLease = copy original; // calls the copy method
    let relocated: NativeLease = original; // destructive relocation
    // original is inactive; relocated holds the original handle.

    let mut current: NativeLease = NativeLease(
        probable_open_handle(),
        2002,
    );
    current = copy duplicate; // drop current, then copy into its slot
    // current = current; // a compile-time error: current is its own source

    // Intentional self-copying makes the copy first, with `old`.
    current = (old copy current);
}
```

Declaring either a `copy` method or `drop` puts `NativeLease` in the Advanced
category. The logical copy duplicates the operating-system resource. Ordinary
binding never calls the `copy` method, and destructive relocation never calls
user code. There is no need to put `-1` in `original.handle`.
The move ends the source lifetime and cancels its cleanup.

A conventional C++20 counterpart expresses resource ownership through its
special members, with different assignment ordering and self-alias handling:

```cpp
class NativeLease {
public:
    NativeLease(int handle, std::uint64_t identity)
        : handle_(handle), identity_(identity) {}

    NativeLease(const NativeLease& source)
        : handle_(probable_duplicate_handle(source.handle_)),
          identity_(source.identity_) {}

    NativeLease& operator=(const NativeLease& source) {
        if (this != &source) {
            NativeLease temporary(source);
            *this = std::move(temporary);
        }
        return *this;
    }

    NativeLease(NativeLease&& source) noexcept
        : handle_(std::exchange(source.handle_, -1)),
          identity_(source.identity_) {}

    NativeLease& operator=(NativeLease&& source) noexcept {
        if (this != &source) {
            close();
            handle_ = std::exchange(source.handle_, -1);
            identity_ = source.identity_;
        }
        return *this;
    }

    ~NativeLease() {
        close();
    }

private:
    void close() noexcept {
        if (handle_ >= 0) {
            probable_close_handle(handle_);
            handle_ = -1;
        }
    }

    int handle_;
    std::uint64_t identity_;
};

NativeLease original(probable_open_handle(), 1001);
NativeLease duplicate = original;
NativeLease moved = std::move(original);
```

The HUC and C++ values have comparable resource-ownership outcomes, explicit
deep copying, and deterministic cleanup, but the lifetime models differ.
A C++ move constructor constructs a destination while leaving a live source
whose destructor will run later; the example must therefore exchange the
source handle with `-1`. HUC destructive relocation ends the source lifetime
and skips source cleanup. Using this directly transferred local again before
reinitializing it is a compile-time error. Access through a raw pointer or an
untyped address is still unchecked and is undefined when it accesses the
missing value.

The C++ assignment above duplicates before closing the old resource and guards
self-assignment. HUC drops before cloning. For a local, a right side that
uses its own destination is a compile-time error, and through a pointer
same-storage Advanced assignment is undefined. Mark the part that needs the
old value with `old`, or the whole right side when the new value needs the
old one to remain alive during construction.

HUC makes the potentially expensive copy explicit and fixes relocation
behavior instead of selecting user code through C++ value categories. The
detailed comparison, including parameters, returns, resource-managing values,
assignment, unchecked self-aliasing, and a complete image type, is in
[Value Semantics and Special Operations](../huc0/value-semantics.md).

### 3.9 Address stability, self-pointers, and containers

Fixed destructive relocation deliberately has no callback that can repair a
value after its address changes. This matters for:

- a structure that stores its own address in one of its fields;
- an intrusive node referenced by address from neighboring nodes;
- an object registered as callback user data in a C API;
- a native object whose ABI requires a stable address.

Mark such a type `[norelocate]`. It is Advanced, so it is never implicitly
copied, and every relocation of it is a compile-time error. Its constructor
can then safely establish a self-pointer:

```huc
module examples.address_dependent;

struct [norelocate] SelfIndexed {
    let mut self_pointer: SelfIndexed*;
    let key: u64;

    fn init(&mut self, key: u64)
        : self_pointer = null,
          key = key,
    {
        self.self_pointer = &self;
    }

    fn read_key_through_self(&self) -> u64 {
        return self.self_pointer->key;
    }
}

fn make_indexed(key: u64) -> SelfIndexed {
    return SelfIndexed(key); // built in the caller's result slot
}

fn stable_local() -> u64 {
    let original: SelfIndexed = make_indexed(42);
    let observer: SelfIndexed* = &original;
    return observer->read_key_through_self();
}
```

Direct results still build in their final slot, so factories, array literals,
and `?:` arms work. The value stays at its construction address until cleanup.
A pointer does not keep it alive, so observers must not be used after that
lifetime ends. Relocating it is rejected:

```huc
let mut original: SelfIndexed = SelfIndexed(42);
let relocated: SelfIndexed = original; // error: SelfIndexed is never relocated
```

Without `[norelocate]`, the compiler would accept that relocation. Bitwise
relocation preserves the raw pointer field; it cannot know that this pointer
was meant to equal the object's current address, so dereferencing it later is
undefined behavior.

A contiguous `Vector<SelfIndexed>` cannot grow, erase, compact, or sort by
relocating elements. A library can reject such element types with
`is_relocatable<T>()`, or use stable-address storage.

Contiguous containers manage backing storage and initialized element ranges
explicitly, including preventing cleanup of retired source slots. They can
extract an Advanced element with `let mut value: T = *(data + index);` through
a `mut T*`, then update their bookkeeping to exclude that empty slot from
cleanup. Extraction does not clear the source bytes or change the pointer
address. The returned value takes responsibility for the resource.

A move through a pointer or index leaves cleanup due. Rebuild the
slot with `init_at` or exclude it from the container's live range.
In contrast, a direct move from `request.body` cancels that field's
cleanup. `request.body = Buffer();` builds a replacement in place.

`drop_at(pointer)` destroys a live Advanced element without freeing
storage. For Basic elements it evaluates the pointer once and leaves
the value live. Both intrinsics require `mut T*` and leave container
bookkeeping to the program.

`take place` is useful when a source slot must remain live. For an Advanced
`T`, it extracts the old value and constructs `T()` directly in that slot.
For Basic values it simply copies, leaving the source unchanged:

```huc
let body: Buffer = take request.body; // writable field now holds Buffer()
let packet: Packet = take packets[index]; // needs Packet()
let address: Packet* = take pointer; // Basic: pointer is unchanged
```

A direct move from an indexed Advanced element cannot be repaired by
ordinary assignment. It would try to destroy the empty slot.
See [the standalone extraction and take example](../huc0/examples/take-and-extraction.huc0).

A future custom relocation hook should be considered only if real
address-repair cases justify changing the fixed-transfer model.

### 3.9a Raw storage for containers

The core storage operations do not need a default or empty value of the
element type. This optional value uses the `File` type from the
value-semantics examples; `File(handle)` constructs one live file wrapper:

```huc
struct [nocopy] OptionalFile {
    let [align(align_of<File>()), noinit] mut storage: u8[size_of<File>()];
    let mut present: bool;

    fn init(&mut self) {
        // storage has no live File; present starts false.
    }

    fn set(&mut self, mut value: File) -> void {
        let slot: mut File* = ptr_as<mut File*>(&self.storage[0]);
        if (self.present) {
            self.present = false;
            drop_at(slot);
        }
        init_at(slot, value);
        self.present = true;
    }

    // Precondition: present is true.
    fn remove(&mut self) -> File {
        let mut result: File = *ptr_as<mut File*>(&self.storage[0]);
        self.present = false;
        return result;
    }

    fn drop(&mut self) -> void {
        if (self.present) {
            self.present = false;
            drop_at(ptr_as<mut File*>(&self.storage[0]));
        }
    }
}
```

Automatic cleanup of `storage` never repeats payload cleanup. Relocating the
optional transfers the flag and storage together. An empty optional never
constructs or destroys a `File`. A larger container uses a count rather
than a presence flag and reserves several slots. The bytes track neither
flag nor count. They are Basic; `OptionalFile` is Advanced, and `[nocopy]`
prevents duplicating the storage bytes instead of the managed payload.

This pop operation requires a relocatable element type. A Basic source
remains live after binding; a relocated Advanced source slot becomes empty.
`init_at` can reuse either slot, so popping needs no category branch:

```huc
// data points to length live, manually managed values; length > 0.
// length points to separate writable bookkeeping, outside the element region.
fn pop_last<T: auto>(data: mut T*, length: mut usize*) -> T {
    let last: usize = *length - 1;
    let slot: mut T* = data + last;
    let mut result: T = *slot;
    *length = last;
    return result;
}
```

The same pattern works when growing a vector into a distinct allocation:
`init_at(new_data + index, *(old_data + index))`. After transferring the
live prefix, free the old allocation without destroying the empty source slots.
Copied Basic sources need no cleanup. Allocators must honor `align_of<T>()`,
and `capacity * size_of<T>()` needs an overflow check. Zero capacity can use
null; avoid pointer arithmetic on it.

For compiler evaluation, `meta::deallocate` rejects any live Advanced
value, even inside byte storage or a union. Release ends the remaining
Basic lifetimes without invoking cleanup.

See
[the complete raw-storage contract](../huc0/huc0-specification.md#675-byte-arrays-as-object-storage)
and the [standalone byte-array example](../huc0/examples/arrays.huc0).

### 3.9b Conditional observation

These are alternatives, with `first` and `second` initially live Advanced
locals declared with `mut` on the name:

```huc
(condition ? first : second).size(); // transfers and destroys the selected value
// Later use of either original local is rejected: its state is MaybeActive.
```

For observation, select pointers or select the results of the calls:

```huc
(condition ? &first : &second)->size(); // preserves both values
condition ? first.size() : second.size(); // preserves both; one call runs
```

The conditional always produces a value. Pointer results copy their address;
Advanced results transfer ownership. No lifetime is extended by either form.

### 3.10 Left-to-right evaluation

```huc
module examples.order;

let mut trace: i32;

fn next(digit: i32) -> i32 {
    trace = trace * 10 + digit;
    return digit;
}

fn combine(a: i32, b: i32, c: i32) -> i32 {
    return a * 100 + b * 10 + c;
}

fn run() -> i32 {
    trace = 0;
    let result: i32 = combine(next(1), next(2), next(3));

    if (trace != 123) {
        return -1;
    }

    return result;
}
```

HUC requires both `trace` and `result` to become `123`. LLVM lowering must
emit the three calls in order before calling `combine`.

Illustrative LLVM IR inside the caller (symbol names shortened):

```llvm
%arg0 = call i32 @next(i32 1)
%arg1 = call i32 @next(i32 2)
%arg2 = call i32 @next(i32 3)
%result = call i32 @combine(i32 %arg0, i32 %arg1, i32 %arg2)
```

### 3.11 Copy before a move in one call

```huc
module examples.copy_then_transfer;

struct Item {
    let value: i32;

    fn init(&mut self, value: i32) : value = value {
    }

    fn copy(&self) -> Item {
        return Item(self.value);
    }
}

fn combine(first: Item, second: Item) -> i32 {
    return first.value + second.value;
}

fn run() -> i32 {
    let mut item: Item = Item(7);
    return combine(copy item, item);
}
```

The result is `14`. The first argument copies the value before the second
argument transfers it. `combine(item, item)` and `combine(item, copy item)` are
compile-time errors: the first binding leaves `item` inactive before the
second argument names it. There is no implicit empty value after transfer.

### 3.12 Conditional relocation is checked

```huc
module examples.conditional_relocation;

struct [nocopy] Job {
    let id: i32;
    fn init(&mut self, id: i32) : id = id {}

    fn drop(&mut self) -> void {
        probable_finish_job(self.id);
    }
}

fn consume(job: Job) -> void {
}

fn run(transfer: bool) -> i32 {
    let mut job: Job = Job(9);

    if (transfer) {
        consume(job);
        return 0; // job is inactive, so no second cleanup
    }

    return job.id; // this path still has an active job
}
```

Every path that reaches `return job.id` still holds an active `job`, because
the transferring path has already returned. The compiler accepts this.
Without the early return, `job` would be MaybeActive after the `if`, and
reading it there is a compile-time error rather than undefined behavior:

```huc
fn run_incorrectly(transfer: bool) -> i32 {
    let mut job: Job = Job(9);

    if (transfer) {
        consume(job);
    }

    return job.id; // error: job is MaybeActive here
}
```

The automatic state check does not connect separate conditions.
It considers both outcomes even if other reasoning could prove that
`transfer` is false. Adding a separate `if (!transfer)` around the read is
therefore not enough; use the `else` branch of the original `if`, return from
the transferring branch, or reinitialize `job` there. Each option makes the
active paths clear without proving relationships between conditions.
The compiler still arranges exactly-once cleanup, using control-flow knowledge
or the active flag, kept at run time, when necessary.

### 3.12.1 Temporary views and expression boundaries

Assume `make_text()` returns an owning Advanced `Text`, and `view()` returns
a non-owning `View` into its characters:

```huc
print(make_text().view()); // temporary Text survives print, then is destroyed

let view: View = make_text().view(); // Text is destroyed at this semicolon
print(view); // invalid: view no longer refers to live text
```

A view does not keep its source alive. Name the owning value when the view
must remain usable across statements:

```huc
let text: Text = make_text();
let view: View = text.view();
print(view); // valid while text remains alive and unchanged
```

The whole call expression, not each argument or nested call, is the lifetime
boundary for its unconsumed temporaries. A condition's temporaries are instead
destroyed before its branch or loop body starts. Transferred values follow
their destination lifetimes; the caller does not destroy a transferred
temporary again at the semicolon. See
[temporary lifetime rules](../huc0/value-semantics.md#91-when-temporary-values-are-destroyed).

### 3.13 Probable file-processing application

This larger example uses illustrative standard-library APIs:

```huc
module examples.copy_file;

import app.fs as fs;
import app.io as io;
import app.result as result;
import app.text as text;

struct CopyStats {
    let mut bytes: usize;
    let mut chunks: usize;

    fn init(&mut self) {
    }

    fn add(&mut self, count: usize) -> void {
        self.bytes += count;
        self.chunks += 1;
    }
}

fn copy_stream(mut input: fs::Reader, mut output: fs::Writer)
    -> result::Result<CopyStats, fs::Error> {
    let mut stats: CopyStats = CopyStats();
    let mut buffer: fs::Buffer = fs::Buffer(64 * 1024);

    while (true) {
        let mut count: result::Result<usize, fs::Error> =
            input.read(buffer.writable_bytes());

        if (count.is_error()) {
            return result::Result<CopyStats, fs::Error>::error(
                count.take_error(),
            );
        }

        if (count.value() == 0) {
            break;
        }

        let mut written: result::Result<void, fs::Error> =
            output.write_all(buffer.bytes(0, count.value()));

        if (written.is_error()) {
            return result::Result<CopyStats, fs::Error>::error(
                written.take_error(),
            );
        }

        stats.add(count.value());
    }

    return result::Result<CopyStats, fs::Error>::value(stats);
}

fn run(mut source: text::Text, mut destination: text::Text) -> i32 {
    let mut opened_input: result::Result<fs::Reader, fs::Error> =
        fs::open_reader(source);

    if (opened_input.is_error()) {
        io::error_line(opened_input.error().message());
        return 1;
    }

    let mut input: fs::Reader = opened_input.take_value();

    let mut opened_output: result::Result<fs::Writer, fs::Error> =
        fs::create_writer(destination);

    if (opened_output.is_error()) {
        io::error_line(opened_output.error().message());
        return 1;
    }

    let mut output: fs::Writer = opened_output.take_value();
    let copied: result::Result<CopyStats, fs::Error> =
        copy_stream(input, output);

    if (copied.is_error()) {
        io::error_line(copied.error().message());
        return 1;
    }

    io::print("copied ");
    io::print(copied.value().bytes);
    io::print(" bytes in ");
    io::print(copied.value().chunks);
    io::print_line(" chunks");
    return 0;
}
```

The standard-library API is not settled, but the intended value behavior is:

- `open_reader` returns a result containing an Advanced stream value.
- `copy_stream` consumes both stream values.
- Early returns run all cleanups due on that path.
- Buffers and errors follow the same value rules.

These result-extraction methods must maintain their payload tag.
Extraction through a pointer leaves cleanup due. For a direct field
of a borrowed receiver, restore the field before return, or use
`take` when a default replacement suits the representation.

## 4. HUC1 control-flow examples

### 4.1 Global declaration selection

```huc
module examples.platform_clock;

let1 use_monotonic_clock: bool = true;

if1 (use_monotonic_clock) {
    fn platform_ticks() -> u64 {
        return probable_monotonic_ticks();
    }
} else {
    fn platform_ticks() -> u64 {
        return probable_wall_clock_ticks();
    }
}
```

Generated HUC0:

```huc
module examples.platform_clock;

fn platform_ticks() -> u64 {
    return probable_monotonic_ticks();
}
```

The selected declaration is a normal HUC0 function. No conditional exists at
runtime.

### 4.2 Type-layout selection

```huc
module examples.packet_header;

let1 compact_header: bool = true;

struct PacketHeader {
    let kind: u16;

    if1 (compact_header) {
        let length: u16;
    } else {
        let length: u64;
        let checksum: u32;
    }

    fn init(&mut self,
        kind: u16,
        length: if1 (compact_header) u16 else u64,
    ) : kind = kind,
        length = length,
    {
        if1 (!compact_header) {
            self.checksum = 0;
        }
    }
}
```

The parameter-level `if1` shorthand shown above is a possible future grammar
extension and is not part of the initial grammar. The initial form should use
two selected constructor declarations:

```huc
struct PacketHeader {
    let kind: u16;

    if1 (compact_header) {
        let length: u16;

        fn init(&mut self, kind: u16, length: u16)
            : kind = kind,
              length = length,
        {
        }
    } else {
        let length: u64;
        let mut checksum: u32;

        fn init(&mut self, kind: u16, length: u64)
            : kind = kind,
              length = length,
        {
        }
    }
}
```

For the compact layout, the printer puts the constructor body in an `impl`.

```huc
struct PacketHeader {
    let kind: u16;
    let length: u16;

    fn init(&mut self, kind: u16, length: u16);
}

impl PacketHeader {
    fn init(&mut self, kind: u16, length: u16)
        : kind = kind,
          length = length,
    {
    }
}
```

This is useful for protocol versions, embedded targets, optional debugging
fields, and architecture-dependent layouts.

#### 4.2.1 Checking a layout and reserving storage

Use `let1` for target values and `meta::error` for a layout
requirement. Query the size of the entire array so the target
layout must fit before the byte count is used.

```huc
module examples.storage;

struct Entry {
    let mut tag: u8;
    let mut value: u32;
}

let1 count: usize = 256;
let1 bytes: usize = size_of<Entry[count]>();

if1 (offset_of<Entry>(.value) != 4) {
    @meta::error("Entry.value must start at byte 4");
}

let [align(align_of<Entry>())] mut storage: u8[bytes];
let byte_count: usize = bytes;
let field_offset: usize = offset_of<Entry>(.value);
```

With an eight-byte `Entry`, alignment four and `value` at byte
four, the last three declarations print as follows.

```huc
let [align(4)] mut storage: u8[2048];
let byte_count: usize = 2048;
let field_offset: usize = offset_of<Entry>(.value);
```

The buffer constructs no `Entry`. Keep `byte_count` only if a
runtime object is needed, for example to take its address. The
ordinary [layout query](huc1-specification.md#field-offsets)
keeps its field path. For an indexed offset, add the containing
field's offset, the index times the element stride and the
element field's offset.

A generator can also expand a sparse table into a full literal
in element order. For a pointer into that table, preserve
`&table[3].value` so the HUC0 compiler can check the path
and emit the [relocation](../huc0/huc0-specification.md#223-constant-initializers).

### 4.3 An opaque discarded branch

```huc
module examples.opaque_branch;

let1 building_linux: bool = true;

if1 (building_linux) {
    fn platform_name() -> c8* {
        return "linux";
    }
} else {
    the skipped branch is deliberately not valid HUC !!!
    future_windows_syntax {
        tokens that the current parser does not understand;
    }
}
```

The HUC parser never sees the `else` contents. A delimiter scanner only finds
the matching brace. Unlike `if constexpr`-style discarding, this skips parsing
the body itself. Traditional textual preprocessors can also skip text that is
not valid language syntax.

If `building_linux` becomes false, the selected body is parsed and compilation
fails until it is replaced with valid HUC.

### 4.4 Module-scope `while1`

```huc
module examples.generated_probes;

let1 mut index: usize = 0;

while1 (index < 2) {
    if1 (index == 0) {
        fn generated_probe_zero() -> i32 {
            return 10;
        }
    } else {
        fn generated_probe_one() -> i32 {
            return 20;
        }
    }

    index += 1;
}
```

Generated HUC0:

```huc
module examples.generated_probes;

fn generated_probe_zero() -> i32 {
    return 10;
}

fn generated_probe_one() -> i32 {
    return 20;
}
```

The loop runs only at compile time. Its body may execute compiler statements
such as `index += 1` while producing runtime module declarations.

### 4.5 `for1` over a list

[`meta::Args`](huc1-specification.md#variadic-families) binds the
entries after the leading angle arguments. A `for1` can use each
entry as a constant. Here the addition requires a value.

```huc
module examples.sum_constants;

fn sum_constants<Values: meta::Args>() -> i32 {
    let mut total: i32 = 0;
    for1 (let1 mut i: usize = 0; i < Values.size(); i += 1) {
        total += Values[i];
    }
    return total;
}

fn run() -> i32 {
    return sum_constants<10, 20, 12>();
}
```

The program calls one function. The printer writes the three
additions directly. A call to `sum_constants<>()` would request
a second function with no additions, returning zero.

```huc
module examples.sum_constants;

// fn sum_constants<10, 20, 12>() -> i32
fn __huc_sum_constants_10_20_12() -> i32;

fn run() -> i32 {
    return __huc_sum_constants_10_20_12();
}

// fn sum_constants<10, 20, 12>() -> i32
fn __huc_sum_constants_10_20_12() -> i32 {
    let mut total: i32 = 0;
    total += 10;
    total += 20;
    total += 12;
    return total;
}
```

A list that supplies parameters holds their **types**. With the
[`is_same` family](huc1-specification.md#specialization-patterns)
and the declarations from `<stdio.h>` visible, the same loop can
choose a different operation at each position.

```huc
fn print_all<Types: meta::Args>(args: Types) -> void {
    for1 (let1 mut i: usize = 0; i < Types.size(); i += 1) {
        if1 (is_same<Types[i], c8*>()) {
            c::fputs(args[i], c::stdout);
        } else if1 (is_same<Types[i], i32>()) {
            c::printf("%d", args[i]);
        } else if1 (is_same<Types[i], u32>()) {
            c::printf("%u", args[i]);
        } else {
            @meta::error("print_all expects a c8*, i32 or u32");
        }
    }
}
```

For `count: i32`, `print_all("orders: ", count, "\n")` selects
this concrete function. HUC0 sees three ordinary parameters.

```huc
// fn print_all<c8*, i32, c8*>(args_0: c8*, args_1: i32, args_2: c8*) -> void
fn __huc_print_all_c8ptr_i32_c8ptr(
    args_0: c8*, args_1: i32, args_2: c8*
) -> void {
    c::fputs(args_0, c::stdout);
    c::printf("%d", args_1);
    c::fputs(args_2, c::stdout);
}
```

`print_all()` selects an empty function. A [list binder](huc1-specification.md#deducing-a-list)
is either supplied completely or deduced completely.

```huc
print_all<c8*, u32>("n", 5, "\n");      // Error. Two entries for three operands.
print_all<c8*, u32, c8*>("n", 5, "\n");
print_all("n", 5u32, "\n");
```

The last two calls select the same function. When forwarding
`args: Types`, write `print_all(args, "\n")` or
`print_all<Types, c8*>(args, "\n")` to append a newline for any
list length. In `print_all<Types>(args, "\n")` a nonempty `Types`
already accounts for every entry, leaving the newline unmatched.

#### 4.5.1 Factory functions

A generic function can infer the type of a structure it returns.
Use a lower-case name such as `signal` for a factory and `Signal`
for the type. This is a naming convention. Both follow ordinary
lookup. Here `Tuple` and `Signal` are the types in
[variadics.huc1](examples/variadics.huc1).

```huc
fn pack<Types: meta::Args>(mut args: Types) -> Tuple<Types> {
    return Tuple<Types>(args);
}

fn signal<Types: meta::Args>(slot: fn(Types) -> void) -> Signal<Types> {
    return Signal<Types>(slot);
}
```

Give both factories the same callback.

```huc
let on_event: fn(i32, bool) -> void = record;
let wrapped: auto = pack(on_event);
let changed: auto = signal(on_event);
```

| Call | What the parameter matches | Result |
|---|---|---|
| `pack(on_event)` | One value, the callback | `Tuple<fn(i32, bool) -> void>` |
| `signal(on_event)` | The two parameter types in the callback signature | `Signal<i32, bool>` |

A callback can itself be a specialization. In the same example,
`on_tick` takes a tick number and a list of pointers.

```huc
let clock: auto = signal(on_tick<>);
clock.emit(7);
```

Expanding `on_tick<>` leaves only `tick: u32`. With no remaining
[permission choice](huc1-specification.md#5136-the-name-as-a-function-value)
the callback has type `fn(u32) -> void`, so `signal` deduces
`Signal<u32>`. With two entries, supply the permissions explicitly.

```huc
let handler: fn(u32, mut i32*, bool*) -> void = on_tick<i32, bool>;
```

Each factory names a structure specialization before calling its init.
Changing a structure's inits cannot change deduction. A call can
still fail if the selected type has no matching init.

**Construction in place.** Suppose `Pin` stores its own address
and is marked `[norelocate]`. In `pack(Pin(42))` the parameter is
its final place. Transferring it to the tuple field would give
[err-nonrelocatable](../huc0/diagnostics.md#err-nonrelocatable).
The [`collect` builder](huc1-specification.md#substitutions)
captures the original operand. For `#collect(.p, Pin(42));` the
printer can omit the grouping around the constructor call. Using
`Tuple_Pin` as the concrete name for `Tuple<Pin>` gives this HUC0.

```huc
let p: Tuple_Pin = Tuple_Pin(Pin(42));
```

The [fieldwise init](huc1-specification.md#5151-the-inits) builds
the `Pin` directly in `p.item0`. For an expression write
`Tuple<Pin>(Pin(42))`. A factory can also take the integer and
construct the `Pin` in the field itself.

#### 4.5.2 One pointer per output

A tuple supplies the types for the destinations. Each `*` on
[`Types`](huc1-specification.md#pointers-to-list-entries) adds
a pointer level to every entry.

```huc
fn unpack<Types: meta::Args>(
    src: Tuple<Types>*,
    outputs: mut Types*,
) -> void {
    for1 (let1 mut i: usize = 0; i < Types.size(); i += 1) {
        #meta::local { *outputs[$i] = copy src->item$i; }
    }
}
```

For `row: Tuple<i32, bool>`, `unpack(&row, &count, &ready)` needs
`count: i32` and `ready: bool`, both mutable. The first parameter
after `src` has type `mut i32*`. Its list entry is `i32`.
Use separate live objects for the tuple and each destination.
Each field must support copying. For `Tuple<>` call `unpack(&row)`.

See [variadics.huc1](examples/variadics.huc1) for a builder that
maps an overloaded function over the inputs before calling `unpack`.

### 4.6 Module-local compiler state

A module may change an imported `let1 mut` without changing the dependency
itself. Each dependency is processed independently; its finished state is
merged into its importer. Later imported values win for the same object,
including unchanged inherited values.

```huc
module options.defaults;

pub let1 mut checks: bool = true;
```

```huc
module options.fast;

pub import options.defaults;

defaults::checks = false;
pub let1 selected: bool = defaults::checks; // false in this module.
```

The defaults module still has `checks == true`. A parent importing
`options.fast` receives false; if it then directly imports `options.defaults`,
the later true wins. Neither module is processed again.

Pointers, structures, and allocations follow the same state-isolation rule.
There is no separate configuration keyword. The
[single-document walkthrough](compilation-model.md#87-one-walkthrough-values-objects-and-pointers)
shows a diamond import, aliases, whole-object replacement, and compiler calls.

## 5. Family specialization examples

### 5.1 Structure primary, partial, and full specialization

```huc
module examples.storage;

struct Storage<T: auto> {
    let value: T;

    fn init(&mut self, mut value: T) : value = value {
    }

    fn get(&self) -> T* {
        return &self.value;
    }
}

struct Storage<T: auto><T*> {
    let value: T*;

    fn init(&mut self, value: T*) : value = value {
    }

    fn get(&self) -> T* {
        return self.value;
    }
}

struct Storage<><u8> {
    let value: u8;

    fn init(&mut self, value: u8) : value = value {
    }

    fn get(&self) -> u8 {
        return self.value;
    }

    fn hexadecimal_digit(&self) -> c8 {
        if (self.value < 10) {
            return as<c8>('0' + self.value);
        }
        return as<c8>('a' + self.value - 10);
    }
}
```

Requests:

```huc
let number: Storage<i32> = Storage<i32>(42); // primary
let pointer: Storage<i32*> = Storage<i32*>(null); // partial
let byte: Storage<u8> = Storage<u8>(15); // full
```

The full specialization wins over the primary for `u8`; the pointer pattern
wins for every raw-pointer type.

### 5.2 Structural selection and body-level conditions

This example uses fixed arrays. `N` must be positive; a zero-capacity design
would need a specialization with no array field.

```huc
struct Buffer<T: auto, N: usize> {
    let mut values: T[N];
    let mut used: usize;

    fn init(&mut self) {
    }
}

struct Buffer<T: auto, N: usize><T*, N> {
    let mut values: T*[N];
    if1 (N <= 16) {
        let mut used: u8;
    } else {
        let mut used: usize;
    }

    fn init(&mut self) {
    }
}
```

The pointer pattern selects this partial specialization for every capacity.
Inside it, `if1` chooses a smaller counter for small capacities. For larger
capacities, the specialization uses its own `else` branch; it does not fall
back to the primary. Selection never depends on a body's conditions.

To reject a request instead, use an explicit compile-time error:

```huc
fn bounded_count<Count: usize>() -> usize {
    if1 (Count > 64) {
        @meta::error("bounded_count requires Count <= 64");
    }
    return Count;
}
```

`bounded_count<8>()` is valid. Requesting `bounded_count<100>()`, at runtime
or through `@`, reports that message with the request and specialization
chain. The failure does not cause another specialization to be tried. The
same operation works in selected structure and variable-family bodies.

#### 5.2.1 Selecting by type without evaluating an operand

Suppose `kind<T: auto>()` has a specialization for `i32`, and
`next()` returns `i32`. Inside a function,
`kind<type_of(next())>()` selects that specialization from the
declared result without calling `next`. Passing `next()` to an
[ordinary overload](huc1-specification.md#57-non-generic-overloads)
evaluates the argument. Explicit angle arguments and `@` inside
[`type_of`](huc1-specification.md#514-type_of) still run during
preparation.

### 5.3 Function partial specialization

```huc
module examples.hash;

fn hash_value<T: auto>(value: T) -> u64 {
    return probable_hash_bytes(&value, size_of<T>());
}

fn hash_value<T: auto><T*>(value: T*) -> u64 {
    if (!value) {
        return 0;
    }

    return probable_hash_bytes(value, size_of<T>());
}

fn run(value: i32, pointer: i32*) -> u64 {
    let first: u64 = hash_value(value); // T deduced as i32
    let second: u64 = hash_value(pointer); // pointer partial selected
    return first ^ second;
}
```

[C++ does not permit partial specialization of function templates
directly](https://eel.is/c++draft/temp.spec.partial); overloading is normally
used instead. HUC deliberately uses the same declared family-specialization
model for generic `fn` and generic `struct`.

### 5.4 Generic variables with different result types

```huc
module examples.specialized_slot;

struct Widget {
    let id: i32;
    fn init(&mut self, id: i32) : id = id {}
}

fn run() -> i32 {
    let slot<T: auto> {
        let slot: T = T();
    }

    let slot<T: auto><T*> {
        let mut slot: T* = null;
    }

    let slot<><Widget> {
        let [align(16)] mut slot: Widget = Widget(99);
    }

    let first: i32 = slot<i32>;
    let second: Widget* = slot<Widget*>;
    let third: i32 = slot<Widget>.id;

    if (second) {
        return -1;
    }

    return first + third;
}
```

Illustrative HUC0 at the family declaration site:

```huc
let __huc_slot_i32: i32 = i32();
let mut __huc_slot_Widget_ptr: Widget* = null;
let [align(16)] mut __huc_slot_Widget: Widget = Widget(99);

let first: i32 = __huc_slot_i32;
let second: Widget* = __huc_slot_Widget_ptr;
let third: i32 = __huc_slot_Widget.id;
```

The same family name can produce:

- an `i32`;
- a raw `Widget*`;
- a writable `Widget`.

Every primary, partial specialization, and full specialization uses the same
block form. The outer header names the family and its parameters or pattern;
it has no attributes or `mut` on the name. The same-name inner declaration
supplies all variable properties, including the `Widget` instance's alignment
above. An empty-binder primary also keeps the block:

```huc
let counter<> {
    let [align(64)] mut counter: u64 = 0;
}

fn increment() -> void {
    counter<> += 1;
}
```

This is one of HUC’s most unusual direct facilities. C++ variable templates can
also be explicitly/partially specialized, but HUC integrates the selected
`let` declaration, mutation permissions, compile-time control flow, and HUC0
materialization into the same numbered model.

### 5.5 Generic variables selecting mutability

```huc
fn configure(writable: bool) -> void {
    let setting<Writable: bool> {
        if1 (Writable) {
            let mut setting: i32;
        } else {
            let setting: i32 = 7;
        }
    }

    if1 (writable) {
        setting<true> = 12;
        probable_use(setting<true>);
    } else {
        probable_use(setting<false>);
    }
}
```

The family decides whether the generated variable itself is writable.
Because `writable` must be a compile-time value for `if1`, a runtime boolean is
not accepted here; the example’s parameter would need to be a family binder or
compiler-only input in the finalized grammar.

A correct family form is:

```huc
fn configure<Writable: bool>() -> void {
    let setting<Choice: bool> {
        if1 (Choice) {
            let mut setting: i32;
        } else {
            let setting: i32 = 7;
        }
    }

    if1 (Writable) {
        setting<true> = 12;
        probable_use(setting<true>);
    } else {
        probable_use(setting<false>);
    }
}
```

The invalid first version is retained deliberately to show when the compiler
needs a value.

## 6. Program calls and compiler calls

### 6.1 One generic function, two kinds of call

```huc
module examples.biased_add;

fn biased_add<Bias: i32>(left: i32, right: i32) -> i32 {
    return left + right + Bias;
}

fn runtime_case(left: i32, right: i32) -> i32 {
    return biased_add<5>(left, right);
}

fn compile_case() -> i32 {
    return @biased_add<9>(10, 20);
}
```

HUC0:

```huc
// fn biased_add<5>(left: i32, right: i32) -> i32
fn __huc_biased_add_5(left: i32, right: i32) -> i32;

fn runtime_case(left: i32, right: i32) -> i32 {
    return __huc_biased_add_5(left, right);
}

fn compile_case() -> i32 {
    return 39;
}

// fn biased_add<5>(left: i32, right: i32) -> i32
fn __huc_biased_add_5(left: i32, right: i32) -> i32 {
    return left + right + 5;
}
```

The program calls the specialization `biased_add<5>`. For
`@biased_add<9>` the compiler prepares a compiler body, runs it
and writes its result as a literal. This needs no printed definition.
A later runtime reference would require its definition too. Both functions,
`runtime_case` and `compile_case`, remain in HUC0 even if nothing calls them.
Function families that are never requested remain deferred.

### 6.2 Deferred helper and evaluation island

`InlineArray` below is a probable later library family; it is used to show
materialization of a compiler value, not as a specified HUC primitive.

```huc
module examples.phase_helper;

fn clamp_build_value<>(value: i32, low: i32, high: i32) -> i32 {
    if (value < low) {
        return low;
    }

    if (value > high) {
        return high;
    }

    return value;
}

let1 selected_capacity: i32 = @clamp_build_value(1000, 16, 256);

struct Cache {
    let mut bytes: InlineArray<u8, selected_capacity>;
}
```

The `@` requests a compiler value. Code inside a helper running in the
compiler calls compiler APIs directly; ordinary callees execute under
section 6.3 below.
Only compiler use of `clamp_build_value` is requested here, so its deferred
definition is not emitted. A later runtime call could request it too.

The HUC0 structure has a concrete capacity of `256`; no compiler-only binding
survives.

### 6.3 Running the same function at compile time

```huc
module examples.ordinary_evaluation;

fn count_digits(mut value: u32) -> u32 {
    let mut count: u32 = 1;
    while (value >= 10) {
        value /= 10;
        count += 1;
    }
    return count;
}

fn field_width<>(value: u32) -> u32 {
    return count_digits(value);
}

fn fixed_width() -> u32 {
    return @field_width(12345);
}
```

`count_digits` needs no special marker and its local variables remain `let`
variables. During the call from `field_width`, they live in the evaluator.
The HUC0 output keeps the ordinary `count_digits` definition unchanged and
reduces `fixed_width` to:

```huc
fn fixed_width() -> u32 {
    return 5;
}
```

The deferred `field_width` definition is not needed in HUC0. Calling
`count_digits` only at compile time does not suppress its program definition.
Writing `@count_digits(12345)` directly would use the same evaluator.

The evaluator runs the runtime language: scalars including `c8` and floats,
structures with constructors, methods, `copy`, relocation, and `drop`, pointers
to compile-time objects, raw storage, and compile-time allocation. It excludes
runtime storage, foreign or native calls, untracked external state, and
numeric addresses. A function computes what it would compute at run
time; it cannot name `let1 mut` storage, though it can change objects through
pointers it receives. Immutable compiler-known constants are permitted and are
tracked as dependencies.

For example, a runtime function may conditionally call an external logging
function. A compile-time call that skips the logging branch can succeed; one
that reaches it is rejected. Both branches still undergo normal parsing and
type checking. Every undefined operation, including signed overflow, division
by zero, invalid shifts, and null, dangling, or out-of-bounds access, is a
compile-time diagnostic, as are exceeded evaluation limits, with no runtime
fallback. The full rules are in HUC1 specification section 4.1.

### 6.4 Compile-time data that persists across calls

This example assumes a probable library `Vector<T>` whose allocator selects
`meta::allocate` while code runs in the compiler (HUC1 specification section 4.3).

```huc
module examples.compile_time_data;

fn has_divisor(known: Vector<u32>*, n: u32) -> bool {
    for (let mut i: usize = 0; i < known->size(); i += 1) {
        let p: u32 = *(known->data() + i);
        if (p * p > n) {
            return false;
        }
        if (n % p == 0) {
            return true;
        }
    }
    return false;
}

let1 mut primes: Vector<u32> = Vector<u32>();

fn extend_primes<>(limit: u32) -> void {
    let mut n: u32 = 2;
    if (primes.size() > 0) {
        n = *(primes.data() + (primes.size() - 1)) + 1;
    }
    for (; n < limit; n += 1) {
        if (!has_divisor(&primes, n)) {
            primes.push(n);
        }
    }
}

@extend_primes(30);  // 2, 3, 5, ..., 29
@extend_primes(100); // continues from the stored primes
let1 prime_count: usize = primes.size(); // 25
```

`has_divisor` is a function with no marker. In the compiler it reads
the vector through a pointer, exactly as it would at run time, and it remains a
runtime function in HUC0. `extend_primes` names the `let1 mut`, so it is
deferred. `primes.push(n)` is an ordinary method updating the vector through
`self`.

The vector's buffer is a compile-time allocation owned by `primes`, so it
survives between the two calls, and the vector is destroyed at the end of the
translation unit. C++ would instead require the buffer to be freed before each
constant evaluation ends. Pointers into the buffer never reach runtime code;
section 6.7 turns the stored primes into runtime code instead.

### 6.5 Floating point in the compiler and the program

```huc
module examples.compile_time_float;

fn newton_sqrt(x: f64) -> f64 {
    let mut guess: f64 = x;
    for (let mut step: i32 = 0; step < 8; step += 1) {
        guess = 0.5 * (guess + x / guess);
    }
    return guess;
}

fn diagonal(side: f64) -> f64 {
    return side * @newton_sqrt(2.0);
}
```

HUC0 output:

```huc
fn diagonal(side: f64) -> f64 {
    return side * 1.414213562373095;
}
```

`newton_sqrt` is ordinary code. In the compiler it uses IEEE binary64
arithmetic, rounding each operation to nearest and fusing nothing. The
LLVM lowering preserves the same strict operations (HUC0 specification section 5.2), so calling
`newton_sqrt(2.0)` at run time returns the same bits. The literal is what this
function computes, one unit in the last place below the correctly rounded
square root of 2; the compiler never substitutes a host `sqrt`.

### 6.6 In-place construction in raw storage

```huc
module examples.compile_time_storage;

fn reverse_digits(mut value: u32) -> u32 {
    let [noinit] mut digits: u32[10];
    digits.[active] = true; // live at once; the elements are unwritten
    let slots: mut u32* = &digits[0];
    let mut count: usize = 0;
    while (value > 0) {
        init_at(slots + count, value % 10);
        count += 1;
        value /= 10;
    }

    let mut result: u32 = 0;
    for (let mut i: usize = 0; i < count; i += 1) {
        result = result * 10 + *(slots + i);
    }
    return result;
}

let1 reversed: u32 = reverse_digits(1234); // 4321
```

A `let1` initializer is compiler code, so the plain call runs in the compiler.
Each `init_at` starts a value's lifetime in a slot, like C++ placement
`new`. The evaluator records which bytes have been written, so reading
`*(slots + count)` before initializing it would be a compile-time error.
The same function also remains an ordinary runtime function.

### 6.7 Turning compile-time data into runtime code

Continuing section 6.4:

```huc
fn is_small_prime(n: u32) -> bool {
    for1 (let1 mut i: usize = 0; i < primes.size(); i += 1) {
        if (n == @*(primes.data() + i)) {
            return true;
        }
    }
    return false;
}
```

HUC0 output:

```huc
fn is_small_prime(n: u32) -> bool {
    if (n == 2u32) {
        return true;
    }
    if (n == 3u32) {
        return true;
    }
    // ... one test for each remaining prime, up to 97u32 ...
    return false;
}
```

`for1` runs while the function is prepared, and each `@` reads one
stored prime, which becomes a `u32` literal. Only those literals reach HUC0;
the vector and its buffer stay in the compiler. A function is
prepared when encountered, so it sees the 25 primes stored by then.

### 6.8 Undefined behavior and leaks stop translation

These examples use a fixed array so the end of its storage is known.

```huc
module examples.compile_time_checks;

extern "C" {
    void report_error(int code);
}

fn checked_div(a: i32, b: i32) -> i32 {
    if (b == 0) {
        c::report_error(1);
        return 0;
    }
    return a / b;
}

fn plus_one(value: i32) -> i32 {
    return value + 1;
}

fn last_of(values: i32[1]*) -> i32 {
    let end: i32* = &(*values)[1]; // valid end pointer
    return *end;                  // invalid read
}

fn read_last<>() -> i32 {
    let values: i32[1] = [7];
    return last_of(&values);
}

fn lose_slots<>() -> void {
    let slots: mut i32* = meta::allocate<i32>(4);
}

let1 quotient: i32 = checked_div(10, 2); // 5; report_error is not reached
let1 failed: i32 = checked_div(1, 0);    // error: foreign call reached
let1 too_big: i32 = plus_one(2147483647); // signed overflow during evaluation
let1 last: i32 = read_last();            // error: read one past the end
@lose_slots();                           // error: 4 slots leaked
```

Try the failing lines separately. Each stops translation at the first
executed violation and reports the evaluation stack.

| Use | Diagnostic | Why |
|---|---|---|
| `checked_div(1, 0)` | [err-eval-body](diagnostics.md#err-eval-body) | The zero branch reaches a C declaration without a HUC body. The successful call skips it |
| `plus_one(2147483647)` | [err-eval-overflow](diagnostics.md#err-eval-overflow) | The function adds one to a typed `i32` at its upper limit |
| `read_last()` | [err-eval-bounds](diagnostics.md#err-eval-bounds) | `last_of` dereferences the array's end pointer. Its last element is `(*values)[0]` |
| `@lose_slots()` | [err-eval-leak](diagnostics.md#err-eval-leak) | No `let1` owner retains the four slots when the evaluation ends |

At runtime the typed overflow and invalid read are unchecked undefined
behavior. In `let1 n: i32 = 2147483647 + 1;` both operands are literals,
so the exact value fails
[err-literal-range](../huc0/diagnostics.md#err-literal-range) before
any typed addition runs.

### 6.9 A function as an angle argument

A typed binder may hold a function (HUC1 specification section 5.12.3). The
function is chosen while the code is prepared, so the printed call names it
directly:

```huc
fn sort_by<T: auto, Less: fn(T*, T*) -> bool>(
    items: mut T*,
    count: usize,
) -> void {
    // ...
    if (Less(items + right, items + left)) {
        // ...
    }
}

fn by_age(left: Person*, right: Person*) -> bool {
    return left->age < right->age;
}

sort_by<Person, by_age>(people, count);
```

In the printed `sort_by`, `Less(...)` is a call to `by_age` by name. No
function value exists at run time, and the call can be inlined.

| | A parameter of function type | A binder of function type |
|---|---|---|
| The function is chosen | At run time | While the code is prepared |
| The call for a free function | Through the stored address | Directly by name |
| Copies of the code | One | One for each function |

## 7. Code generation examples

### 7.1 Code returned to the caller's `#`

```huc
module examples.callsite_insert;

fn1 counter_decl() {
    return meta::local { let mut generated_counter: i32; };
}

fn run() -> i32 {
    #counter_decl();
    generated_counter = 42;
    return generated_counter;
}
```

Generated HUC0:

```huc
module examples.callsite_insert;

fn run() -> i32 {
    let mut generated_counter: i32;
    generated_counter = 42;
    return generated_counter;
}
```

`counter_decl` only builds a code value; the `#` in `run` inserts it. HUC1
parses the inserted declaration before processing the following assignment.
If the builder declared a different name, HUC1 would diagnose the use of
`generated_counter`; it does not leave that check only to HUC0.

Evaluating a function with `@` leaves any insertion in its own body.

```huc
fn answer<>() -> i32 {
    #meta::local { let result: i32 = 42; }
    return result;
}

fn read_answer() -> i32 {
    let folded: i32 = @answer();
    let live: i32 = answer();
    return folded + live;
}
```

The first initializer becomes `42`; it does not declare `result` in
`read_answer`. The runtime call needs a definition of `answer` with its own
`result` local. `@answer<>()` has the same meaning as `@answer()`. A standalone
`@counter_decl();` is rejected with a hint to use `#` because `@` selects
`fn` and `counter_decl` is a builder.

Code inserted into a type body becomes members of that type:

```huc
struct Tagged<T: auto> {
    let payload: T;
    #meta::local { let tag: i32; }
}
```

Requesting `Tagged<i32>` creates its `tag` field, not a `tag` local in the
requesting function. A module action in this body would place its code next
to `Tagged<i32>`, not next to that function.

### 7.2 Module code from a builder

```huc
module examples.module_insert;

fn1 health_check_decl() {
    return meta::local { fn health_check() -> i32 { return 200; } };
}

fn run() -> i32 {
    let1 helper: meta::Code = #health_check_decl();
    #meta::module_before { $helper }
    return health_check();
}

fn next_function() -> i32 {
    return 0;
}
```

Generated HUC0:

```huc
module examples.module_insert;

fn health_check() -> i32;

fn run() -> i32 {
    return health_check();
}

fn health_check() -> i32 {
    return 200;
}

fn next_function() -> i32 {
    return 0;
}
```

The module-before action makes `health_check` visible from its site onward.
The printer puts its declaration before `run` and its body after `run`.
An ordinary `run` is prepared even when uncalled. Using `module` instead would
publish after `run`, too late for this call without a source forward declaration.

### 7.3 Program bodies and compiler bodies

The compiler prepares a program body for HUC0. For a compiler call
it prepares a fresh compiler body and runs it with the argument values.

```huc
module examples.two_bodies;

fn generated_value<Extra: i32>() -> i32 {
    #meta::local { let local: i32 = 40; }
    if1 (meta::for_program()) {
        #meta::module { fn generation_marker() -> i32 { return 1; } }
    }
    return local + Extra;
}

fn main() -> i32 {
    let folded: i32 = @generated_value<2>();
    let first: i32 = generated_value<2>();
    let second: i32 = generated_value<2>();
    return folded + first + second;
}
```

- The compiler call gets its own `local` and returns 42. The skipped
  `if1` arm publishes nothing.
- Both program calls use one definition of `generated_value<2>`. Its
  body has a different `local`. The compiler publishes `generation_marker`
  after the queued definition at file end.
- Reversing the order of the requests leaves this result unchanged.
  A compiler call alone requests neither program definition.

Reaching a module action in a compiler body is an error. A pending
definition cannot supply a compiler call. Non-generic user functions
have a program body even if uncalled. The supplied `std` library
prints only definitions needed by the program.

Every insertion and each iteration of a compile-time loop runs separately.
If `generated_value<3>` also supplies `generation_marker` with identical
tokens and bindings in the same namespace and lexical context, keep
one declaration and both origins. Conflicting bodies or bindings
give a duplicate-declaration error.

`meta::for_program()` is true when preparing the program and false
when preparing or executing a compiler call. A function can choose
a helper just for the program.

```huc
module examples.mode_query;

fn1 square_decl() {
    return meta::local { fn square(x: i32) -> i32 { return x * x; } };
}

fn area<Scale: i32>(side: i32) -> i32 {
    if1 (meta::for_program()) {
        let1 square_code: meta::Code = #square_decl();
        #meta::module_before { $square_code }
        return Scale * square(side);
    } else {
        return Scale * side * side;
    }
}

fn main() -> i32 {
    let live: i32 = area<2>(4);
    return @area<2>(3) + live;
}
```

Generated HUC0:

```huc
module examples.mode_query;

// fn area<2>(side: i32) -> i32
fn __huc_area_2(side: i32) -> i32;

fn main() -> i32 {
    let live: i32 = __huc_area_2(4);
    return 18 + live;
}

fn square(x: i32) -> i32;

// fn area<2>(side: i32) -> i32
fn __huc_area_2(side: i32) -> i32 {
    return 2 * square(side);
}

fn square(x: i32) -> i32 {
    return x * x;
}
```

The declaration of `square` comes just before the queued definition of
`area<2>`. Its body follows that definition.
The compiler body computes `@area<2>(3)` directly, producing 18.
Without the guard, preparing that call would reach a module action
and fail even if the program already had the helper.

The compiler does not compare the two branches. The programmer
must keep their behavior consistent. A builder that reads mutable
`let1` storage can also produce different results on successive calls.

#### Only for the program

A builder can put the choice in the returned fragment. For example,
this helper accepts a fragment that needs no caller block.

```huc
fn1 program_only(part: meta::Code) {
    return meta::local {
        if1 (meta::for_program()) { $part }
    };
}
```

Using the [counter builder](huc1-specification.md#module-actions),
write `#program_only(#count_calls(.work));` in `work`. The inner call
constructs a fragment. The outer call wraps the counter, increment
and accessor in one `if1` arm. Preparing the program selects the
branch. Preparing a compiler call skips all three items and keeps
the rest of `work`. Any computation needed in both bodies belongs
outside this optional fragment.

### 7.4 A generated loop around an original block

```huc
module examples.generated_loop;

fn1 loop_forward<P: auto>(
    body: meta::Block,
    items: P,
    item: meta::Name,
    index: meta::Name
) {
    return meta::local {{
        let __items_$item: auto = $items;
        for (let mut $index: usize = 0; $index < __items_$item->size(); $index += 1) {
            let $item: auto = __items_$item->data() + $index;
            $body
        }
    }};
}

fn sum_visible(widgets: Vector<Widget>*) -> i32 {
    let mut total: i32 = 0;
    #loop_forward(widgets, .item, .index): {
        if (item->hidden()) {
            continue;
        }
        total += item->weight();
    }
    return total;
}
```

Generated HUC0, with an illustrative concrete name for `Vector<Widget>`:

```huc
fn sum_visible(widgets: Vector_Widget*) -> i32 {
    let mut total: i32 = 0;
    {
        let __items_item: Vector_Widget* = widgets;
        for (let mut index: usize = 0; index < __items_item->size(); index += 1) {
            let item: Widget* = __items_item->data() + index;
            if (item->hidden()) {
                continue;
            }
            total += item->weight();
        }
    }
    return total;
}
```

At insertion `$body` supplies a block. Here its statements can stand
directly in the loop. The [printer](huc1-specification.md#grouping-in-printed-huc0)
keeps the outer block so the helper's lifetime ends before the return.
Each iteration binds `item` first. A `continue` runs the updates,
a `break` exits the loop and a `return` exits the caller.

The header requires a block even if empty. Write `: {}`.
Omitting the colon or the block gives
[err-block-attachment](diagnostics.md#err-block-attachment).
The builder uses `__items_$item` to form `__items_item` and must
avoid collisions.

#### Typed dispatch and forwarding

The compiler checks the type of `widgets` without reading it.
`$items` inserts `(widgets)`. The initializer prints as `widgets`.
The name arguments supply the identifiers `item` and `index`. A
`let1` can keep the fragment for a later insertion with its own block.

The primary above uses a contiguous-container protocol. A user can provide a
partial specialization for a different traversal. For example, assume `Set<E>`
has `first()` returning a read-only node pointer or null, and each node has
`next()` and `value()` methods returning the next node and an `E*` respectively:

```huc
fn1 loop_forward<E: auto><Set<E>*>(
    body: meta::Block,
    items: Set<E>*,
    item: meta::Name,
    index: meta::Name,
) {
    return meta::local {{
        let __set_$item: auto = $items;
        let mut $index: usize = 0;
        for (let mut __node_$item: auto = __set_$item->first();
             __node_$item != null;
             __node_$item = __node_$item->next(), $index += 1) {
            let $item: auto = __node_$item->value();
            $body
        }
    }};
}
```

Declare the specialization in the primary's namespace and before requests
whose selection it changes. `Vector<Widget>*` uses the primary and
`Set<Widget>*` selects this specialization under existing structural rules.
The primary's `P` preserves the exact represented type; another specialization
can handle `mut Set<E>*` without silently changing pointer permissions.

This does not mean every container needs two complete traversal implementations.
The generic primary already accepts either pointer permission when the
container has the expected operations. A container-specific pattern such as
`<Set<E>*>`, however, does not also match `<mut Set<E>*>`. Two thin specializations
can forward the unchanged input to a helper that accepts both exact
pointer types. Generate a cast in the fragment if one is needed at
runtime. The executing builder cannot cast a captured pointer itself.

#### Specializing a public builder

Suppose `std` provides `pub fn1 loop<P: auto>` with parameters
`body: meta::Block`, `xs: P` and `item: meta::Name`. The
[file defining `Orders`](declarations-and-preparation.md#7-specializing-another-modules-family)
can change the traversal while keeping the same caller block.

```huc
module shop;
import std;

pub struct Order { let amount: i32; let next: Order*; }
pub struct Orders { let head: Order*; }

specialize std
fn1 loop<><shop::Orders*>(
    body: meta::Block,
    xs: shop::Orders*,
    item: meta::Name
) {
    return meta::local {
        for (let mut __node_$item: auto = $xs->head;
             __node_$item != null;
             __node_$item = __node_$item->next) {
            let $item: auto = __node_$item;
            $body
        }
    };
}

fn sum(orders: Orders*) -> i32 {
    let mut total: i32 = 0;
    #std::loop(orders, .order): { total += order->amount; }
    return total;
}
```

The call deduces `P = Orders*`. Writing `#std::loop<Orders*>(orders, .order)`
selects the same body. The loop evaluates `$xs` once and binds
`order` before each execution of the caller's block.

#### Returning a loop fragment

A wrapper can forward the operands unchanged and return the fragment.
It declares a block because the returned fragment needs one. The
caller supplies the block when inserting the result.

```huc
fn1 each<P: auto>(
    body: meta::Block,
    source: P,
    item: meta::Name,
    index: meta::Name
) {
    return #loop_forward(source, item, index);
}
```

In `#each(get_widgets(scene), .item, .index): { … }`, the loop
evaluates `get_widgets(scene)` once at entry. Even `get_widgets()`
with no arguments stays in the operand. To generate a call to
`size` write `$source->size()` in a fragment. The builder itself
cannot read `source` or call its methods.

#### Values and captured expressions

`fn` takes values and `fn1` captures whole expressions.
A literal, a call and an expression involving a program local
all follow the same rule.

```huc
import std;

fn1 trace(argument: i32) {
    let description: std::StringView = meta::expr(argument);
    return meta::local { report($description, $argument); };
}

fn show(number: i32) -> void {
    #trace(number + 1);
    #trace(7);
}
```

The printed calls are `report("(number + 1)", number + 1);` and
`report("(7)", 7);`. The parentheses inside the strings belong to
the description from `meta::expr`. The call arguments need no extra
grouping. Asking for a spelling never executes the expression.
In `#trace(@increase(20));` the compiler first
computes 21, then the builder captures that typed result.
`@increase(number)` would try to read a program local.

A builder can call a `fn` to work on compiler data.
To supply a value that the builder must inspect, use an eligible
angle argument. To generate an identifier, obtain a string from an
incoming name and validate a view of the resulting bytes. See the
[complete capture example](examples/expression-arguments.huc1)
and the [name example](examples/code-builders.huc1).

#### Lookup and lifetimes

A capture keeps its declarations. Suppose `bind_value` is the
builder from the [capture example](examples/expression-arguments.huc1).

```huc
let count: i32 = 7;
let1 source: meta::Code = #bind_value(count, .saved);
{
    let count: i32 = 9;
    #source; // Error. The inner count hides the captured declaration.
}
```

Report [err-capture-scope](diagnostics.md#err-capture-scope)
at insertion and show both declarations. The generated identifier
`saved` and plain names in the caller block use ordinary lookup.

A useful builder idiom is to bind the expression before adding declarations
that could shadow its names, then use only that saved value:

```huc
let count: i32 = 7;
{
    let __saved: i32 = count; // Read 7 once before the inner declaration.
    let count: i32 = 9;
    use(__saved);
}
```

The loop builder follows this pattern by binding the container before declaring
its index and item. Prefer `__`-prefixed names for builder-authored helpers and
keep them distinct from names in the captured expression and surrounding code.
The prefix has no special status. Collisions between ordinary
generated names still follow the usual declaration rules.

Repeated insertion can repeat side effects. A capture owns no
represented object. Ordinary generated bindings can own temporaries,
including Advanced containers.

```huc
fn1 with_owned_value<T: auto>(body: meta::Block, value: T) {
    return meta::local {{
        let mut owned: auto = $value;
        $body
    }};
}

fn process_created(count: usize) -> void {
    #with_owned_value(make_vector(count)): {
        #loop_forward(&owned, .item, .index): {
            inspect(item);
        }
    }
}
```

The builder captures `make_vector(count)` and inserts it as the
initializer of `owned`. Construction and destruction follow the ordinary
destination and scope rules. The original block may contain HUC1
constructs. Prepare its nested `#` normally. Storing a raw pointer
never extends its pointee's lifetime.

#### Captured calls to generic functions

If `make_vector` is a function family, `$value` keeps the selected
concrete specialization. A retained call requests its program definition. The
argument `count` keeps its original declaration. `meta::expr(value)` supplies a
descriptive view with the concrete spelling where applicable. Merely inspecting
that view requests no program body and cannot turn text back into code.

#### Beyond loops: a scoped lock around the caller's block

Assume a library provides `Mutex` and an Advanced `LockGuard`. Constructing
`LockGuard(mutex)` locks the supplied mutex; its `drop` unlocks it. The code
builder below does not need to know or inspect the statements it protects:

```huc
fn1 locked(body: meta::Block, mutex: mut Mutex*) {
    return meta::local {{
        let __lock_guard: LockGuard = LockGuard($mutex);
        $body
    }};
}

fn consume_if_ready(mutex: mut Mutex*, queue: mut Queue*) -> void {
    #locked(mutex): {
        if (queue->empty()) {
            return;
        }
        queue->consume_next();
    }
}
```

The lock covers the rest of this function. The function's braces
already end the guard's lifetime at the right point.

```huc
fn consume_if_ready(mutex: mut Mutex*, queue: mut Queue*) -> void {
    let __lock_guard: LockGuard = LockGuard(mutex);
    if (queue->empty()) {
        return;
    }
    queue->consume_next();
}
```

Both the early `return` and normal completion destroy the guard and
unlock the mutex. If a call followed the insertion, the printer would
keep the block around the guard so it unlocks before that call.
A `break`, `continue` or `goto` leaving the scope also runs cleanup.

A jump can skip ordinary code after `$body`. Cleanup of the guard
releases the lock on an early return. A fatal runtime error need not
run pending cleanup. The helper name `__lock_guard` is visible in the
caller's block.

#### Labels in nested wrappers

Suppose a generator needs one exit for the current row and another
for the whole page. Pass each exit as a `meta::Name` argument.
Assume `draw_row` and `finish_page` are declared before `render`.

```huc
fn1 with_exit(body: meta::Block, name: meta::Name) {
    return meta::local {{ $body label $name: {} }};
}

fn render(cancelled: bool, skip_row: bool) -> void {
    #with_exit(.page_done): {
        #with_exit(.row_done): {
            if (cancelled) { goto page_done; }
            if (skip_row) { goto row_done; }
            draw_row();
        }
        finish_page();
    }
}
```

Each wrapper introduces a label after the caller's block. The
printed row block keeps `row_done` out of scope at `finish_page()`.
Both empty blocks following labels are jump targets.

```huc
fn render(cancelled: bool, skip_row: bool) -> void {
    {
        if (cancelled) { goto page_done; }
        if (skip_row) { goto row_done; }
        draw_row();
        label row_done: {}
    }
    finish_page();
    label page_done: {}
}
```

Cancellation skips both calls. Skipping just the row still runs
`finish_page()`. Reusing `done` for both names would cause a shadowing
error during preparation. The
[sibling example](huc1-specification.md#582-labels-after-preparation)
shows when a generator may safely reuse a label.

### 7.5 Generated code is prepared as HUC1

```huc
#meta::module { if1 (true) { fn generated() -> i32 { return 1; } } }
```

At module scope the compiler selects the `if1` arm and keeps
the generated function. Generated families, `impl` blocks and
`specialize` declarations follow the same placement rules as
written ones. A local insertion may also contain compile-time control flow.
Resource limits bound recursion. HUC0 rejects any remaining
staging syntax.

Errors retain the original token span, insertion or action site and
builder call chain. Each copy of `$body` keeps its positions and aliases.

#### Building code in a compiler body

The [complete builder example](examples/code-builders.huc1) constructs
two counters. When preparing `counters` the compiler inserts the loop
from `std::each`. When it runs `counters`, it fills the vector and
takes one view. Each iteration copies an identifier from a string
and splices another declaration into the fragment.

```huc
fn1 counters() {
    let mut names: std::Vector<std::String>;
    names.push(std::String("hits"));
    names.push(std::String("misses"));
    let mut code: meta::Code = meta::local {};
    #std::each(names.view(), .entry): {
        let name: meta::Name = meta::Name(entry->view());
        code = meta::local { $code let mut $name: i32 = 0; };
    }
    return code;
}
```

The insertion `#counters();` leaves only two declarations in the program.

```huc
let mut hits: i32 = 0;
let mut misses: i32 = 0;
```

In `#when(value > 0): { hits += 1; }` the captured comparison
guards one copy of the block. To group a fragment with `#scope`,
the fragment must be independent of a caller block. Passing
`#when(value > 0)` to `#scope` is an error.

### 7.6 Nested requests join the queue

```huc
module examples.nested_generation;

fn generated() -> i32;

fn B<Tag: i32>() -> i32 {
    return generated() + Tag;
}

fn A<Tag: i32>() -> i32 {
    if1 (meta::for_program()) {
        #meta::module { fn generated() -> i32 { return 42; } }
    }
    return B<Tag>();
}

fn main() -> i32 { return A<0>(); }
fn later() -> i32 { return B<0>(); }
```

`main` queues `A<0>`. The ordinary call in `later` queues `B<0>`.
Preparing `A<0>` at file end finds that `B<0>` is already queued.
Without `later` the nested request would append `B<0>`. Either way,
the printer puts `generated`'s definition after `A<0>`. The source
forward supplies the name in `B`'s definition context.

Changing `later` to `return @B<0>();` fails. Compiler execution needs
`generated`'s definition there, before the queue has run.

### 7.7 Imported families can use caller-defined types

In `library/read.huc1`:

```huc
module library.read;

pub fn read_value<T: auto>(item: T*) -> i32 {
    #meta::module_before { fn bonus() -> i32 { return 1; } }
    return item->value + bonus();
}
```

In `app/main.huc1`:

```huc
module app.main;

import library.read;

struct UserType {
    let value: i32;
    fn init(&mut self, value: i32) : value = value {}
}

fn main() -> i32 {
    let item: UserType = UserType(41);
    return read::read_value<UserType>(&item);
}
```

The import processes the library source once in this translation unit. Its
generic can receive `UserType` without importing `app.main`. The type parameter
carries the caller's type; ordinary names such as `bonus` still resolve in
`library.read`, not in the caller's local scope.

`read_value` is `pub`, so `app.main` may call it. `UserType` stays private to
`app.main`: the library receives it as a type argument and never names it.
The action in the generic body belongs to `library.read`, so the generated
`bonus` is a private declaration of that file, which the body may call.

Flattened HUC0, with a shortened specialization name:

```huc
module app.main;

struct UserType;

module library.read;

// fn read_value<app::main::UserType>(item: app::main::UserType*) -> i32
fn __huc_read_user(item: app::main::UserType*) -> i32;

module app.main;

struct UserType {
    let value: i32;
    fn init(&mut self, value: i32);
}

impl UserType {
    fn init(&mut self, value: i32) : value = value {}
}

fn main() -> i32 {
    let item: UserType = UserType(41);
    return library::read::__huc_read_user(&item);
}

module library.read;

fn bonus() -> i32;

// fn read_value<app::main::UserType>(item: app::main::UserType*) -> i32
fn __huc_read_user(item: app::main::UserType*) -> i32 {
    return item->value + bonus();
}

fn bonus() -> i32 {
    return 1;
}
```

At file end, `bonus` is declared before the definition of `__huc_read_user`
and defined after it in the library namespace.
A compiler call to `read_value` would reach a module action and fail.
For such calls, use `if1 (meta::for_program())` and supply a second path.
Repeated `module` sections simply select naming scopes; they do not reload
files. Imports and their short aliases have been resolved away. The standalone
HUC0 compiler accepts this entire file without access to the original HUC1.
Original file offsets remain intact in source maps; the flattened layout has
its own output positions.

### 7.8 Variadic builders

A builder can decide where the program evaluates each operand.
This example uses `import std;` and [`print_all`](#45-for1-over-a-list).

```huc
fn1 warn_if<Types: meta::Args>(bad: bool, details: Types) {
    let test: std::StringView = meta::expr(bad);
    return meta::local {
        if ($bad) { print_all("warning: ", $test, $details, "\n"); }
    };
}
```

Given `#warn_if(full, " at ", next());` in a function, the program
calls `next` only when `full` is true. An explicit `@next()` would
run during preparation. With `#warn_if(busy());` the empty list
contributes no arguments. The resulting statements are equivalent
to the following HUC1, assuming `next` returns an `i32`.

```huc
if (full) {
    print_all("warning: ", "(full)", " at ", next(), "\n");
}
if (busy()) {
    print_all("warning: ", "(busy())", "\n");
}
```

**One statement per piece.** A builder can instead substitute
each operand by index. These overloads in the receiving module
use the [supplied string library](../../lib/std.huc1).

```huc
fn piece(s: c8*) -> std::StringView { return std::StringView(s); }
fn piece(s: std::StringView) -> std::StringView { return s; }
fn piece(s: std::String*) -> std::StringView { return s->view(); }

fn1 add<Types: meta::Args>(name: meta::Name, pieces: Types) {
    let mut code: meta::Code = meta::local { let mut $name: std::String; };
    for1 (let1 mut i: usize = 0; i < Types.size(); i += 1) {
        code = meta::local { $code $name.append(piece($pieces[i])); };
    }
    return code;
}
```

Suppose `path` is a `std::String` and `lookup()` returns one.
`#add(.line, &path, " = ", lookup().view());` has the following effect.

```huc
let mut line: std::String;
line.append(piece(&path));
line.append(piece(" = "));
line.append(piece(lookup().view()));
```

Each append copies its bytes before a later operand can change
the source. The temporary returned by `lookup` lives through its
[full expression](../huc0/huc0-specification.md#651-temporary-values).
A counted view preserves embedded zeros. A `c8*` needs a terminator.
With no pieces, `line` is empty.

In a nested block, `#add(.line, &line);` would hide the captured
outer `line`. This gives [err-capture-scope](diagnostics.md#err-capture-scope).
Use a different destination. The name literal `.path` cannot supply
a piece.

#### 7.8.1 Mapping a function over a list

The [`map` builder](examples/variadics.huc1) inserts a call to a
named function for each operand. The call at each position selects
its own overload. The [`pack` factory](#451-factory-functions)
deduces the result types.

```huc
fn flip(value: i32) -> i32 { return -value; }
fn flip(value: bool) -> bool { return !value; }

#map(.row, .flip, -42, false);
```

The declaration is equivalent to
`let row: auto = pack(flip(-42), flip(false));`. The result is a
`Tuple<i32, bool>` holding `42` and `true`. With no operands
`#map(.none, .flip);` inserts a call to `pack()`.

## 8. Large case study: target-specialized small vector

This case study uses aligned byte arrays for inline capacity and probable
allocator APIs for heap capacity. `Inline` must be positive; a zero-capacity
specialization would omit the byte-array field.

This example combines:

- a family selected by element type and inline capacity;
- fixed-by-default fields;
- explicitly managed spill storage;
- layout chosen at compile time;
- runtime destructive relocation and cleanup;
- probable allocator APIs.

The lifetime operations handle both Basic and Advanced elements. The probable
`memory::checked_add` and `memory::growth_capacity<T>` helpers reject size
overflow; the latter returns at least the requested capacity with a
representable byte count. `allocate_raw_items<T>` supplies suitably aligned
storage or terminates on allocation failure. These helper APIs remain library
designs, not additional intrinsics.

```huc
module case_studies.small_vector;

import app.memory as memory;
import app.io as io;

struct [nocopy] HeapArray<T: auto> {
    let mut values: mut T*;
    let capacity: usize;

    fn init(&mut self, capacity: usize)
        : capacity = capacity {
        if (capacity != 0) {
            self.values = memory::allocate_raw_items<T>(capacity);
        }
    }

    fn drop(&mut self) -> void {
        if (self.values) {
            memory::free_raw_items<T>(self.values, self.capacity);
            self.values = null;
        }
    }
}

struct SmallVector<T: auto, Inline: usize> {
    let [align(align_of<T>()), noinit] mut inline_values: u8[Inline * size_of<T>()];
    let mut heap_values: HeapArray<T>;
    let mut size: usize;
    let mut capacity: usize;

    fn init(&mut self)
        : heap_values = HeapArray<T>(0),
          capacity = Inline,
    {
    }

    fn using_heap(&self) -> bool {
        return self.heap_values.values != null;
    }

    // One method for both permissions. A writable object gets a mut T*,
    // and a fixed object gets a T* (HUC1 specification section 5.13.5).
    fn data<>(&mut? self) -> mut<self> T* {
        if (self.using_heap()) {
            return self.heap_values.values;
        }

        return ptr_as<mut<self> T*>(&self.inline_values[0]);
    }

    fn reserve(&mut self, requested: usize) -> void {
        if (requested <= self.capacity) {
            return;
        }

        let next_capacity: usize =
            memory::growth_capacity<T>(self.capacity, requested);

        let mut replacement: HeapArray<T> =
            HeapArray<T>(next_capacity);

        let mut index: usize = 0;
        while (index < self.size) {
            let source: mut T* = self.data() + index;
            init_at(replacement.values + index, *source);
            index += 1;
        }

        self.heap_values = replacement;
        self.capacity = next_capacity;
    }

    fn push(&mut self, mut value: T) -> void {
        self.reserve(memory::checked_add(self.size, 1));
        init_at(self.data() + self.size, value);
        self.size += 1;
    }

    fn get(&self, index: usize) -> T* {
        // Bounds remain unchecked in the core language.
        return self.data() + index;
    }

    fn drop(&mut self) -> void {
        while (self.size > 0) {
            self.size -= 1;
            drop_at(self.data() + self.size);
        }
        // Basic slots can remain live until reuse or release.
    }
}

struct [nocopy] SmallVector<T: auto><T*, 4> {
    let [noinit] mut values: T*[4];
    let mut size: usize;

    fn init(&mut self) {
    }

    fn push(&mut self, value: T*) -> void {
        // This compact specialization deliberately has no spill path.
        // Writing past four slots is undefined in the unchecked profile.
        init_at(&self.values[0] + self.size, value);
        self.size += 1;
    }

    fn get(&self, index: usize) -> T* {
        return self.values[index];
    }
}

fn run() -> i32 {
    let mut numbers: SmallVector<i32, 8> =
        SmallVector<i32, 8>();

    numbers.push(10);
    numbers.push(20);
    numbers.push(12);

    let mut pointers: SmallVector<i32*, 4> =
        SmallVector<i32*, 4>();

    pointers.push(numbers.get(0));
    pointers.push(numbers.get(1));

    io::print_line(*pointers.get(0) + *pointers.get(1));
    return *numbers.get(2);
}
```

This illustrates the design; it is not a finished, safety-checked container:

- The compact pointer specialization matches capacity four structurally.
  Other capacities use the primary; there is no property-based candidate filter.
- The general form contains a spill buffer that manages its own resources.
- Growth transfers live elements into fresh slots. Advanced sources
  move. Basic sources can remain live until reuse or release.
- Neither form caches pointers into its own byte array, so whole-container
  relocation does not leave an internal pointer aimed at old storage.
- HUC does not add bounds or dangling-pointer checks.
- The backend sees only concrete HUC0 structures.

## 9. Large case study: embedded register map

A hardware description often needs many nearly identical volatile accessors.
They use `volatile_load` and `volatile_store`, so the optimizer keeps every
access ([C integration](../huc0/c-integration.md), section 4.2).
Use the register name as an identifier ending and the word index as a
typed integer. A writable register adds a writer before its reader.

```huc
module case_studies.uart_registers;

fn1 accessors<Offset: usize, Writable: bool>(name: meta::Name) {
    let index: usize = Offset / 4;
    let read: meta::Code = meta::local {
        fn read_$name(base: u32*) -> u32 { return volatile_load(&base[$index]); }
    };
    if (Writable) {
        return meta::local {
            fn write_$name(base: mut u32*, value: u32) -> void {
                volatile_store(&base[$index], value);
            }
            $read
        };
    }
    return read;
}

#accessors<0x00, false>(.status);
#accessors<0x04, true>(.control);
#accessors<0x08, true>(.baud);

fn initialize_uart(base: mut u32*, baud: u32) -> void {
    write_control(base, 0);
    write_baud(base, baud);
    write_control(base, 1);
}
```

On a 64-bit target the generated declarations include the following.

```huc
fn read_status(base: u32*) -> u32 {
    return volatile_load(&base[0u64]);
}

fn write_control(base: mut u32*, value: u32) -> void {
    volatile_store(&base[1u64], value);
}

fn read_control(base: u32*) -> u32 {
    return volatile_load(&base[1u64]);
}

fn write_baud(base: mut u32*, value: u32) -> void {
    volatile_store(&base[2u64], value);
}

fn read_baud(base: u32*) -> u32 {
    return volatile_load(&base[2u64]);
}
```

The word offsets are computed once. A read-only register receives
no writer. The generated HUC0 uses ordinary volatile operations.

For many rows one builder can take a [function argument](huc1-specification.md#5123-a-function-as-an-angle-argument).
For example, `#gpio::all_accessors<uart_rows<>>();` selects
`pub fn1 all_accessors<Rows: auto>()`. Call `Rows()` once. Each row
holds an offset, a write permission and a `std::StringView`. Inside
the builder, construct a local `meta::Name` from that view and
append the declarations with `$`. The helper `uart_rows<>` is deferred.
It needs a program body only if the program uses it.

## 10. Large case study: protocol messages

This example uses structure families to choose wire storage and compile-time
control flow to include optional protocol features.

```huc
module case_studies.protocol;

import app.io as io;
import app.net as net;
import app.result as result;

let1 protocol_has_checksum: bool = true;

struct WireInteger<Bits: usize> {
    if1 (Bits == 8) {
        let value: u8;
        fn init(&mut self, value: u8) : value = value {}
    } else {
        if1 (Bits == 16) {
            let value: u16;
            fn init(&mut self, value: u16) : value = value {}
        } else {
            let value: u32;
            fn init(&mut self, value: u32) : value = value {}
        }
    }
}

struct MessageHeader {
    let kind: WireInteger<16>;
    let payload_size: WireInteger<16>;

    if1 (protocol_has_checksum) {
        let checksum: WireInteger<32>;
    }

    if1 (protocol_has_checksum) {
        fn init(&mut self, kind: u16, payload_size: u16, checksum: u32)
            : kind = WireInteger<16>(kind),
              payload_size = WireInteger<16>(payload_size),
              checksum = WireInteger<32>(checksum),
        {
        }
    } else {
        fn init(&mut self, kind: u16, payload_size: u16)
            : kind = WireInteger<16>(kind),
              payload_size = WireInteger<16>(payload_size),
        {
        }
    }
}

struct Packet {
    let header: MessageHeader;
    let mut payload: net::ByteBuffer;

    fn init(&mut self, header: MessageHeader, mut payload: net::ByteBuffer)
        : header = header,
          payload = payload,
    {
    }
}

fn send_packet(socket: net::Socket*, packet: Packet)
    -> result::Result<void, net::Error> {
    let mut header_result: result::Result<void, net::Error> =
        socket->write(probable_bytes_of(&packet.header));

    if (header_result.is_error()) {
        return header_result;
    }

    return socket->write(
        packet.payload.bytes(
            0,
            packet.header.payload_size.value,
        ),
    );
}

fn run(
    socket: net::Socket*,
    mut payload: net::ByteBuffer,
    size: usize,
) -> i32 {
    let checksum: u32 = probable_checksum(payload.bytes(0, size));
    let header: MessageHeader =
        MessageHeader(7, as<u16>(size), checksum);
    let mut packet: Packet = Packet(header, payload);

    let sent: result::Result<void, net::Error> =
        send_packet(socket, packet);

    if (sent.is_error()) {
        io::error_line(sent.error().message());
        return 1;
    }

    return 0;
}
```

The HUC0 output has exactly one header layout and constructor. Runtime packet
transfer and cleanup are independent of the compile-time layout mechanism.

## 11. Large case study: generated command registry

A builder can return a complete dispatcher as code. This example
uses the compiler-supplied `std` and an illustrative `app.io` module.

```huc
module case_studies.commands;

import app.io as io;
import std as s;

fn command_build(arguments: s::StringView) -> i32 {
    io::print("building ");
    io::print_line(arguments);
    return 0;
}

fn command_clean(arguments: s::StringView) -> i32 {
    io::print("cleaning ");
    io::print_line(arguments);
    return 0;
}

fn command_test(arguments: s::StringView) -> i32 {
    io::print("testing ");
    io::print_line(arguments);
    return 0;
}

fn1 dispatcher() {
    return meta::local {
        fn dispatch(name: std::StringView, arguments: std::StringView) -> i32 {
            if (name.equals(std::StringView("build"))) { return command_build(arguments); }
            if (name.equals(std::StringView("clean"))) { return command_clean(arguments); }
            if (name.equals(std::StringView("test"))) { return command_test(arguments); }
            app::io::error_line("unknown command");
            return 2;
        }
    };
}

let1 registry: meta::Code = #dispatcher();
#registry;
```

The generated paths `std::StringView` and `app::io::error_line` use
canonical module names. The handwritten functions can use the aliases
`s` and `io` (HUC1 specification section 3.2).

Usefulness:

- the registry is generated once;
- the generated HUC0 dispatch function can be inspected and tested;
- no runtime reflection table is required;
- future reflection can discover functions carrying command metadata rather
  than manually listing them.

## 12. Large case study: ECS component storage

A component store can use the [standard vector](../../lib/std.huc1)
for both Basic and relocatable Advanced components. The same `add`
accepts both. The type of the component determines the transfer.

```huc
module case_studies.ecs;

import std;

struct Position {
    let x: f32;
    let y: f32;
}

struct Sprite {
    let texture: u32;
    let mut pixels: std::Vector<u8>;
}

struct ComponentStore<T: auto> {
    let mut values: std::Vector<T>;

    fn add(&mut self, mut value: T) -> usize {
        let index: usize = self.values.size();
        self.values.push(value);
        return index;
    }

    fn get(&self, index: usize) -> T* {
        return self.values.view().get(index);
    }
}

struct World {
    let mut positions: ComponentStore<Position>;
    let mut sprites: ComponentStore<Sprite>;
}
```

Adding a `Position` copies its coordinates. Adding an owned `Sprite`
transfers its pixel buffer into the vector. The vector destroys the
stored sprite when it clears that slot. A pointer from `get` borrows
the element. Use the index to get a fresh pointer after the vector grows.

## 13. Future compiler/reflection use cases

The [bootstrap interface](huc1-specification.md#21-bootstrap-boundary)
has no reflection API. The following examples describe the information
a library could use once the compiler has a declaration index.

### 13.1 Environment inspection

A build report might list the target, language revision and imported
modules. Record which inputs the report reads. A saved list keeps
its order even if the builder inserts more declarations.

### 13.2 Serializer generation

A serializer needs the fields of a complete type, their names and
their types. Given a field name, a builder can already quote its
spelling and generate a member access.

```huc
fn1 write_field(name: meta::Name) {
    let text: std::String = name.str();
    return meta::local { writer->write_field($text, value->$name); };
}
```

With `std` imported and `writer` and `value` in scope,
`#write_field(.count);` inserts `writer->write_field("count", value->count);`.
Field discovery remains future work.

### 13.3 RPC generation

A builder can insert an operation that adds a function value, name
and flags to a module's `let1` registry. Insert the registration
alongside the declaration. Constructing or rendering a fragment alone
should leave the registry unchanged.

Under [ordered imports](huc1-specification.md#181-isolated-compiler-state-and-ordered-imports),
two modules appending to the same imported vector can lose entries.
Give each module its own registry. Have the application combine them
after imports. A late specialization cannot publish changes to an
already completed module.

When handlers need different signatures, the library could keep a
declaration ID in each entry and query its signature during generation.
That would require the compiler to identify the intended declaration,
including the right overload. No public ID operation is specified yet.

### 13.4 Database and configuration schemas

A table mapping can use the same field information as a serializer.
Record any external schema and its content hash as a build dependency.

### 13.5 Static analysis and “questions”

A tool could ask which functions consume an Advanced parameter,
which concrete specializations exist or which declarations a builder
generated. The useful result is a list of declarations and source
locations that the tool can inspect without running the builder again.

## 14. Comparison with other language mechanisms

| HUC facility | Typical alternative elsewhere | HUC’s direct contract |
|---|---|---|
| `init` / `copy` / `drop` methods | C++ special members, RAII wrappers | Custom construction, explicit logical copy, and cleanup |
| `[nocopy]` / `[norelocate]` | Deleted C++ copy or move constructors | Forbid copying or relocation, respectively. Non-relocatable results are built in their final place across calls |
| `drop` statement | Rust's `drop`, C++ scope blocks | End a local early, with its cleanup, under checked use |
| `x.[active] = false;` / `x.[active] = true;` | Rust's `mem::forget` and `MaybeUninit::assume_init` | Set the compiler's flag for a local; nothing is built or destroyed |
| `[noinit]` | An uninitialized C local, Rust's deferred `let`, `MaybeUninit<T>` | No first value; a local is checked until it is built, with no wrapper type |
| Fixed destructive relocation | C++ move constructors and move assignment | Bitwise non-failing transfer of Advanced values stored directly that ends the source lifetime, with no user hook or value-category overload |
| Layered `mut` | const qualifiers, mutable references, capabilities | Slot and pointee permissions remain visually separate |
| `if1` in a type body | conditional members, macros, template/static conditionals | Selected declarations become normal HUC0; discarded body is not parsed |
| Type queries with `if1` | C++ type traits and `requires` clauses, Rust trait bounds | A member such as `copy` exists only in specializations whose types support it |
| generic `fn` partial specialization | overloads, traits, macros | Same primary/partial/full mechanism as structure and variable families |
| generic `let` | variable templates, macros, generated locals | Selected leaf is a complete `let`, including type and mutation permissions |
| `@family<T>(...)` | constant evaluation or interpreter call | `@` runs the selected function in the compiler |
| Code generation | macros, mixins, compiler plugins | Builders compose token fragments. Explicit sites insert or publish the result |
| Printable HUC0 boundary | internal compiler IR or generated source | The HUC0 compiler parses the exact intermediate source |
| Future semantic reflection | procedural macros, plugins, build generators | Compiler-only queries plus explicit insertion |

HUC's goal is not to have the most features. It aims to make these mechanisms
work together without the overlap between C++ template substitution,
value-category rules, preprocessor macros, and separate ownership patterns.

## 15. Example acceptance policy

As implementation progresses:

1. Every HUC0 example becomes a HUC0 parser/type-check/execute test.
2. Every HUC1 example receives an exact expected `.huc0` golden output.
3. Every undefined-behavior example is marked and is not assigned a required
   runtime result.
4. Every probable standard-library name remains explicitly provisional until
   its library proposal is accepted.
5. Every future reflection example remains non-normative until the compiler
   API is separately specified.
6. Examples that intentionally show an invalid form must immediately provide
   and explain the corrected form.
7. Generated names shown as `__huc_*` are illustrative; the architecture’s
   stable mangling algorithm determines their final spelling.
