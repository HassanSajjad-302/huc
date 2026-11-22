# HUC Documentation

The language designs live in two directories, with independent specifications.

- [HUC0](huc0/README.md) is the standalone runtime language. Its documentation
  is self-contained. Hand-written and generated HUC0 follow the same rules.
  Only C text inside `extern "C"` blocks and its headers is preprocessed.
- [HUC1](huc1/huc1-specification.md) adds staging to the runtime language:
  generics, compile-time execution, and generated code. It produces HUC0.

Unless marked as proposals, the documents below describe the adopted designs,
not a promise that every feature will be implemented in release 0.1.

## HUC0

Start with the [HUC0 README](huc0/README.md).

| Document | Scope |
|---|---|
| [Specification](huc0/huc0-specification.md) | Runtime language, including modules, incomplete types, forwards, `impl`, receivers, and inheritance |
| [Value semantics](huc0/value-semantics.md) | Construction, copying, relocation, assignment, and cleanup |
| [C integration](huc0/c-integration.md) | C blocks, foreign names, types, calls, C-ABI functions, and exports |
| [Grammar](huc0/huc0.ebnf) | Standalone runtime syntax |

## HUC1

| Document | Scope |
|---|---|
| [Specification](huc1/huc1-specification.md) | Staging rules, sections 1–5 and Appendix A |
| [Declarations and preparation](huc1/declarations-and-preparation.md) | Deferred lookup, completion, generic `impl`, and generated declarations |
| [Compilation model](huc1/compilation-model.md) | Module state, specialization identity, output, and future packages |
| [C integration during staging](huc1/c-integration-staging.md) | Foreign specializations, constants, printing, and input validation |
| [Generic value semantics](huc1/value-semantics-staging.md) | Library examples using type queries and guarded operations |
| [Use cases](huc1/use-cases-and-examples.md) | Small and large worked examples |
| [Grammar](huc1/huc1.ebnf) | Staging syntax; imports shared lexical/runtime productions from HUC0 |

HUC1 retains local `auto`, the four property queries, and compiler expressions
in layout positions. Its printer resolves them to concrete HUC0 types and
literals. Its source namespace ownership stays stricter than HUC0's root-file
rule. These are deliberate differences, not missing runtime features.

## Source examples

- [HUC0 examples](huc0/examples/) accompany the runtime design.
- [HUC1 examples](huc1/examples/) accompany the staging design.

The examples describe intended behavior; they are not evidence of an implemented
compiler. Some use illustrative library APIs.

## Shared implementation documents

- [Implementation plan](implementation-plan.md): release scope and sequencing.
- [Compiler architecture](compiler-architecture.md): both translators and their
  shared semantic machinery.
- [Formatting guide](formatting.md): source conventions, not extra grammar.

Each specification numbers its own sections. Cross-language references name
the specification explicitly. Other documents also have their own numbering;
an unqualified section reference means the current document. The runtime design
does not require a staging document to complete one of its rules.

## Documentation checks

From the repository root, run `node tools/check-design-docs.mjs`. It checks
links, anchors, explicit specification references, grammar references, and
the runtime/staging boundary. These are static checks, not compiler tests.
