# Example: Fused Column Math on CPU, Threads, and GPU

Status: illustrative design example. It relies on planned and hypothetical
features, listed in section 8.

A physics step needs the net force on every particle:

```huc
let total: Column = gravity + wind + drag + thrust;
```

With ordinary binary operators, this line allocates three columns and passes
over memory three times. In this example, the whole chain becomes one call
that allocates once and runs one loop. The loop is generated for the backend
chosen at build time: SIMD code on the CPU, CPU worker threads, or a GPU
kernel. Switching backends never changes user code.

The work is split three ways:

| Part | Written by | Contains |
|---|---|---|
| `std.kernel` | Library author, once | Build settings, operand helpers, and one loop per backend |
| `sum_at` | User | The math for one vector of positions |
| `operator+` | User | A length check, the result allocation, and one call into the library |

The code is listed in declaration order. Every type is declared before the
loops that use it: `Target` before the library loops, and `Column` before the
fused operator.

## 1. The backend library

Deferred `struct` and `fn` declarations hold and compute build settings, with
`let1` retaining their compiler values. Compiler-only fields keep `Target<>`
out of runtime storage. Generic `fn` families generate the runtime code. The library needs
no raw text generation, so every generated function is type-checked as it is
built. Section 5 describes the build options.

```huc
module std.kernel;

import std.cpu as cpu;
import std.gpu as gpu;
import std.memory as memory;
import std.pool as pool;
import1 compiler;

// ---- Build settings: compile-time only ----

struct Target<> {
    let mut backend: compiler::Text;             // "cpu", "threads", or "gpu"
    let mut isas: compiler::List<compiler::Isa>; // CPU instruction sets, best first
    let mut block: usize;                        // GPU threads per block
    let mut wait: bool;                          // whether map waits for GPU work
}

fn selected_target<>() -> Target<> {
    let platform: compiler::Platform = compiler::target();
    let mut chosen: Target<> = Target<>();
    chosen.backend = compiler::option("kernel.backend", "cpu");
    if (compiler::option("kernel.dispatch", "build") == "runtime") {
        chosen.isas = platform.dispatch_isas(); // for example AVX-512, AVX2, SSE4.2
    } else {
        chosen.isas = compiler::list(platform.isa()); // this build's instruction set
    }
    chosen.block = compiler::option_usize("kernel.block", 256);
    chosen.wait = compiler::option("kernel.gpu_wait", "true") == "true";
    return chosen;
}

let1 target: Target<> = @selected_target();

// ---- Memory: GPU-visible for "gpu", aligned host memory otherwise ----

pub fn allocate_f32(count: usize) -> mut f32* {
    if1 (target.backend == "gpu") {
        return gpu::allocate_managed<f32>(count);
    } else {
        return memory::allocate_aligned<f32>(count, 64);
    }
}

// On a GPU, the memory is released only after queued work that uses it.
pub fn free_f32(values: mut f32*, count: usize) -> void {
    if1 (target.backend == "gpu") {
        gpu::free_managed<f32>(values, count);
    } else {
        memory::free_aligned<f32>(values, count);
    }
}

// Waits for queued GPU work. The host calls it before reading a result
// when kernel.gpu_wait is false.
pub fn wait() -> void {
    if1 (target.backend == "gpu") {
        gpu::wait();
    }
}

// ---- Operands ----

// A view is what the loops read: a column becomes its element pointer, and a
// scalar stays a value. Both are Basic, so both can be passed to a GPU.
pub fn view<T: auto>(operand: T*) -> f32* {
    return operand->data();
}

fn view<><f32>(operand: f32*) -> f32 {
    return *operand;
}

// One vector of elements starting at i. A scalar fills every lane.
pub fn read<V: auto, T: auto>(source: T, i: usize) -> V {
    if1 (is_same<T, f32>()) {
        return simd_splat<V>(source);
    } else {
        return simd_load<V>(source + i);
    }
}

// The length shared by the column operands. Scalars have no length.
pub fn common_length<Parts: auto...>(parts: Parts*...) -> usize {
    let mut n: usize = 0;
    let mut seen: bool = false;
    let1 mut k: usize = 0;
    for1 (; k < pack_size<Parts>(); k += 1) {
        if1 (!is_same<Parts[k], f32>()) {
            if (seen && parts[k]->size() != n) {
                panic("column lengths differ");
            }
            n = parts[k]->size();
            seen = true;
        }
    }
    return n;
}

// ---- Cross-lane operations ----

// The sum of all lanes, the building block for reductions.
fn reduce_add<V: auto>(v: V) -> f32 {
    return simd_reduce_add(v); // CPU: SIMD instructions
}

// GPU: the B lanes are spread over a block's threads. Each warp combines its
// lanes with shuffles, then the warps combine through shared memory.
fn reduce_add<B: usize><gpu::Lanes<f32, B>>(v: gpu::Lanes<f32, B>) -> f32 {
    let mut x: f32 = gpu::own_lane(v); // 0 for a masked lane
    let mut k: usize = gpu::warp_size() / 2;
    while (k > 0) {
        x += gpu::shuffle_down(x, k);
        k /= 2;
    }
    let partial: mut f32* = gpu::shared<f32, B>();
    if (gpu::lane_in_warp() == 0) {
        partial[gpu::warp_in_block()] = x;
    }
    gpu::sync(); // every thread of the block waits here
    let mut total: f32 = partial[0];
    let mut w: usize = 1;
    while (w < B / gpu::warp_size()) {
        total += partial[w];
        w += 1;
    }
    return total;
}

// ---- Loops. Body<V>(i, views...) computes one vector of results from i. ----

// One instruction set: whole vectors, then the remaining elements one at a
// time. The instruction set supplies the vector type.
fn cpu_loop<Body: auto, Isa: compiler::Isa, Views: auto...>(
    begin: usize,
    end: usize,
    out: mut f32*,
    views: Views...,
) -> void {
    @compiler::enable_features(Isa); // compile this function for Isa
    let1 V: compiler::Type = Isa.vector<f32>();
    let step: usize = simd_lanes<V>(); // read at run time for a scalable V
    let mut i: usize = begin;
    while (i + step <= end) {
        simd_store(out + i, Body<V>(i, views...));
        i += step;
    }
    while (i < end) {
        simd_store(out + i, Body<simd<f32, 1>>(i, views...));
        i += 1;
    }
}

// One loop per instruction set in target.isas. for1 turns the list into
// run-time checks, best first; the last set is the fallback.
fn cpu_dispatch<Body: auto, Views: auto...>(
    begin: usize,
    end: usize,
    out: mut f32*,
    views: Views...,
) -> void {
    let1 mut index: usize = 0;
    for1 (; index < target.isas.size(); index += 1) {
        let1 isa: compiler::Isa = target.isas[index];
        if1 (isa == target.isas.last()) {
            cpu_loop<Body, isa>(begin, end, out, views...);
        } else {
            if (cpu::supports(isa.id)) {
                cpu_loop<Body, isa>(begin, end, out, views...);
                return;
            }
        }
    }
}

// GPU: each block computes one block-wide vector, with lane t in thread t.
fn gpu_entry<Body: auto, Views: auto...>(n: usize, out: mut f32*, views: Views...) -> void {
    let base: usize = gpu::block_index() * target.block;
    gpu::limit_lanes(n - base); // masks the extra lanes of a partial last block
    simd_store(out + base, Body<gpu::Lanes<f32, target.block>>(base, views...));
}

// The single entry point. Only the branches for the build's settings are parsed.
pub fn map<Body: auto, Views: auto...>(n: usize, out: mut f32*, views: Views...) -> void {
    if1 (target.backend == "gpu") {
        let blocks: usize = (n + target.block - 1) / target.block;
        gpu::launch<gpu_entry<Body, Views...>>(blocks, target.block, n, out, views...);
        if1 (target.wait) {
            gpu::wait();
        }
    } else {
        if1 (target.backend == "threads") {
            // Each worker runs cpu_dispatch on its own [begin, end) chunk.
            pool::for_chunks(n, cpu_dispatch<Body, Views...>, out, views...);
        } else {
            cpu_dispatch<Body>(0, n, out, views...);
        }
    }
}
```

