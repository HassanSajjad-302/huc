# HUC Use Cases and Detailed Examples

Status: design guide

Applies to: the current HUC design; release 0.1 may implement only a subset

Related: [Implementation plan](../implementation-plan.md)

This guide explains what HUC is useful for and how its runtime and staging
features work together. It includes small examples of individual rules and
larger examples that resemble real applications.

The compiler does not exist yet. These examples describe the intended design.
As features are implemented, each example must become either an executable
test or a generation test that compares generated HUC0 with expected output
(a golden test).

Separate source files live in [examples/](examples/):

- [Staging and generics](examples/phases.huc1)
- [Expression arguments and insertion](examples/expression-arguments.huc1)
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
- inline values and raw `T*` pointers;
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
- `if1`, `for1`, and `while1`;
- `@` and `#`;
- `import` and `import1`;
- constructors named `init`;
- `copy` expressions, `copy` and `drop` methods, the `drop` statement, and
  the active flag of a local, set as `x.[active] = true;` or
  `x.[active] = false;`;
- the `[nocopy]` and `[norelocate]` type attributes, and `[fieldwise]` on
  `init` and on `copy`;
- family specialization with structural angle patterns;
- `compiler::error(message)` for explicit compile-time diagnostics.

Names under modules such as these are probable standard-library APIs:

```text
std::io
std::fs
std::text
std::collections
std::net
std::result
std::memory
std::process
std::target
```

They show how libraries could work. Their exact names, error types, allocator
APIs, and signatures are not yet settled.

Some terms used in the explanations:

- A **slot** or **place** is a storage location, such as a variable or field.
- A **pointee** is the object a pointer points to.
- **Relocation** transfers an Advanced value and makes its source inactive.
- A **family** describes a set of declarations selected by compile-time
  arguments. A **specialization** is one selected version.
- **Residual code** is the runtime code left after compile-time work.
  **Residualization** produces that code. **Materialization** writes a
  compiler-known value as valid HUC0 runtime syntax.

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

1. One partial-specialization model for structures, functions, and variables.
2. A generic `let` specialization that chooses the variable’s complete declaration,
   including a different type or mutation permission.
3. Typed phase conditions at module and type-body scope whose discarded bodies
   are never parsed.
4. Compile-time functions that return generated code, inserted with `#` and
   followed by a separately inspectable and independently parsed HUC0 round.
5. A normal generic `fn` call that generates and calls a runtime specialization, while
   the same call prefixed by `@` must run completely at compile time.
6. Fixed/read-only-by-default declarations, layer-specific `mut`, and fixed
   destructive relocation of Advanced values.

## 2. Use-case catalog

The examples below cover these use cases:

| Area | Use case |
|---|---|
| Runtime | Fixed-by-default local and field storage |
| Runtime | Mutable scalar, pointer slot, and pointee permissions |
| Runtime | Non-owning observation without lifetime tracking |
| Runtime | Explicit address-taking with unary `&` |
| Runtime | Deterministic cleanup of active values |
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
| HUC1 | Repeating declarations and statements with phase loops |
| HUC1 | Structure primary, partial, and full specialization |
| HUC1 | Function partial specialization |
| HUC1 | Variable specialization with different resulting types |
| HUC1 | Body-level compile-time checks and explicit diagnostics |
| HUC1 | Family argument deduction |
| HUC1 | Runtime residualization versus forced execution |
| HUC1 | Ordinary-function calls from compiler execution, with structures, pointers, and floats |
| HUC1 | Compile-time data persisting in `let1` storage across calls |
| HUC1 | Identical floating-point results at compile time and run time |
| HUC1 | In-place construction in raw storage during compile-time execution |
| HUC1 | Turning compile-time data into runtime code with `for1` and `@` |
| HUC1 | Undefined behavior and leaks reported as compile-time errors |
| HUC1 | Compiler-only helper functions and state |
| HUC1 | Local code values inserted with `#` in program and evaluation modes; module text published by program-only actions |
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

    // base += 1; // diagnostic: base is fixed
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
- Taking an inline value's address does not relocate it.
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

An ordinary function can receive `slot` directly; the integer round trip is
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

`inspect(&file)` observes the inline value. `consume(file)` transfers the
Advanced value and its cleanup obligation. The caller's source slot requires
binding `mut`.

Using `file` after `consume(file)` is a compile-time error. HUC does not
prevent saving the raw pointer from `inspect`, though. Using that pointer after
the source is transferred would access inactive storage, which is undefined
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
Transferring it moves the whole representation and makes the source and all
its fields inactive. No source bytes are cleared and no source cleanup runs.
At scope exit, `destination.output` is destroyed before `destination.input`.
Ordinary transfer out of an individual Advanced field remains prohibited.

### 3.5 Explicit deep copy

