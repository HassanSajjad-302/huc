# HUC0 lifetime tests

Run these commands from the HUC root after configuring a Release build.

```sh
cmake --build build/release --target huc huc_tests
ctest --test-dir build/release -L lifetimes --output-on-failure
ctest --test-dir build/release -C Nightly -L lifetimes --output-on-failure
ctest --test-dir build/release -C Weekly -L lifetimes --output-on-failure
```

| Selection | What it adds |
|---|---|
| Default CTest | 553 fixed inputs, including nine programs built and run at both `-O0` and `-O2` |
| `Nightly` | 28 native container programs, 576 exhaustive array combinations, 1,000 dynamic-index cases, 76 branch cases and 400 functions from each of two generators |
| `Weekly` | 3,000 additional functions from each generator, 240 cases with nested arrays, 14 native programs at two optimization levels and 13 large or sparse functions |

The selections are cumulative. A weekly invocation runs all three groups.
The configuration names select tests when CTest is invoked. A scheduler can
invoke either command against an existing build. Fixed cases never depend on
the date. Generated inputs use the UTC date for the nightly group and the
ISO week in UTC for the weekly group. The report and replay command record
the seed. Supply `--seed` to repeat a run on another day.

## Failures and replay

Each group writes a JSON report in `build/release/tests/lifetimes/reports/`.
A failure also saves the source, gives the diagnostic and prints a command
for that case. Use a separate output directory to keep an earlier report.

```sh
python3 -I -B tests/lifetimes/run.py nightly \
    --probe build/release/tests/huc_tests --huc build/release/src/driver/huc \
    --out build/release/tests/lifetimes/replay \
    --seed huc-lifetimes-nightly-1 --case ordinary/107
```

The script runs the named group alone. Omit `--case` to run the whole group.
Use `--count` to change the number of functions from each random generator.
An unknown case, a missing batch answer or a compiler failure fails the test.
Keep a minimized example in the fixed set when correcting a confirmed bug.

## Adding a fixed case

[cases.py](cases.py) generates the repeated storage and arithmetic
cases. Each file in [cases](cases/) starts with a one-line description and a
shared HUC template containing one `BODY`. Each entry supplies that body
for one independent analysis. Use a unique name within the file.

```text
--- accept restored
drop_at(p);
init_at(p, Item(3));
return p->n;
--- reject still_missing
drop_at(p); // cause
return p->n; // error
```

Use `// error cause` when both operations are on the same line. Use
`--- cleanup name` for a diagnostic on the return or closing brace
immediately following the body. A rejection defaults to `err-empty-slot`.
Append another diagnostic code to the name for a check that fails earlier.
Every expected lifetime error checks both the line of the operation and the
line of its cause. Standalone analysis inputs go in [accept](accept/).
Put programs that check their own result in [programs](programs/).

## What the models can establish

[Check.cpp](Check.cpp) uses the public HUC analysis API in `huc_tests`.
The Python code sends independent sources and gets diagnostic codes and
locations. The models compute their expectations before that analysis.
They follow the lifetime evidence rules in section 6.12 of the HUC0
specification independently of the MIR pass.

- [arrays.py](arrays.py) enumerates index values and branch choices.
  A whole-array use is invalid if too few elements can be complete.
  A complete path rules out that error. Some collisions require reasoning
  about modular expressions beyond the required checks.
- [ordinary.py](ordinary.py) follows object parts, pointer values, loop
  iterations, changes by other code and cleanup flags. It explores up to
  four loop iterations. The model allows possible repairs and continues
  past an invalid use to check later lines too. It splits large groups
  of states by initial input and combines the observations.
- [weekly.py](weekly.py) exercises nested array layouts, pointers in loops,
  union choices, delayed errors, wide joins and large arrays.
- [Container programs](containers/) use both ordinary items and items
  with a live-object counter.

A wrong code, a wrong mandatory use or cause, a rejected use with a
successful execution, or a nonzero program exit fails the run. Generated
cases have three additional outcomes in the report. `model_only_miss` means
the model found a mistake that the compiler did not establish. `unreached`
means the bounded model never got to the reported line. `state_limit` means
the bounded interpreter could not finish the comparison. Each is listed by
name and counted separately from accepted and diagnosed cases.