## 2. The user module

```huc
module physics.forces;

import std.kernel as kernel;
import1 compiler;

// One f32 value per particle. Column owns its buffer and declares drop,
// so it is Advanced: binding it elsewhere moves it.
struct Column {
    let values: mut f32*;
    let length: usize;

    fn init(length: usize)
        : values(kernel::allocate_f32(length)),
          length(length),
    {
    }

    fn size() -> usize {
        return this->length;
    }

    fn data() -> f32* {
        return this->values;
    }

    fn data_mut() mut -> mut f32* {
        return this->values;
    }

    fn drop() mut -> void {
        kernel::free_f32(this->values, this->length);
    }
}

// The math for one vector of positions: views[0] + views[1] + ..., in order.
fn sum_at<V: auto, Views: auto...>(i: usize, views: Views...) -> V {
    let mut sum: V = kernel::read<V>(views[0], i);
    let1 mut k: usize = 1;
    for1 (; k < pack_size<Views>(); k += 1) {
        sum += kernel::read<V>(views[k], i);
    }
    return sum;
}

// One call for a whole chain such as gravity + wind + drag + thrust.
fn operator+<Parts: auto...>(parts: Parts*...) -> Column {
    let n: usize = kernel::common_length(parts...);
    let mut out: Column = Column(n);
    kernel::map<sum_at>(n, out.data_mut(), kernel::view(parts)...);
    return out;
}

// The load_* functions fill columns from the simulation state; not shown.
fn net_force(count: usize) -> Column {
    let gravity: Column = load_gravity(count);
    let wind: Column = load_wind(count);
    let drag: Column = load_drag(count);
    let thrust: Column = load_thrust(count);
    return gravity + wind + drag + thrust;
}

fn shift(values: Column*, offset: f32) -> Column {
    return *values + offset; // offset is added to every element
}
```

