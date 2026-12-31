# HUC

**Keep the metal. Lose the maze.**

HUC (Hassan’s Update on C) is an experimental systems language for
programmers who want direct access to C libraries, control over data
layout and deterministic cleanup. The goal is a smaller alternative
to C++.

[Build HUC0](#building-the-compiler) · [Read the design](docs/README.md) · [Play Glowtide](examples/glowtide/README.md)

## Who closes the file?

In this [runnable HUC0 program](docs/huc0/examples/receipt.huc0),
`main` opens a temporary file. Passing `file` to `write_receipt`
moves ownership. Both returns from `write_receipt` close the file
exactly once.

```huc
module examples.receipt;

extern "C" {
    #include <stdio.h>
}

struct [nocopy] File {
    let handle: mut c::FILE*;

    fn [fieldwise] init(&mut self, handle: mut c::FILE*);

    fn drop(&mut self) -> void {
        c::fclose(self.handle);
    }
}

fn write_receipt(file: File) -> i32 {
    let bytes: i32 = c::fprintf(file.handle, "Total: %d\n", 42);
    if (bytes < 0 || c::fflush(file.handle) != 0) {
        return 1;
    }
    c::printf("Wrote %d bytes\n", bytes);
    return 0;
}

fn main() -> i32 {
    let handle: mut c::FILE* = c::tmpfile();
    if (!handle) {
        return 1;
    }
    let mut file: File = File(handle);
    return write_receipt(file);
}
```

The compiler reads `<stdio.h>` through Clang. No handwritten bindings
are needed. `handle` is a raw pointer. `File` gives it a cleanup rule.
Try inserting `write_receipt(file);` just before the last `return`.
The compiler rejects the second call and points to the first move.

## Building the compiler

Follow the [build instructions](docs/building.md#build-from-source)
on x86-64 Linux. With `huc` on your path, run the example from the
repository root.

```sh
huc build docs/huc0/examples/receipt.huc0 --out-dir build/demo
build/demo/bin/receipt
# Wrote 10 bytes
```

For a larger program, [Glowtide](examples/glowtide/README.md) is a
terminal arcade game written in HUC0. Its [terminal session](examples/glowtide/terminal.huc0)
uses `drop` to restore your terminal when the game exits.

## What you can tell from the code

- **What gets copied.** [Basic values](docs/huc0/value-semantics.md#2-basic-and-advanced-types)
  copy on binding. Advanced values never copy implicitly. Write `copy`
  when you need a second value and the type supports it.
- **What can change.** In `let p: mut T*` the address is fixed and
  the pointee is writable. In `let mut p: T*` you can replace the
  address and only read through it.
- **What runs first.** Arguments run left to right. An
  [Advanced assignment](docs/huc0/huc0-specification.md#63-destroy-first-advanced-assignment)
  destroys the old value before building its replacement. Mark an
  operand `old` to evaluate it before destruction.

## Status

**HUC0 runs today** on x86-64 Linux. The compiler checks source,
produces LLVM IR and builds native executables. You can inspect the
[language rules](docs/huc0/README.md), the [C interface](docs/huc0/c-integration.md)
and the [calling convention](docs/huc0/abi.md). HUC is unchecked.
Raw pointers can dangle and the programmer is responsible for bounds
and lifetimes.

**HUC1 is planned.** It adds generics, compiler calls and
[code builders](docs/huc1/examples/code-builders.huc1). A builder
can use both the text of an expression and the expression itself.

```huc
import std;

fn1 trace(value: i32) {
    let text: std::StringView = meta::expr(value);
    return meta::local { c::printf("%s = %d\n", $text, $value); };
}
```

With `<stdio.h>` visible, `#trace(bytes + 1);` in the receipt example
would produce [readable HUC0](docs/README.md#why-huc1-produces-readable-huc0).

```huc
c::printf("%s = %d\n", "(bytes + 1)", (bytes + 1));
```

The program evaluates `bytes + 1` once. You can inspect, edit and
compile the generated file with the same HUC0 compiler.

## License

HUC is available under the [MIT License](LICENSE). LLVM and other
third-party components retain their
[own licenses](docs/compiler-architecture.md#152-llvm-and-target-toolchain).
