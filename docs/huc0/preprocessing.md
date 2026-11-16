# Core and Full HUC0

Status: adopted, normative companion to the [HUC0 specification](huc0-specification.md).

## 1. Two languages

Full HUC0 is core HUC0 plus a C preprocessor. Treat the two as separate
languages. Code is not meant to compile in both, and a rule in one need not hold
in the other.

| | Core HUC0 | Full HUC0 |
|---|---|---|
| Intended input | Hand-written or tool-generated code | Hand-written preprocessed code |
| Compiled with | `huc lower main.huc0` | `huc lower --full main.huc0` |
| Top-level `#` | Error | The full C preprocessor |
| Macros in HUC code | Never | Expand as text |
| Macros in C blocks | C macros only | HUC0 and C macros, in one table |
| `EOF` | Unknown name | `(-1)` |
| `c::EOF` | Unknown C entity | `c::(-1)`, a syntax error |

In both forms, `#include` works inside C blocks, and import forms such as
`#import` do not (C integration section 2). The preprocessing pass itself
rejects them, because afterward they are gone.

```huc
// Compiled with: huc lower --full main.huc0
module main;

#define SIZE 16

extern "C" {
    #include <fcntl.h>
    #include <stdio.h>
}

fn main() -> i32 {
    let mut buffer: c8[SIZE];
    let flags: i32 = O_CREAT;
    return c::getchar() == EOF ? 1 : 0;
}
```

## 2. One extension, decided by the flag

Both forms use the `.huc0` extension. A file cannot say
which form it is, so the flag decides for the whole compile:

- `huc lower --full` reads the root file and every `.huc0` file it imports as
  full HUC0. Full HUC0 can import or `#include` only full HUC0.
- Without the flag, every file is core HUC0, and core HUC0 can import only core
  HUC0.

A full compile reads a hand-written core file as full. It usually reads the
same, unless one of its names matches a C macro, such as `errno`. A full file in
a core compile fails at its first top-level `#`.

Tool-generated core HUC0 must be compiled without `--full`: preprocessing can
rewrite already-checked names. The compiler cannot infer the intended mode from
the shared extension. The producer must communicate which command to use.

## 3. One macro table

A C macro can expand in HUC0 code, and a macro defined above a C block reaches
that block. The preprocessor does nothing special for `c::`. It runs before the
compiler looks for C blocks, so the brace rule of C integration section 2
applies to its output, and a top-level `#if` can select a C block.

## 4. Imports come first

Imported macros must be known before the rest of the file is preprocessed.
Otherwise a later `#if` silently picks the wrong branch. HUC already requires
imports directly after a file's first `module` declaration (HUC0 specification
section 2.1), so full HUC0 keeps that rule strictly:

1. The compiler reads the `module` line and the import block as plain text,
   before preprocessing.
2. It loads each import in its own environment and merges its macros.
3. It runs the preprocessor over the rest of the file, with those macros active.

So an `import` cannot appear inside `#if`, or come from `#include` or a macro.
Each of these is an error. In a test, running the preprocessor first silently
dropped an `import` inside `#if FEATURE_ENABLED`, because the macro was not yet
known. For conditional code, use `#if` with `#include`:

```huc
module app.main;

import app.settings; // defines FEATURE_ENABLED

#if FEATURE_ENABLED
#include "extra.huc0"
#endif
```

Macros from an import follow the header-unit rule of C integration section 2.2,
and in full HUC0 they also expand in HUC0 code. `pub import` passes them on, and
a private import does not. This file's macros do not reach the module it
imports.

## 5. `#include` works as in C

`#include` pastes text, so files use include guards. `#include "helpers.huc0"`
pastes HUC0 code, and `#include <stdio.h>` inside a C block pastes C code.
Pasted text behaves as if it were written there.

| | `import library.math;` | `#include "helpers.huc0"` |
|---|---|---|
| What it does | Loads another module | Pastes text into this file |
| Namespace | Its own | This file's |
| What you can use | Only its `pub` names | Everything, because it is now this file's text |
| Macros | Follow section 4 | Stay active below the `#include` |

## 6. Not every macro works

A C macro's text lands in HUC0 code, so it works only if that text is valid
HUC0. Anything else needs a helper or a published value (C integration sections
5.2 and 5.3).

| You write | After the pass | Result |
|---|---|---|
| `SIZE` (your own macro) | `16` | Works |
| `EOF` | `(-1)` | Works |
| `O_CREAT` | `0100` | Works: 64, under the octal rule |
| `action.sa_handler` | `action.__sigaction_handler.sa_handler` | Works |
| `SIZE_MAX` | `(18446744073709551615UL)` | Parse error: C suffix |
| `NULL` | `((void*)0)` | Parse error: write `null` |
| `errno` | `(*__errno_location ())` | Name error: C names need `c::` |
| `c::isalpha(x)` | `c::((*__ctype_b_loc ())...` | Syntax error: write `#undef isalpha` above it |

Macros can collide with ordinary HUC names, including lower-case names such
as `errno` and `sa_handler`. The preprocessor has no knowledge of HUC scopes.
Use an appropriate name or `#undef` when a macro is not wanted.

## 7. Implementation requirements

The compiler needs:

- a step that reads the import block first and loads those modules;
- one preprocessing pass in front of its parser;
- line markers, so errors point to the right place;
- each module's macro table, saved for its importers.

## 8. Validation plan

| Case | What it checks |
|---|---|
| Macros in HUC0 code | Your own macro expands; `EOF` expands; `O_CREAT` has its C value |
| Macros in C blocks | A macro reaches the C blocks below it |
| Top-level `#if` | It selects HUC0 code and C blocks, and it sees C macros defined above it |
| `#include` | It pastes HUC0 text, and include guards work |
| Imports | Imported macros are active in HUC0 code and C blocks; `pub import` passes them on and a private import does not; this file's macros do not reach the import |
| Imports come first | A top-level `#if` can use a macro from an import |
| One flag per compile | `--full` reads every imported `.huc0` file as full HUC0; a core compile stops at a full file's first top-level `#` |
| Required errors | Top-level `#` in core HUC0; an `import` inside `#if` or from `#include` |