The backend is a build option:

```text
huc build app.huc1                                   # CPU: this build's instruction set
huc build app.huc1 --option kernel.dispatch=runtime  # CPU: best instruction set at run time
huc build app.huc1 --option kernel.backend=threads   # worker threads, each running SIMD code
huc build app.huc1 --option kernel.backend=gpu       # NVIDIA GPU
huc build app.huc1 --option kernel.backend=gpu --option gpu.vendor=amd  # AMD GPU
```

## 3. What `gravity`, `wind`, `drag`, and `thrust` are

Each is a `Column` local in `net_force`. A `Column` owns a heap buffer of `f32`
values, allocated through `kernel::allocate_f32` and freed in `drop`. Declaring
`drop` makes `Column` Advanced, so binding a column moves it. The fused operator
never moves its operands: it receives pointers to them.

The loops never touch a `Column`. `kernel::view` turns each operand into a
view, and `kernel::read` turns a view into one vector:

| Operand | View | `read<V>(view, i)` |
|---|---|---|
| `Column` | `f32*`, the column's elements | Loads one vector of elements, starting at `i` |
| `f32` | `f32`, the value itself | Copies the value into every lane |

The vector type `V` depends on where the loop runs:

| `V` | Lanes | Used for |
|---|---|---|
| `simd<f32, N>` | `N`, in one register | SSE, AVX, and NEON; `simd<f32, 1>` is a plain `f32`, used for remainders |
| `simd_scalable<f32>` | Set by the CPU, read at run time | SVE and RISC-V V |
| `gpu::Lanes<f32, B>` | `B`, one per thread of a GPU block | GPUs |

Views are Basic values, so they can be copied to worker threads or passed to a
GPU. Any other operand type with `size()` and `data()` works the same way as
`Column`.

## 4. How `gravity + wind + drag + thrust` is resolved

1. **Grouping.** An unparenthesized chain of one operator is one application
   with all its operands, here four. If no candidate accepts them all, the
   chain falls back to binary applications, left to right.
2. **Candidates.** Operator families are considered only when an operand has a
   user type, here `Column`. Built-in arithmetic such as `f32 + f32` is
   unaffected.
3. **Operands by pointer.** A `Parts*` parameter takes its operand's address
   automatically. Nothing is moved: `*values` in `shift` is addressed in place
   rather than extracted, and a temporary operand lives until the end of the
   full expression.
4. **Deduction.** `Parts` is deduced from the operand types:
   `(Column, Column, Column, Column)` here, and `(Column, f32)` in `shift`.
   Each distinct list produces one concrete function, and every later chain
   with the same list reuses it (§9.11).
5. **Selection inside the body.** Building that function resolves each nested
   request:
   - `kernel::view` selects the primary for a `Column`, and the full
     specialization for an `f32`, which outranks the primary (§9.3);
   - `kernel::read` selects a load or a broadcast with `if1`;
   - `kernel::map` selects the backend's loop with `if1` on `target`;
   - in a default AVX2 build, `cpu_loop` requests `sum_at<simd<f32, 8>>` for
     whole vectors and `sum_at<simd<f32, 1>>` for the remainder, and `for1`
     unrolls each over the four views.