```huc
module examples.buffer_copy;

import std.memory as memory;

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

import std.memory as memory;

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

`Advanced` is a type category, not the name of a user-overridable constructor.
Transferring a value in that category performs **destructive relocation**:

1. Transfer the whole value's representation with bitwise relocation semantics.
2. Make the entire source and all its subobjects inactive.
3. Run neither the source's `drop` body nor its automatic field cleanup.

Source fields require no clearing. This rule does not depend on whether a
`copy` method, `drop`, `[nocopy]`, or an Advanced field made the structure
Advanced.

There is no user move constructor, move-assignment operator, or relocation
hook. Relocation assignment first cleans an active destination and then applies
the same fixed operation. Exact self-relocation is not a no-op: for a local
it is a compile-time error, and through a pointer it is undefined behavior.
Advanced copy assignment likewise destroys before copying into the
destination. When the right side needs the old value, mark it with `old`, or
prepare a separate replacement first.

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
user code. In particular,
the relocation does not write `-1` into `original.handle`: the whole source
object is inactive, so its cleanup is skipped.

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
inactive value.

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
a `mut T*`, then update their bookkeeping to exclude that inactive slot from
cleanup. Extraction does not clear the source bytes or change the pointer
address. The returned value takes responsibility for the resource.

The compiler does not cancel automatic local or field cleanup through pointer
aliases. Passing `&local` to an extracting function and then letting that
inactive local receive automatic cleanup is undefined behavior. Direct
Advanced moves from writable fields and indexed elements have the same
unchecked meaning as `*(&place)`. Source cleanup stays with the programmer;
no partial-lifetime tracking is added.

Use `init_at(pointer, value)` to initialize an extracted or otherwise
inactive slot, and `drop_at(pointer)` to destroy a live element without
freeing its backing storage. Both require `mut T*` and leave container
bookkeeping to the programmer. Ordinary indirect assignment instead assumes
a live destination and destroys its old value before replacement.

`take place` is useful when a source slot must remain live. For an Advanced
`T`, it extracts the old value and constructs `T()` directly in that slot.
For Basic values it simply copies, leaving the source unchanged:

```huc
let body: Buffer = take request.body; // writable field now holds Buffer()
let packet: Packet = take packets[index]; // needs Packet()
let address: Packet* = take pointer; // Basic: pointer is unchanged
```

A direct field or element move does not refill the source. Use
`init_at` to restore it, or adjust the container's live range before
cleanup. Ordinary assignment would destroy the inactive slot first.
See [the standalone extraction and take example](../huc0/examples/take-and-extraction.huc0).

A future custom relocation hook should be considered only if real
address-repair cases justify changing the fixed-transfer model.

### 3.9a Raw storage for containers

The core storage operations do not need a default or empty value of the
element type. This concrete inline optional uses the `File` type from the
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
constructs or destroys a `File`. A larger inline container uses a count rather
than a presence flag and reserves several slots. The bytes track neither
flag nor count. They are Basic; `OptionalFile` is Advanced, and `[nocopy]`
prevents duplicating the storage bytes instead of the managed payload.

This pop operation requires a relocatable element type. A Basic source
remains live after binding; a relocated Advanced source becomes inactive.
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
live prefix, free the old allocation without dropping its inactive Advanced
sources. Copied Basic sources need no cleanup. Allocators must
honor `align_of<T>()`, and `capacity * size_of<T>()` needs an overflow check.
Zero capacity can use null; avoid pointer arithmetic on it.

For compiler evaluation, `compiler::deallocate` requires every slot to be
inactive. Containers using that API must explicitly end copied Basic source
lifetimes too; the runtime reuse example above does not do that bookkeeping.

See
[the complete raw-storage contract](../huc0/huc0-specification.md#675-byte-arrays-as-object-storage)
and the [standalone inline-buffer example](../huc0/examples/arrays.huc0).

### 3.9b Conditional observation

These are alternatives, with `first` and `second` initially live Advanced
locals declared with binding `mut`:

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

### 3.11 Copy before transfer in one call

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

The checker does not predict condition results or connect separate conditions.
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

import std.fs as fs;
import std.io as io;
import std.result as result;
import std.text as text;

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
- early returns clean up still-active values.
- buffers and errors use ordinary value semantics.

The illustrative result-extraction methods must manage their initialized
payload state explicitly. Pointer extraction can transfer a manually managed
payload, but it does not disable automatic field cleanup. `init_at` and
`drop_at` provide payload lifetime operations; allocation and representation
remain library design choices. Direct Advanced field moves have the same
unchecked cleanup obligation. `take` is an option only when leaving a default
replacement is appropriate for that result's representation.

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

Compact HUC0:

```huc
struct PacketHeader {
    let kind: u16;
    let length: u16;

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

Use `let1` for target values and `compiler::error` for a layout
requirement. Query the size of the entire array so the target
layout must fit before the byte count is used.

```huc
module examples.storage;

import1 compiler;

struct Entry {
    let mut tag: u8;
    let mut value: u32;
}

let1 count: usize = 256;
let1 bytes: usize = size_of<Entry[count]>();

if1 (offset_of<Entry>(.value) != 4) {
    @compiler::error("Entry.value must start at byte 4");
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
`&table[3].value` so the runtime translator can check the path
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

### 4.5 Future: `for1` over a compile-time pack

Open-ended phase packs are not specified. This example shows possible future
syntax and its expected runtime output. The initial HUC1 grammar does not
accept it.

```huc
module examples.sum_constants;

fn sum_constants<Values: i32...>() -> i32 {
    let mut result: i32 = 0;

    for1 (let1 mut index: usize = 0; index < pack_size<Values>(); index += 1) {
        result += Values[index];
    }

    return result;
}

fn run() -> i32 {
    return sum_constants<10, 20, 12>();
}
```

Illustrative HUC0:

```huc
fn __huc_sum_constants_10_20_12() -> i32 {
    let mut result: i32 = 0;
    result += 10;
    result += 20;
    result += 12;
    return result;
}

fn run() -> i32 {
    return __huc_sum_constants_10_20_12();
}
```

Pack syntax, indexing, and `pack_size` are planned but should be implemented
after fixed-arity families. The loop uses the three-part `for1` header.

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

To reject a request instead, use an explicit compile-time diagnostic:

```huc
import1 compiler;

fn bounded_count<Count: usize>() -> usize {
    if1 (Count > 64) {
        @compiler::error("bounded_count requires Count <= 64");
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
[ordinary overload](huc1-specification.md#57-ordinary-overloads)
evaluates the argument. Explicit phase arguments and `@` inside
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

- an inline `i32`;
- a raw `Widget*`;
- a writable inline `Widget`.

Every primary, partial specialization, and full specialization uses the same
block form. The outer header names the family and its parameters or pattern;
it has no attributes or binding `mut`. The same-name inner declaration supplies
all variable properties, including the `Widget` instance's alignment above.
An empty-binder primary also keeps the block:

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
ordinary `let` declaration, mutation permissions, phase control, and HUC0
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

The invalid first version is retained deliberately to show the phase boundary.

## 6. Residualization and forced execution

### 6.1 One generic `fn`, two call modes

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
fn __huc_biased_add_5(left: i32, right: i32) -> i32 {
    return left + right + 5;
}

fn runtime_case(left: i32, right: i32) -> i32 {
    return __huc_biased_add_5(left, right);
}

fn compile_case() -> i32 {
    return 39;
}
```

The normal call produces a specialized runtime function and calls it at
runtime. `@` runs the call completely at compile time and writes its result
as a HUC0 value.

Only `biased_add<5>` needs a runtime definition here. The compiler prepares and
checks `biased_add<9>` in evaluation mode, but does not emit that specialization.
A later runtime reference would require its definition too. Both ordinary
functions, `runtime_case` and `compile_case`, remain in HUC0 even if nothing
calls them. Function families that are never requested remain deferred.

### 6.2 Deferred helper and evaluation island

`InlineArray` below is a probable later library family; it is used to show
phase-value materialization, not as a specified HUC primitive.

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

### 6.3 Reusing an ordinary function at compile time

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
`count_digits` only at compile time does not suppress its ordinary runtime
definition. Writing `@count_digits(12345)` directly would use the same evaluator.

The evaluator runs the runtime language: scalars including `c8` and floats,
structures with constructors, methods, `copy`, relocation, and `drop`, pointers
to compile-time objects, raw storage, and compile-time allocation. It excludes
runtime storage, foreign or native calls, untracked external state, and
numeric addresses. An ordinary function computes what it would compute at run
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
`compiler::allocate` while code runs in the compiler (HUC1 specification section 4.3).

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

`has_divisor` is an ordinary function with no marker. In the compiler it reads
the vector through a pointer, exactly as it would at run time, and it remains a
runtime function in HUC0. `extend_primes` names the `let1 mut`, so it is
deferred. `primes.push(n)` is an ordinary method updating the vector through
`self`.

The vector's buffer is a compile-time allocation owned by `primes`, so it
survives between the two calls, and the vector is destroyed at the end of the
translation unit. C++ would instead require the buffer to be freed before each
constant evaluation ends. Pointers into the buffer never reach runtime code;
section 6.7 turns the stored primes into runtime code instead.

### 6.5 Floating point gives the same bits in both phases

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
`*(slots + count)` before initializing it would be a compile-time diagnostic.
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

`for1` runs while the ordinary function is prepared, and each `@` reads one
stored prime, which becomes a `u32` literal. Only those literals reach HUC0;
the vector and its buffer stay in the compiler. An ordinary function is
prepared when encountered, so it sees the 25 primes stored by then.

### 6.8 Undefined behavior and leaks stop translation

These examples use a fixed array so the end of its storage is known.

```huc
module examples.compile_time_checks;

import1 compiler;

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
    let slots: mut i32* = compiler::allocate<i32>(4);
}

let1 quotient: i32 = checked_div(10, 2); // 5; report_error is not reached
let1 failed: i32 = checked_div(1, 0);    // diagnostic: foreign call reached
let1 too_big: i32 = plus_one(2147483647); // signed overflow during evaluation
let1 last: i32 = read_last();            // diagnostic: read one past the end
@lose_slots();                           // diagnostic: 4 slots leaked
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

### 6.9 A function as a phase argument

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
| The call for an ordinary function | Through the stored address | Directly by name |
| Copies of the code | One | One for each function |

## 7. Text generation examples

### 7.1 Code returned to the caller's `#`

```huc
module examples.callsite_insert;

import1 compiler;

fn counter_decl<>() -> compiler::Code {
    return compiler::local("let mut generated_counter: i32;");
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

`@` never inserts code. A function can still insert code into its own body:

```huc
fn answer<>() -> i32 {
    #compiler::local("let result: i32 = 42;");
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
`@counter_decl();` is rejected with a hint to use `#`, because an `@` statement
must have type `void` or `never`.

Code inserted into a type body becomes members of that type:

```huc
struct Tagged<T: auto> {
    let payload: T;
    #compiler::local("let tag: i32;");
}
```

Requesting `Tagged<i32>` creates its `tag` field, not a `tag` local in the
requesting function. Its module insertion anchor can still belong to the caller.

### 7.2 Module code from a builder

```huc
module examples.module_insert;

import1 compiler;

fn health_check_decl<>() -> compiler::Text {
    return "fn health_check() -> i32 { return 200; }";
}

fn run() -> i32 {
    @compiler::module_before(health_check_decl());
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

### 7.3 Program mode and evaluation mode

Both modes run during compilation. The difference is what the prepared code is
for: the HUC0 program or a private body executed by the compiler.

```huc
module examples.generation_modes;

import1 compiler;

fn generated_value<Extra: i32>() -> i32 {
    #compiler::local("let local: i32 = 40;");
    if1 (compiler::emitting()) {
        @compiler::module("fn generation_marker() -> i32 { return 1; }");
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

- The forced call prepares a private evaluation-mode body. The local insertion
  declares `local`, so evaluation returns `42`. The false phase branch skips the
  action, so no `generation_marker` is published.
- The runtime calls require the same specialization in program mode. Its local
  declaration appears inside the emitted function, and `generation_marker`
  appears after `main`, the original requesting top-level declaration. There
  is one definition of each, not one per runtime call.
- This remains true if the evaluation request is processed first. If only the
  forced call existed, neither function would be emitted for that request.

An unguarded module action in evaluation mode is an error. Skipped phase
branches are not parsed and make no names available. Evaluation cannot use a
helper while its declaration is pending after the active anchor. Once that
declaration has been published and checked, later evaluation can use it.
An ordinary `fn` follows the same mode rules, but
independently retains its normal HUC0 definition even when it is never called
at runtime.

"Once" applies to publishing one function or specialization's program-mode
output, not to code values globally. Two `#` statements or phase-loop
iterations both contribute output. Another specialization, such as
`generated_value<3>`, generates the same `generation_marker` text. Because the
declaration is identical, it is inserted once and both specializations share
it. A specialization that inserted a different `generation_marker` would get
a duplicate-declaration error showing both origins. Builders therefore need
distinct names only for declarations that differ.

A definition that needs generated module declarations at runtime can still be
evaluated if it takes a separate path in each mode. `compiler::emitting()`
returns `true` in program mode and `false` in evaluation mode:

```huc
module examples.mode_query;

import1 compiler;

fn square_decl<>() -> compiler::Text {
    return "fn square(x: i32) -> i32 { return x * x; }";
}

fn area<Scale: i32>(side: i32) -> i32 {
    if1 (compiler::emitting()) {
        @compiler::module_before(square_decl());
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

fn square(x: i32) -> i32;
// fn area<2>(side: i32) -> i32
fn __huc_area_2(side: i32) -> i32;

fn main() -> i32 {
    let live: i32 = __huc_area_2(4);
    return 18 + live;
}

// fn area<2>(side: i32) -> i32
fn __huc_area_2(side: i32) -> i32 {
    return 2 * square(side);
}

fn square(x: i32) -> i32 {
    return x * x;
}
```

The declaration of `square` is printed before `main`; its body follows it.
The evaluated `area<2>` takes the other branch, so `@area<2>(3)` becomes `18`.
Without the guard, its module action is an evaluation-mode error, even if a
runtime request has already published an identical helper.

The compiler does not compare the two branches; keeping their results
consistent is the programmer's responsibility. As with macros, builders that
read or change mutable `let1` state can also make a definition's emitted and
evaluated bodies differ.

### 7.4 A generated loop around an original block

```huc
module examples.generated_loop;

import1 compiler;

// The lower-level text builder remains useful without typed capture.
fn loop_forward_text<>(items: compiler::Text, item: compiler::Text, index: compiler::Text)
        -> compiler::Code {
    let c: compiler::Text = "__items_" + item;
    return compiler::around(
        "{ let " + c + ": auto = " + items + "; "
            + "for (let mut " + index + ": usize = 0; "
            + index + " < " + c + "->size(); " + index + " += 1) { "
            + "let " + item + ": auto = " + c + "->data() + " + index + ";",
        "} }",
    );
}

fn loop_forward<P: auto>(items: P, item: compiler::Text, index: compiler::Text)
        -> compiler::Code {
    return loop_forward_text(compiler::expr(items), item, index);
}

fn sum_visible(widgets: Vector<Widget>*) -> i32 {
    let mut total: i32 = 0;
    #loop_forward(widgets, "item", "index"); {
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
        let __items_item: Vector_Widget* = (widgets);
        for (let mut index: usize = 0; index < __items_item->size(); index += 1) {
            let item: Widget* = __items_item->data() + index;
            {
                if (item->hidden()) {
                    continue;
                }
                total += item->weight();
            }
        }
    }
    return total;
}
```

`compiler::around` returns code with one hole. HUC1 parses the text around the
hole together with the next source block, which fills it; the block is never
passed to `loop_forward`. `continue` runs the generated updates. `item` and
`index` stay local to the generated loop, so a second such loop in the same
function does not collide. The header is an ordinary C-style `for`. `around`
also supplies an outer scope that evaluates the container expression once,
and an `item` binding before the caller's block on each iteration. The block
keeps its ordinary `break`, `continue`, and `return` behavior.

A missing block after a `#` whose code has a hole is an error. A code value has
at most one hole, and the hole stands where a statement could. Names are not
made unique automatically; `__items_item` is derived from the caller's binding
name.

#### Typed dispatch and forwarding

`items` gets an expression binding because `widgets` is a runtime parameter.
Binding it resolves the type of `widgets`
without reading that pointer in the compiler. `compiler::expr(items)` returns
ordinary parenthesized text. `item` and `index` remain value parameters holding
compiler text. The same distinction works if the returned code is first stored
in a `let1` and inserted later; it is not special behavior attached to `#`.

The primary above uses a contiguous-container protocol. A user can provide a
partial specialization for a different traversal. For example, assume `Set<E>`
has `first()` returning a read-only node pointer or null, and each node has
`next()` and `value()` methods returning the next node and an `E*` respectively:

```huc
fn loop_forward<E: auto><Set<E>*>(
    items: Set<E>*,
    item: compiler::Text,
    index: compiler::Text,
) -> compiler::Code {
    let source: compiler::Text = compiler::expr(items);
    let c: compiler::Text = "__set_" + item;
    let cursor: compiler::Text = "__node_" + item;
    return compiler::around(
        "{ let " + c + ": auto = " + source + "; "
            + "let mut " + index + ": usize = 0; "
            + "for (let mut " + cursor + ": auto = " + c + "->first(); "
            + cursor + " != null; "
            + cursor + " = " + cursor + "->next(), " + index + " += 1) { "
            + "let " + item + ": auto = " + cursor + "->value();",
        "} }",
    );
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
can share a text-building helper using `compiler::expr(items)`; the loop body
need not be duplicated. An expression-bound pointer cannot be cast in executing
compiler code. Permission-dropping conversion during forwarding would be a
different rule from the current exact-type match, not an automatic consequence
of the ordinary value conversion in HUC1 specification section 5.7.

A wrapper can forward the expression without replacing it with the wrapper's
parameter name:

```huc
fn each<P: auto>(source: P, item: compiler::Text, index: compiler::Text)
        -> compiler::Code {
    return loop_forward(source, item, index);
}
```

With `#each(get_widgets(scene), "item", "index"); { ... }`, where `scene` is a
runtime binding, `get_widgets(scene)` is captured rather than called by the
compiler. Its text initializes the generated container binding
once at execution time. Calling `source->size()` inside `each` would instead
be an error: there is no vector object there. The text builder generates such
method calls for later execution. In contrast, an argument `get_widgets()` with
no runtime inputs is a compiler value computation. If it reads runtime storage,
that evaluation is an error, not a reason to silently capture it. Use the text
builder for a runtime call that has no runtime inputs.

#### One parameter, either binding kind

The declaration does not select value versus expression binding. Query the
current call's binding kind to support both. This builder accepts either a
runtime expression or an already-computed `compiler::Text`:

```huc
fn source_text<T: auto>(argument: T) -> compiler::Text {
    if1 (compiler::is_expr_param(argument)) {
        return compiler::expr(argument);
    } else {
        return argument;
    }
}

fn emit_use(pointer: Widget*) -> void {
    let1 written: compiler::Text = "pointer";
    let1 from_expression: compiler::Text = source_text(pointer);
    let1 from_value: compiler::Text = source_text(written);
}
```

The value branch requires `T` to be `compiler::Text`; another actual value type
would need its own conversion or a different body. For the expression branch,
that return conversion is not checked because `if1` discards the other branch.
Unlike an ordinary `if`, `if1` lets the two kinds use different operations.

The query accepts one parameter name, optionally parenthesized. A call can mix
both kinds: `loop_forward(widgets, "item", "index")` has an expression-bound
first parameter and two value-bound parameters. Type and binding kind are
known during preparation, but ordinary parameter values and captured text are
not. `compiler::expr` therefore runs in the executing builder, not behind an
`@` inside its body.

An actual object may call its supported methods in the value branch; an
expression-bound object may not. A plain `let` local inside an executing
compiler function is an actual object too, and forwarding it keeps a value
binding. In a retained runtime definition, the query is false for all ordinary
parameters; it does not change runtime calls or make their values readable by
the compiler. The [standalone example](examples/expression-arguments.huc1)
tests both binding kinds with the same parameter type as well.

That example deliberately uses an ordinary `increase(value: i32)` to test both
requests. `@increase(10)` and runtime `increase(10)` take the value branch and
produce `11`. If `number` is a runtime binding, `@increase(number)` instead
receives a description of `number`, not its integer value; the example's
expression branch returns `-1`. The difference is intentional and explicit in
its `if1`, not a different meaning of integer addition. An angle header defers
preparation; it is not required to query a parameter's binding kind.

#### Text lookup and ordinary lifetimes

The returned text is not a bound AST. If generated declarations shadow a name
in it, ordinary insertion-site lookup applies, even if the new binding has
the same type and passes all checks. Out-of-scope names diagnose at insertion;
there is no capture-specific lifetime check. A code value can be retained
after its builder returns, and insertion need not occur in its original scope.

For example, suppose the captured text is `(count)` and the source `count` was
`7`. This generated code reads the new `count`, not the captured declaration:

```huc
let count: i32 = 7;
{
    let count: i32 = 9;
    let __saved: i32 = (count); // Inserted expression now reads 9.
    use(__saved);
}
```

A useful builder idiom is to bind the expression before adding declarations
that could shadow its names, then use only that saved value:

```huc
let count: i32 = 7;
{
    let __saved: i32 = (count); // Insert first: reads 7, exactly once.
    {
        let count: i32 = 9;
        use(__saved);
    }
}
```

The loop builder follows this pattern by binding the container before declaring
its index and item. Prefer `__`-prefixed names for builder-authored helpers and
keep them distinct from names in the captured expression and surrounding code.
This is only a naming recommendation: the compiler does not reserve that prefix
for builders or enforce collision avoidance. The author remains responsible.
It does not provide hygiene or restore bindings already shadowed at insertion.

Repeated insertion can repeat side effects. Neither capturing an expression
nor storing its text owns the represented object. Ordinary generated bindings
can nevertheless own temporaries, including Advanced containers:

```huc
fn with_owned_value<T: auto>(value: T) -> compiler::Code {
    return compiler::around(
        "{ let mut owned: auto = " + compiler::expr(value) + ";",
        "}",
    );
}

fn process_created(count: usize) -> void {
    #with_owned_value(make_vector(count)); {
        #loop_forward(&owned, "item", "index"); {
            inspect(item);
        }
    }
}
```

Here `count` is runtime input, so `make_vector(count)` is captured and inserted
as the initializer of `owned`. Construction and destruction follow the existing
destination and scope rules. The original block may contain HUC1 constructs,
so its nested `#` is prepared normally;
neither builder emits HUC1 text. There is no automatic lifetime extension or
ban on temporary container expressions. For pointer-valued expressions, keeping
the pointee alive remains the programmer's responsibility.

Value parameters continue to receive actual compiler values, including objects
declared with plain `let` inside compiler execution. A direct `let1` object or
literal selects a value binding, not an expression binding. The same parameter
can receive either on separate calls; the body must support the selected kind.
Use the text builder directly when the input is already `compiler::Text`, or a
wrapper such as `source_text` above.

#### Captured calls to generic functions

If `make_vector` above is a function family, `compiler::expr(value)` renders its
selected specialization's concrete HUC0 name, not `make_vector<...>(count)`.
That name is assigned by the same naming machinery used by the final printer.
Inserted text resolves it to the already-selected concrete signature and, if
the call is retained in the program, requests the runtime definition normally.
The standalone HUC0 output contains that definition. A builder must reuse the
rendered text rather than guess a mangled name; merely keeping the text without
inserting it does not demand runtime emission.

This concrete-name rule does not preserve the binding of the ordinary argument
name `count`. That part of the rendered call still uses insertion-site lookup.

#### Beyond loops: a scoped lock around the caller's block

Assume a library provides `Mutex` and an Advanced `LockGuard`. Constructing
`LockGuard(mutex)` locks the supplied mutex; its `drop` unlocks it. The code
builder below does not need to know or inspect the statements it protects:

```huc
fn locked<>(mutex: compiler::Text) -> compiler::Code {
    return compiler::around(
        "{ let __lock_guard: LockGuard = LockGuard(" + mutex + ");",
        "}",
    );
}

fn consume_if_ready(mutex: mut Mutex*, queue: mut Queue*) -> void {
    #locked("mutex"); {
        if (queue->empty()) {
            return;
        }
        queue->consume_next();
    }
}
```

The inserted code is equivalent to:

```huc
fn consume_if_ready(mutex: mut Mutex*, queue: mut Queue*) -> void {
    {
        let __lock_guard: LockGuard = LockGuard(mutex);
        {
            if (queue->empty()) {
                return;
            }
            queue->consume_next();
        }
    }
}
```

Both the early `return` and normal completion destroy the guard and unlock
the mutex. A `break`, `continue` or `goto` leaving this scope would do so too. These
remain control transfers in the caller, not returns from a callback. This is
an example of a library using ordinary destruction, not a new locking feature
in the language.

The text after the hole is ordinary code, **not** a `finally` clause. Writing
an explicit unlock there would skip it on early return; the guard is what
provides cleanup. On a fatal runtime error, pending cleanup need not run.
The example assumes the caller does not use the helper's `__lock_guard`
name. `around` does not provide automatic name hygiene.

#### Labels in nested wrappers

Suppose a generator needs one exit for the current row and another
for the whole page. A helper can take the name of the exit as text.
Assume `draw_row` and `finish_page` are declared before `render`.

```huc
import1 compiler;

fn with_exit<>(name: compiler::Text) -> compiler::Code {
    return compiler::around("{ ", " label " + name + ": {} }");
}

fn render(cancelled: bool, skip_row: bool) -> void {
    #with_exit("page_done"); {
        #with_exit("row_done"); {
            if (cancelled) { goto page_done; }
            if (skip_row) { goto row_done; }
            draw_row();
        }
        finish_page();
    }
}
```

The wrapper supplies a block around the original block. Its label
belongs to that surrounding scope, after the original block.
The emitted `render` has this structure.

```huc
fn render(cancelled: bool, skip_row: bool) -> void {
    {
        {
            {
                {
                    if (cancelled) { goto page_done; }
                    if (skip_row) { goto row_done; }
                    draw_row();
                }
                label row_done: {}
            }
            finish_page();
        }
        label page_done: {}
    }
}
```

Cancellation skips both calls. Skipping just the row still runs
`finish_page()`. Reusing `done` for both names would cause a shadowing
error even with the extra braces. The
[sibling example](huc1-specification.md#582-labels-after-preparation)
shows when a generator may safely reuse a label.

### 7.5 Generated text is prepared as HUC1

```huc
@compiler::module("if1 (true) { fn generated() -> i32 { return 1; } }");
```

At a module-level program-preparation site this is valid. HUC1 prepares the
generated phase branch and retains an ordinary function. It may also process
generated families, impls, or specialize declarations valid at that position.
Local generation can contain phase constructs too. Resource limits terminate
unbounded recursive generation. HUC0 independently rejects residual phase
constructs: only the prepared runtime result crosses the textual boundary.

Errors retain the generated span, action/# site, and builder call chain. The
original block wrapped by around keeps its original locations and aliases.

### 7.6 Nested requests share the original module insertion anchor

```huc
module examples.nested_generation;

import1 compiler;

fn generated() -> i32; // Available to B's lexical lookup, before its body.

fn B<Tag: i32>() -> i32 {
    return generated() + Tag;
}

fn A<Tag: i32>() -> i32 {
    if1 (compiler::emitting()) {
        @compiler::module("fn generated() -> i32 { return 42; }");
    }
    return B<Tag>();
}

fn main() -> i32 {
    return A<0>();
}

fn later() -> i32 {
    return @B<0>();
}
```

The forward makes B's runtime call valid without seeing a later declaration.
Preparing main requests A, then B; both inherit main's anchor. The definition
of generated is published after main, so a compiler call to B inside main
would fail: it needs the body. The call in later succeeds. A's placed names
would not otherwise become B's lexical names, so module-before alone cannot
replace this source forward. A/B forwards print before main; their bodies print
after it, before the queued generated definition.

### 7.7 Imported families can use caller-defined types

In `library/read.huc1`:

```huc
module library.read;

import1 compiler;

pub fn read_value<T: auto>(item: T*) -> i32 {
    @compiler::module_before("fn bonus() -> i32 { return 1; }");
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

fn bonus() -> i32;
// fn read_value<app::main::UserType>(item: app::main::UserType*) -> i32
fn __huc_read_user(item: app::main::UserType*) -> i32;

module app.main;

struct UserType {
    let value: i32;
    fn init(&mut self, value: i32) : value = value {}
}

fn main() -> i32 {
    let item: UserType = UserType(41);
    return library::read::__huc_read_user(&item);
}

module library.read;

// fn read_value<app::main::UserType>(item: app::main::UserType*) -> i32
fn __huc_read_user(item: app::main::UserType*) -> i32 {
    return item->value + bonus();
}

fn bonus() -> i32 {
    return 1;
}
```

`bonus` is declared before main and defined after it, in the library namespace.
The unguarded action makes a compiler call to read_value invalid; a dual-mode
version would use an emitting guard and a separate evaluation path.
Repeated `module` sections simply select naming scopes; they do not reload
files. Imports and their short aliases have been resolved away. The standalone
HUC0 translator accepts this entire file without access to the original HUC1.
Original file offsets remain intact in source maps; the flattened layout has
its own output positions.

## 8. Large case study: target-specialized small vector

This case study uses aligned byte arrays for inline capacity and probable
allocator APIs for heap capacity. `Inline` must be positive; a zero-capacity
specialization would omit the inline-storage field.

This example combines:

- a family selected by element type and inline capacity;
- fixed-by-default fields;
- explicitly managed spill storage;
- phase-selected layout;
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

import std.memory as memory;
import std.io as io;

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
        // heap_values later frees its allocation; inline_values adds no drops.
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
- The general form contains an inline resource-managing spill buffer.
- Growth transfers live elements into inactive destination slots; Basic source
  lifetimes are ended explicitly, and Advanced source cleanup is skipped.
- Neither form caches pointers into its own inline region, so whole-container
  relocation does not leave an internal pointer aimed at old storage.
- HUC does not add bounds or dangling-pointer checks.
- The backend sees only concrete HUC0 structures.

## 9. Large case study: embedded register map

A hardware description often needs many nearly identical volatile accessors.
They use `volatile_load` and `volatile_store`, so the optimizer keeps every
access ([C integration](../huc0/c-integration.md), section 4.2).
The bootstrap reflection library is not available yet, so HUC1 text generation
can serve as the initial mechanism.

The probable compiler text helper `format` below is illustrative.

```huc
module case_studies.uart_registers;

import1 compiler;

struct RegisterSpec<> {
    let name: compiler::Text;
    let offset: usize;
    let writable: bool;

    fn init(&mut self,
        name: compiler::Text,
        offset: usize,
        writable: bool,
    )
        : name = name,
          offset = offset,
          writable = writable,
    {
    }
}

fn register_text<>(spec: RegisterSpec<>) -> compiler::Text {
    let read: compiler::Text = compiler::format(
        "fn read_{0}(base: u32*) -> u32 { return volatile_load(&base[{1}]); }",
        spec.name,
        spec.offset / 4,
    );
    if (spec.writable) {
        return compiler::format(
            "fn write_{0}(base: mut u32*, value: u32) -> void { volatile_store(&base[{1}], value); }",
            spec.name,
            spec.offset / 4,
        ) + read;
    }
    return read;
}

@compiler::module(register_text(RegisterSpec<>("status", 0x00, false)));
@compiler::module(register_text(RegisterSpec<>("control", 0x04, true)));
@compiler::module(register_text(RegisterSpec<>("baud", 0x08, true)));

fn initialize_uart(base: mut u32*, baud: u32) -> void {
    write_control(base, 0);
    write_baud(base, baud);
    write_control(base, 1);
}
```

Expected generated declarations conceptually include:

```huc
fn read_status(base: u32*) -> u32 {
    return volatile_load(&base[0]);
}

fn write_control(base: mut u32*, value: u32) -> void {
    volatile_store(&base[1], value);
}

fn read_control(base: u32*) -> u32 {
    return volatile_load(&base[1]);
}

fn write_baud(base: mut u32*, value: u32) -> void {
    volatile_store(&base[2], value);
}

fn read_baud(base: u32*) -> u32 {
    return volatile_load(&base[2]);
}
```

Usefulness:

- offsets are computed once;
- read-only registers receive no writer;
- the HUC0 output is inspectable;
- the runtime operations remain unchecked and compile to volatile loads and
  stores;
- future structured generation can replace raw formatting without changing the
  two-stage architecture.

`compiler::format` and construction of compiler-resident records
belong to the future compiler-library proposal; this case study records the
intended experience, not bootstrap API commitments beyond code values and `#`.

## 10. Large case study: protocol messages

This example uses structure families to choose wire storage and phase control
to include optional protocol features.

```huc
module case_studies.protocol;

import std.io as io;
import std.net as net;
import std.result as result;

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

This case demonstrates module-scope generation and direct runtime dispatch.
Text generation requires building source text by hand. The future structured
compiler API is intended to add name hygiene: generated names would not
accidentally clash with or refer to existing names.

```huc
module case_studies.commands;

import1 compiler;
import std.io as io;
import std.text as text;

fn command_build(arguments: text::Text) -> i32 {
    io::print("building ");
    io::print_line(arguments);
    return 0;
}

fn command_clean(arguments: text::Text) -> i32 {
    io::print("cleaning ");
    io::print_line(arguments);
    return 0;
}

fn command_test(arguments: text::Text) -> i32 {
    io::print("testing ");
    io::print_line(arguments);
    return 0;
}

fn dispatcher_text<>() -> compiler::Text {
    return
        "fn dispatch(name: std::text::Text, "
        "mut arguments: std::text::Text) -> i32 {"
        "  if (name == \"build\") { return command_build(arguments); }"
        "  if (name == \"clean\") { return command_clean(arguments); }"
        "  if (name == \"test\") { return command_test(arguments); }"
        "  std::io::error_line(\"unknown command\");"
        "  return 2;"
        "}";
}

@compiler::module(dispatcher_text());
```

The generated text spells `std::text::Text` and `std::io::error_line` in
full. Module paths in generated text are canonical names; the file's import
aliases `text` and `io` are not consulted for them (HUC1 specification section 3.2). The
handwritten functions above still use the aliases.

Usefulness:

- the registry is generated once;
- the generated HUC0 dispatch function can be inspected and tested;
- no runtime reflection table is required;
- future reflection can discover functions carrying command metadata rather
  than manually listing them.

## 12. Large case study: ECS component storage

Entity-component systems often need type-directed storage. The following
illustrates a family that selects value-parameter handling for Basic and
Advanced components, while storing both inline.

The reflection call below is a probable future compiler type query.

```huc
module case_studies.ecs;

import1 compiler;
import std.collections as collections;
import std.memory as memory;

struct Position {
    let mut x: f32;
    let mut y: f32;
    fn init(&mut self, x: f32, y: f32) : x = x, y = y {}
}

struct Sprite {
    let texture: u32;
    let mut pixels: memory::ByteBuffer;

    fn init(&mut self, texture: u32, mut pixels: memory::ByteBuffer)
        : texture = texture,
          pixels = pixels,
    {
    }
}

struct ComponentStore<T: auto> {
    if1 (compiler::type<T>().is_advanced()) {
        let mut values: collections::Vector<T>;

        fn add(&mut self, mut value: T) -> usize {
            self.values.push(value);
            return self.values.size() - 1;
        }

        fn get(&self, index: usize) -> T* {
            return self.values.pointer_at(index);
        }
    } else {
        let mut values: collections::Vector<T>;

        fn add(&mut self, value: T) -> usize {
            self.values.push(value);
            return self.values.size() - 1;
        }

        fn get(&self, index: usize) -> T* {
            return self.values.pointer_at(index);
        }
    }

    fn init(&mut self) {
    }
}

struct World {
    let mut positions: ComponentStore<Position>;
    let mut sprites: ComponentStore<Sprite>;

    fn init(&mut self) {
    }
}
```

This exact query needs the future reflection API, so it is outside the
first implementation. It shows why HUC plans to provide stable type metadata:

- Basic components can be stored inline.
- Advanced components transfer into storage and receive exactly-once cleanup.
- users interact with a uniform `get` observer;
- each concrete store is generated in HUC0;
- runtime storage contains no reflection metadata.

## 13. Future compiler/reflection use cases

The APIs in this section are proposals, not current language rules. They
describe the capabilities required from the future `import1 compiler` design.

### 13.1 Environment inspection

```huc
import1 compiler;

fn report_environment<>() -> void {
    let environment: compiler::Environment = compiler::current_environment();

    let target: compiler::Target = environment.target();
    compiler::log(target.triple());
    compiler::log(environment.language_revision());

    let modules: auto = environment.modules();
    let mut index: usize = 0;
    for (; index < modules.size(); index += 1) {
        let module: compiler::Module = modules[index];
        compiler::log(module.qualified_name());
    }
}

@report_environment();
```

The function runs in a compiler call, so its body calls the compiler library
directly. The standalone `@` statement returns `void` and inserts nothing.

Required design properties:

- immutable snapshots;
- stable module/declaration IDs;
- explicit target and feature data;
- deterministic enumeration;
- tracked access to external build inputs;
- no exposure of host pointers or internal compiler data structures.

### 13.2 Serializer generation

```huc
import1 compiler;

fn serializer<>(target_type: compiler::Type) -> compiler::Code {
    let record: compiler::Class = target_type.as_class();
    let fields: auto = record.fields();
    let mut body: compiler::Code = compiler::Code();
    let mut index: usize = 0;
    for (; index < fields.size(); index += 1) {
        let field: compiler::Field = fields[index];
        if (!field.attributes().contains("skip")) {
            body = (old body) + compiler::statement(
                "writer.write_field({name}, value.{field})",
                field.name(),
                field.identifier(),
            );
        }
    }
    return compiler::function("serialize_" + record.name(), body);
}

#serializer(compiler::type<Packet>());
```

The future structured API should eventually replace strings and provide:

- typed statements and expressions;
- identifier hygiene;
- declaration construction;
- explicit validation/commit;
- origin tracking;
- current-scope and module-scope insertion.

### 13.3 RPC generation

A compiler tool could:

1. enumerate functions carrying an `rpc` attribute;
2. inspect parameter and result types;
3. generate request and response message structures;
4. generate client stubs;
5. generate server dispatch;
6. generate a schema document as a tracked build artifact;
7. emit all runtime code as ordinary HUC0.

The important HUC boundary is that the reflection handles remain compiler-only.
The executable contains only explicitly generated runtime types and functions.

### 13.4 Database and configuration schemas

Reflection-driven generators could produce:

- SQL column mappings;
- migration validators;
- command-line parsers;
- environment-variable loaders;
- JSON/TOML codecs;
- configuration documentation;
- default-value tables.

Compile-time queries must register any read schema file as a build dependency,
including its content hash.

### 13.5 Static analysis and “questions”

The compiler library should allow phase code to ask questions such as:

- Which types contain Advanced fields?
- Which functions consume an Advanced parameter?
- Which structures have a `drop` method?
- Which declarations and attributes exist in each imported module?
- Which statements perform unchecked pointer arithmetic?
- Which generated declarations originated from this family?
- Which concrete specializations exist?
- Which modules depend on a selected declaration?

Answers are objects describing checked code or read-only query results, not
direct access to the compiler's internal containers.

Possible tools include:

- API documentation generators;
- ABI reports;
- ownership audits;
- custom project lints;
- call-graph exporters;
- generated tests;
- serialization completeness checks;
- plugin/command registries.

## 14. Comparison with other language mechanisms

| HUC facility | Typical alternative elsewhere | HUC’s direct contract |
|---|---|---|
| `init` / `copy` / `drop` methods | C++ special members, RAII wrappers | Custom construction, explicit logical copy, and cleanup |
| `[nocopy]` / `[norelocate]` | Deleted C++ copy or move constructors | Forbid copying or relocation, respectively. Non-relocatable results are built in their final place across calls |
| `drop` statement | Rust's `drop`, C++ scope blocks | End a local early, with its cleanup, under checked use |
| `x.[active] = false;` / `x.[active] = true;` | Rust's `mem::forget` and `MaybeUninit::assume_init` | Set the compiler's flag for a local; nothing is built or destroyed |
| `[noinit]` | An uninitialized C local, Rust's deferred `let`, `MaybeUninit<T>` | No first value; a local is checked until it is built, with no wrapper type |
| Fixed destructive relocation | C++ move constructors and move assignment | Bitwise non-failing transfer of inline Advanced values that ends the source lifetime, with no user hook or value-category overload |
| Layered `mut` | const qualifiers, mutable references, capabilities | Slot and pointee permissions remain visually separate |
| `if1` in a type body | conditional members, macros, template/static conditionals | Selected declarations become normal HUC0; discarded body is not parsed |
| Type queries with `if1` | C++ type traits and `requires` clauses, Rust trait bounds | A member such as `copy` exists only in specializations whose types support it |
| generic `fn` partial specialization | overloads, traits, macros | Same primary/partial/full mechanism as structure and variable families |
| generic `let` | variable templates, macros, generated locals | Selected leaf is a complete ordinary `let`, including type and mutation permissions |
| `@family<T>(...)` | constant evaluation or interpreter call | Same family either residualizes or must fully execute |
| Text generation | macros, mixins, compiler plugins | Functions return local Code or module Text; explicit sites prepare generated HUC1 |
| Printable HUC0 boundary | internal compiler IR or generated source | Second public translator parses the exact intermediate source |
| Future semantic reflection | procedural macros, plugins, build generators | Stable compiler-only semantic snapshots plus explicit insertion |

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
