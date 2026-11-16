# HUC Documentation

The language designs live in two directories, with independent specifications.

- [HUC0](huc0/README.md) is the standalone runtime language. Its documentation
  is self-contained. Core HUC0 is suitable for hand-written or generated source;
  full HUC0 adds a C preprocessor for hand-written code.
- [HUC1](huc1/huc1-specification.md) adds staging to the core runtime model:
  generics, compile-time execution, and generated code. It produces core HUC0
  and does not use full-source preprocessing.

The C integration, HUC0 simplification, and full HUC0 designs are adopted.
Their rules are in the documents below, not pending proposal files. Adoption
does not promise implementation in release 0.1.

## HUC0

Start with the [HUC0 README](huc0/README.md).

| Document | Scope |
|---|---|
| [Specification](huc0/huc0-specification.md) | Runtime language, including modules, incomplete types, forwards, `impl`, and receivers |
| [Value semantics](huc0/value-semantics.md) | Construction, copying, relocation, assignment, and cleanup |
| [C integration](huc0/c-integration.md) | C blocks, foreign names, types, calls, C-ABI functions, and exports |
| [Preprocessing](huc0/preprocessing.md) | Core/full modes, macros, includes, and import order |
| [Grammar](huc0/huc0.ebnf) | Core syntax and the post-preprocessing grammar |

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