Unselected `if1` branches and unselected specializations are never parsed
(§9.5). A CPU build never reads the GPU code, and its generated HUC0 does not
even import `std.gpu` (§9.10).

## 5. How the backend is chosen

`target` is a `let1` in `std.kernel`, computed once per build by
`selected_target()` from build options. Only the library reads it, so user
code never names the backend. `compiler::option` is a tracked build input
(§9.11): changing an option rebuilds every specialization that read `target`.

| Option | Values | Effect |
|---|---|---|
| `kernel.backend` | `cpu` (default), `threads`, `gpu` | The loop that `map` uses |
| `kernel.dispatch` | `build` (default), `runtime` | One CPU instruction set, or one loop per set, chosen at run time |
| `kernel.gpu_wait` | `true` (default), `false` | Whether `map` waits for its GPU kernel |
| `kernel.block` | `256` by default | GPU threads per block |
| `gpu.vendor` | `nvidia` (default), `amd` | Read by `std.gpu`: NVPTX or AMDGPU device code |

**Instruction sets.** Each `compiler::Isa` supplies its vector type: for
example, `simd<f32, 4>` for SSE4.2 and NEON, `simd<f32, 8>` for AVX2, and
`simd<f32, 16>` for AVX-512. SVE and RISC-V V supply `simd_scalable<f32>`, so a
build for them uses scalable vectors with no option; `simd_lanes<V>()` reads
the lane count at run time. With `dispatch=build`, the loop uses the build's
own instruction set.

**Run-time dispatch.** With `dispatch=runtime`, `target.isas` lists every
instruction set worth a version, best first. The `for1` in `cpu_dispatch`
generates one `cpu_loop` per set, each compiled for that set, and a chain of
feature checks that runs the first one the CPU supports. Section 6 shows the
result. The cost is a cached feature check per call and one copy of the loop
per set.

**Asynchronous GPU work.** With `gpu_wait=false`, `map` returns once its kernel
is queued, so the CPU can prepare the next step while the GPU works. Kernels
run in the order they were queued. A dropped column's memory is released only
after the queued work that uses it. The host must call `kernel::wait()` before
reading a result; as in CUDA, nothing checks this.

**Warps and shared memory.** A GPU body receives a `gpu::Lanes` vector with one
lane per thread of the block. Lane-wise arithmetic needs no communication.
Cross-lane operations do: on the GPU, `reduce_add` uses warp shuffles, shared
memory, and a block barrier, and on the CPU, SIMD instructions. A reduction
entry point built like `map`, such as a `kernel::sum` for a total energy, would
call it once per vector and run on every backend. Bodies can also call
`std.gpu` directly inside `if1 (target.backend == "gpu")`.

Other selection methods fit the same structure:

- `map` could take a `Target` binder, so that one call can override the build
  settings.
- A run-time choice between the CPU and the GPU, for example by problem size,
  would follow the pattern of `cpu_dispatch`.
- Specializing `map` on a backend tag also works. In 0.1, though, every
  specialization must live in the primary's module (§9.3), so it is no more
  extensible than `if1`.

## 6. Generated HUC0

For a default AVX2 build, the four-column chain produces the following.
Generated names are illustrative. Forwarding calls through `map`,
`cpu_dispatch`, `view`, and `read` are shown inlined; in real output they are
small functions that the optimizer inlines.

```huc
fn __huc_sum_at_8(i: usize, v0: f32*, v1: f32*, v2: f32*, v3: f32*) -> simd<f32, 8> {
    let mut sum: simd<f32, 8> = simd_load<simd<f32, 8>>(v0 + i);
    sum += simd_load<simd<f32, 8>>(v1 + i);
    sum += simd_load<simd<f32, 8>>(v2 + i);
    sum += simd_load<simd<f32, 8>>(v3 + i);
    return sum;
}

// __huc_sum_at_1 is identical, with simd<f32, 1>.

fn __huc_cpu_loop_1(
    begin: usize,
    end: usize,
    out: mut f32*,
    v0: f32*,
    v1: f32*,
    v2: f32*,
    v3: f32*,
) -> void {
    let mut i: usize = begin;
    while (i + 8 <= end) {
        simd_store(out + i, __huc_sum_at_8(i, v0, v1, v2, v3));
        i += 8;
    }
    while (i < end) {
        simd_store(out + i, __huc_sum_at_1(i, v0, v1, v2, v3));
        i += 1;
    }
}

fn __huc_add_1(p0: Column*, p1: Column*, p2: Column*, p3: Column*) -> Column {
    let n: usize = __huc_common_length_1(p0, p1, p2, p3);
    let mut out: Column = Column(n);
    __huc_cpu_loop_1(0, n, out.data_mut(), p0->data(), p1->data(), p2->data(), p3->data());
    return out;
}
```

The call site becomes `return __huc_add_1(&gravity, &wind, &drag, &thrust);`.

With `kernel.dispatch=runtime` on x86-64, the `for1` in `cpu_dispatch` unrolls
into run-time checks. Each `__huc_cpu_loop_*` is compiled for its instruction
set and uses its vector width:

```huc
fn __huc_cpu_dispatch_1(
    begin: usize,
    end: usize,
    out: mut f32*,
    v0: f32*,
    v1: f32*,
    v2: f32*,
    v3: f32*,
) -> void {
    if (cpu::supports(3u32)) { // AVX-512
        __huc_cpu_loop_avx512(begin, end, out, v0, v1, v2, v3);
        return;
    }
    if (cpu::supports(2u32)) { // AVX2
        __huc_cpu_loop_avx2(begin, end, out, v0, v1, v2, v3);
        return;
    }
    __huc_cpu_loop_sse42(begin, end, out, v0, v1, v2, v3);
}
```

The other backends change only the call inside `__huc_add_1`:

- **threads:** `pool::for_chunks(n, __huc_cpu_dispatch_1, out.data_mut(), ...)`.
  Every worker runs the same vector loop on its own chunk.
- **gpu:** a launch of `__huc_gpu_entry_1`, compiled for the GPU, with
  `ceil(n / 256)` blocks of 256 threads, followed by a wait unless
  `kernel.gpu_wait` is false. Each thread holds one lane of a
  `gpu::Lanes<f32, 256>`. Only raw element pointers cross to the device.

In `shift`, the scalar view is a plain `f32` parameter, and its read becomes
`simd_splat<simd<f32, 8>>(v1)`.

## 7. Correctness

- **Same results.** On every backend and instruction set, each element is
  computed as `((g + w) + d) + t`: the same operations in the same order as
  the binary chain. The results are bit-for-bit identical unless the build
  enables relaxed floating-point math (§5.2), such as reassociation or
  flushing subnormals to zero.
- **Reductions differ.** `reduce_add` adds lanes in a different order on each
  backend, so a reduction's result can differ in the last bits between
  backends. Element-wise results, such as those of `sum_at`, do not.
- **No overlap.** The output is a fresh allocation. `a = a + b` computes a new
  column; the old `a` is destroyed only when the assignment replaces it.
- **Remainders.** On the CPU, lengths that are not a multiple of the lane count
  finish in the one-lane loop. On the GPU, the last block masks its extra
  lanes. An empty column runs no loop.
- **Mismatched lengths** panic at run time. Scalars match any length.

## 8. Assumptions beyond HUC 0.1

- **Operator overloading**, including variadic operators, the grouping rule,
  and by-pointer operands.
- **Phase packs**, reserved by §9.2: `Parts: auto...`, pack indexing
  (`views[k]`), expansion (`views...` and `kernel::view(parts)...`),
  `pack_size`, and `is_same`.
- **Families and types as phase values**: `map<sum_at>` and `Body<V>(...)`, a
  `compiler::Type` value used as a type, a `compiler::Isa` binder, and a
  specialization such as `cpu_dispatch<...>` passed as a function value.
- **Vector types**: `simd<f32, N>`, and a sizeless `simd_scalable<f32>` usable
  only for locals, parameters, and results, like Arm's SVE types in C. Both
  come with `simd_lanes`, `simd_load`, `simd_splat`, `simd_store`,
  `simd_reduce_add`, and `+=`.
- **Compiler API**: tracked build options (`compiler::option` and
  `compiler::option_usize`), `compiler::target()` with its instruction sets,
  `compiler::enable_features` for per-function target features,
  `compiler::list` with indexing and size queries, and `==` on compiler text
  and instruction sets.
- **Runtime libraries**: `std.cpu` (`supports`), `std.pool` (`for_chunks`),
  aligned allocation in `std.memory`, and `std.gpu`. `std.gpu` provides
  managed memory released after queued work, in-order `launch` (a no-op for
  zero blocks), `wait`, and block vectors `gpu::Lanes<f32, B>` with lane
  masking. It also provides warp shuffles, shared memory, and block barriers.
- **Device compilation**: `gpu::launch` compiles its function argument, and
  everything it calls, for the GPU through LLVM's NVPTX or AMDGPU target.

## 9. Cost compared with the alternatives

The task is the same for every approach: add four `f32` columns, or columns and
scalars, with SIMD on the CPU, on CPU threads, and on an NVIDIA GPU.

**Run time.** The fused loop reads each input once and writes the output once:
5 column-sized memory transfers and one allocation. C++ binary operators make
3 passes, with 9 transfers and 3 allocations. Rvalue overloads that reuse a
temporary cut this to 1 allocation, but the 9 transfers remain. For columns
larger than the caches, run time follows memory traffic. Every alternative
below that fuses the loop by hand produces about the same machine code as HUC,
so HUC's advantage over those is source cost, not speed.

**Source cost:**

| Approach | Chain syntax | One pass | Backends from one source | Cost of each new operation |
|---|---|---|---|---|
| HUC, this example | `a + b + c + d` | Yes | CPU SIMD, threads, NVIDIA and AMD GPUs | An element function and a short operator, for any operand count or mix |
| C++ operators | `a + b + c + d` | No | CPU | One operator; 3 passes |
| C++ expression templates (Eigen, Blaze) | `a + b + c + d` | Yes | CPU; Eigen tensors also GPU | Expression types, deferred evaluation, and `auto` pitfalls |
| Hand loop + Clang auto-vectorization | A loop | Yes | CPU | A loop per chain shape; vectorization is a heuristic that fails silently |
| OpenMP | A loop with pragmas | Yes | CPU threads and SIMD; GPU through `target` offload | A loop per chain shape; GPU data mapped by hand |
| Highway | A function | Yes | CPU SIMD, dispatched at run time | Loads, stores, remainder, and dispatch boilerplate per function |
| CUDA | A kernel | Yes | NVIDIA GPU | A kernel, launch code, and a separate CPU version |

Where HUC is ahead:

1. **Fusion from operator syntax without expression templates.** C++ operators
   have fixed arity, so a fused `a + b + c + d` needs expression templates:
   nested expression types, deferred evaluation, and objects that `auto` can
   leave dangling. In HUC, the chain calls one ordinary function. C++17 can
   write the same generic function with a fold expression, but only as
   `add(a, b, c, d)`.
2. **One mechanism for every backend decision.** Auto-vectorization uses flags
   and heuristics, OpenMP uses pragmas, Highway uses macros and per-target
   re-inclusion (`foreach_target.h`), and CUDA uses a separate dialect. HUC
   uses `if1` and `for1` on ordinary compile-time values: `if1` picks the
   backend, and `for1` generates the run-time dispatch. Unselected backends are
   never parsed.
3. **Backends are library code.** A new backend is one more branch in `map`,
   and no user code changes. With the alternatives, a new backend usually
   means rewriting each loop.
4. **Visible output.** The selected code is printed as HUC0. Template
   instantiations, pragma lowering, and vectorization decisions are visible
   only through compiler reports such as Clang's `-Rpass-missed=loop-vectorize`.

The alternatives also have advantages that the default build lacks. An option
or a default answers each one:

| Their advantage | Answered by | What remains |
|---|---|---|
| Highway picks the best SIMD target at run time | `kernel.dispatch=runtime`: one loop per instruction set, chosen by a cached feature check | One copy of the loop per set, as in Highway |
| Highway supports scalable vectors (SVE and RISC-V V) | Default: those instruction sets use `simd_scalable<f32>` | HUC needs a sizeless vector type |
| CUDA exposes streams | `kernel.gpu_wait=false`: kernels queue while the CPU continues | One queue; reads before `kernel::wait()` are unchecked, as in CUDA |
| CUDA exposes warps and shared memory | Default: GPU bodies get block-wide vectors, `reduce_add` uses shuffles and shared memory, and `std.gpu` is callable directly | Portable code is limited to the library's cross-lane operations |
| Kokkos and SYCL reach several GPU vendors | `gpu.vendor=amd`: AMD GPUs through LLVM's AMDGPU target | Intel GPUs would need a SPIR-V path |
| They exist, with debuggers, profilers, and Halide's automatic scheduling | Nothing | Only an implementation fixes this |

The claim, then, is not faster code than a hand-fused loop. It is the same
code, written once with operator syntax, for every backend. The source cost is
one element function per operation, plus a library of about 180 lines written
once.
