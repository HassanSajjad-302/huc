# HUC0 diagnostic reference

Use a message name to find its text, the rule that triggers it and a
way to investigate it. The quoted text is the compiler template.
Braces stand for named arguments, such as `{place}`. Example lines
are separate alternatives unless shown as a single program.

| If you see | Start here |
|---|---|
| A warning about an expression, pointer or cleanup | [Default warnings](#default-warnings) |
| A constant index, undefined startup operation, virtual base or conditional move | [Other warnings](#other-warnings) |
| A possible overlap, alias or ownership mistake | [Optional warnings](#optional-warnings) |
| A required error | [Errors by subject](#errors-by-subject) |
| A second location or an explanation | [Related locations](#related-locations) |

An **error** rejects the program, and the compiler stops at the first
one. A **warning** identifies a possible mistake and can be disabled. It
never changes evaluation order, object lifetime or cleanup. A **note**
explains one report and follows its primary message. Silence gives no
lifetime guarantee.

## Reading a report

```text
example.huc0:8:24: warning [warn-old-move]
  moving 'self.buffer' may leave it empty at assignment cleanup
    self.buffer = grow(old self.buffer);
                           ^^^^^^^^^^^
  note [note-cleanup] 'self.buffer' is scheduled for cleanup here
    self.buffer = grow(old self.buffer);
                ^
```

Read the underlined move first. In an Advanced assignment the field
must hold a live value when the assignment tries to destroy it. Here
`grow` has not run yet. For an exact field left empty, use
`init_at(&self.buffer, grow(old self.buffer));`. If another operand
could refill the field, check what that operand does before changing
the operation.

The [specification](huc0-specification.md) defines the rules.
[Compiler messages](../../include/huc/common/Diagnostics.td) supply
the names, default status, wording and possible notes. This reference
describes the compiler design. The examples use small source fragments
and assume surrounding declarations.

## Default warnings

A compiler should enable these ten warnings by default
([section 8.4](huc0-specification.md#84-warnings-and-checking-builds)). The
examples assume live, writable inputs and relocatable Advanced owners unless
stated otherwise.

### warn-read-after-drop

> '{place}' may be read after assignment destroys '{destination}'

An Advanced assignment reads an untracked destination or part of it outside
`old`. A borrowed method can read the old object too. Point at the read and
the assignment. An earlier element or field of the new value can already be
live. Skip a proven valid or unreachable read.

```huc
self.name = Text(self.name.size());      // size reads the old name
```

Save the input before cleanup. A separate statement also works if
the eventual read is conditional.

```huc
let n: usize = self.name.size();
self.name = Text(n);
```

Members of the same [native union](huc0-specification.md#412-native-unions)
overlap. In `u.text = format(u.code);` warn at `u.code`.
Even an early read cannot make the destination a live `Text`.
Use `init_at(&u.text, format(old u.code));` to switch from a
live integer to text.

**Notes** [note-cleanup](#note-cleanup)

### warn-init-at-read

> initializer may read '{place}' after 'init_at' ends its lifetime

Look for a read of the supplied slot or an inline part in the initializer
outside `old`. This applies even to Basic types. Taking an address alone reads
no value.

```huc
init_at(&item, Item(item.id));       // the old id is gone
init_at(&item, Item(old item.id));   // read the id first
```

Use the second form only when skipping cleanup of the old value is
intended. For an owning value that still needs cleanup, save the input
and use ordinary assignment.

When replacing a union member, include every inline part of the
old member, even beyond the new member's size. Warn at `u.code` in
`init_at(&u.text, format(u.code));`. A saved pointer can still lead
to a late read. Distinct unions and unaffected siblings are independent.

**Notes** [note-ended](#note-ended)

### warn-take-after-drop

> 'take' may use '{source}' after cleanup of '{destination}' invalidates it

A `take` runs after destination cleanup and uses that destination or a source
reached through it. Even different slot addresses can depend on the same
owner.

```huc
*head = take head->node->next;
```

If the old head frees the node, save the next link while it is live.
With a stable destination and an independent next link, write
`*head = (old take head->node->next);`. The node then contains the
default link when it is destroyed.

**Notes** [note-cleanup](#note-cleanup)

### warn-self-address

> address of '{place}' may become stale when '{type}' moves

An `init` of a relocatable type stores `&self` or the address of an inline
part in a field, a global, or through a pointer. A call can hand over the
result even when both addresses happen to compare equal.

For example, `self.start = &self.bytes[0];` makes a pointer into the
object itself. Store an offset and compute the address when needed.
For a registration that has to keep the address, see the
[listener](guidelines.md#31-take-a-new-pointer-after-a-relocation).
Simply passing `&self` to an observer need not publish it.

**Notes** [note-declaration](#note-declaration)

### warn-result-alias

> '{callee}' receives an independent pointer to its result slot '{place}'

A call returning a relocatable non-scalar receives an address into its own
reserved destination. Passing or comparing it is legal. Access through that
independent pointer during the call is undefined. Use the actual result
destination, including whether a Basic assignment uses a separate result.

```huc
table = rebuild(old &table);        // address of the destination
table = rebuild(&(old table));      // address of the saved owner
table = (old rebuild(&table));      // finish the call before cleanup
```

The last two alternatives work for a mutable tracked local when
`rebuild` reads its input and returns an independent result.

**Notes** [note-result](#note-result)

### warn-old-move

> moving '{place}' may leave it empty at assignment cleanup

An `old` operand moves from an untracked destination before an Advanced
assignment attempts cleanup. Include visible moves into by-value arguments and
owned receivers. Check every marker. A later call can refill the field.
Suppress the warning for a proven refill, an unreachable move, a copy, a
borrowed read, or a successful `take`.

```huc
self.buffer = grow(old self.buffer);     // cleanup before grow
self.buffer = (old grow(self.buffer));   // grow before cleanup
```

Both moves empty the field if `grow` consumes the old buffer and
leaves its slot empty. For that exact field in stable storage, use
`init_at(&self.buffer, grow(old self.buffer));`. With a suitable
default, `self.buffer = grow(old take self.buffer);` leaves that default
for cleanup. A whole local in `buffer = grow(old buffer);` becomes
Inactive and has no pending cleanup. See the
[conditional repair](guidelines.md#23-check-what-old-saves).

**Notes** [note-moved](#note-moved), [note-cleanup](#note-cleanup)

### warn-global-order

> initializer of '{global}' may reach '{later}' before its initialization

A chain of statically resolved calls in a global initializer reaches a later
global. Check after all relevant bodies are available. Show the call chain and
both declarations. A syntactically reachable branch may never run.

```huc
fn read_limit() -> i32;
let first: i32 = read_limit();
let limit: i32 = 42;
fn read_limit() -> i32 { return limit; }
```

Declare `limit` before `first`. A constant initializer still has a
place in the initialization order. Naming a later declaration directly
gives [err-unknown-name](#err-unknown-name).

For `&ring[which()]`, follow the call to `which` when checking for
early reads. Forming the address uses only the storage of `ring`.

**Notes** [note-call](#note-call), [note-declaration](#note-declaration)

### warn-empty-cleanup

> cleanup of '{place}' reaches an empty slot

A direct `drop_at` or field extraction leaves an Advanced local, parameter, or
inline field empty on a path to destruction. Follow that slot through fixed
pointer bindings, explicit drops, assignment and scope exit. An opaque call
that might repair it ends this proof. Report a visible move in `old` at most
once.

```huc
fn close(mut file: File) -> void {
    drop_at(&file);    // ends the File
}                     // scope exit still tries to destroy it
```

If a whole-union store provably leaves an owner with a stale tag,
point from the invalid cleanup to that store. Prefer this warning
over an optional self-assignment warning for the same hazard.

Write `drop file;` to close it once. For an extracted field, rebuild
with `init_at` or use `take`. Clearing a local's active flag cancels
the pending cleanup. Setting it back without rebuilding can enable
the warning again.

**Notes** [note-ended](#note-ended), [note-moved](#note-moved),
[note-cleanup](#note-cleanup), [note-branch](#note-branch),
[note-active-flag](#note-active-flag)

### warn-byte-slot

> cannot access '{type}' at byte offset {offset} in '{slot}'

The target size exceeds the space remaining in a byte array, or the known base
alignment and offset prove misalignment. Check `init_at`, `drop_at`, and
scalar loads and stores. Attach a separate reason for each failure. A cast or
the end pointer alone uses no bytes.

```huc
let [align(8)] mut bytes: u8[16];
let slot: mut u64* = ptr_as<mut u64*>(&bytes[12]);
*slot = 1u64;
```

For a target with eight-byte size and alignment, the store has two
independent problems.

```text
warning [warn-byte-slot] cannot access 'u64' at byte offset 12 in 'bytes'
note [note-capacity] 8 bytes are required but only 4 remain
note [note-alignment]
  offset 12 cannot provide the required alignment of 8 bytes
```

Offset 4 fails only alignment, offset 8 fits exactly, and offset 16
leaves zero bytes. A weak alignment guarantee alone does not prove
a bad address.

**Notes** [note-storage](#note-storage), [note-capacity](#note-capacity),
[note-alignment](#note-alignment)

### warn-return-local-address

> address of '{place}' will outlive its storage if returned

The returned pointer comes from a local, by-value parameter, owned receiver,
hidden `old` local, or an inline field or element of one. Follow parentheses,
casts, fixed pointer bindings and value arms of `?:`. Stop at indirection. The
warning marks the escape. Access after the lifetime ends is the invalid
operation.

```huc
fn address(n: i32) -> i32* { return &n; }   // callee's slot
fn forward(p: i32*) -> i32* { return p; }   // caller's pointee
```

Return the integer by value or borrow storage that lives long enough.
Returning `&self.item` from a borrowed receiver does not expose
an owned parameter. A method returning a view may hide the dependency.

**Notes** [note-return](#note-return), [note-source](#note-source)

## Other warnings

These recommendations have no specified default setting. See
[array bounds](huc0-specification.md#474-indexing-and-addresses) and
[lifetime warnings](huc0-specification.md#84-warnings-and-checking-builds).

### warn-startup-undefined

> {reason} has undefined behavior at startup

A [runtime initializer](huc0-specification.md#222-globals) reaches an
operation of constant form whose operands make it undefined. For example,
`let pair: u8[2] = [as<u8>(256.0), next_byte()];` requires startup
because of the call. Warn at the cast, with the value and target type.

Report each reached operation once. This covers signed overflow, a
zero integer divisor, invalid shifts and conversions, ordering unrelated
pointers and pointer arithmetic beyond the end pointer. A computed
`enum_as` value with no matching enumerator is an invalid conversion.

Skip operations with unknown operands, on an untaken path or guarded by
a runtime choice. During [required constant evaluation](#constant-initializers)
give only the error. For an out-of-range index outside required constant
evaluation, use only [warn-array-bounds](#warn-array-bounds).

### warn-array-bounds

> index {index} is outside the valid range {range} for '{array}'

Warn at a constant index outside `0 <= i < N` for an element or `0 <= i <= N`
for a direct address. Use the length of the indexed dimension.
An invalid index reached during
[required constant evaluation](#constant-initializers) is an error.
Give only the error. In a global initializer, omit the warning
for an operand known to be skipped.

For `let mut a: i32[4];` use `&a[4]` for the end. Reading `a[4]` or forming
`&a[5]` or `&a[-1]` exceeds the applicable bound.

**Notes** [note-declaration](#note-declaration)

### warn-conditional-move

> conditional expression consumes '{place}' only to observe or discard it

An arm selects a named Advanced local or parameter by value and only an
observation or discard follows. Intentional by-value binding, passing, and
returning do not qualify.

`(c ? a : b).size()` moves the selected owner. For a borrowed receiver, use
`(c ? &a : &b)->size()` or select between the two sizes. To consume the value
deliberately, bind it to a local.

**Notes** [note-moved](#note-moved), [note-branch](#note-branch)

### warn-drop-base

> destroying through '{base}*' can skip derived cleanup

`drop_at` uses a pointer to a virtual hierarchy's `[base]` structure without
virtual `drop`. It destroys only the base part. The derived fields may own
resources.

For `drop_at(base);` on a derived allocation, retain the exact pointer for
destruction or provide virtual destruction in the hierarchy.

**Notes** [note-declaration](#note-declaration)

### warn-init-base

> constructing '{base}' here ends the enclosing virtual object

`init_at` is given the base part of a virtual derived object. Include a
visible conversion of a derived pointer to its base. The new exact base cannot
stand in for the original object.

`init_at(as<mut Base*>(&obj), value);` can invalidate later use of `obj`. To
replace just a live base part while preserving the derived object, use
`*as<mut Base*>(&obj) = value;`.

**Notes** [note-source](#note-source)

## Optional warnings

An implementation may report the following hazards when it has useful
evidence. A warning alone is never a required error. See
[value semantics](value-semantics.md#15-required-diagnostics).

### warn-dangling

> '{pointer}' may refer to storage whose lifetime has ended

A pointer or view outlives its owner or is kept across a relocation. For
`let p: File* = &first; let second: File = first;` obtain `&second` before
observing the file. A saved pointer cannot follow a move.

**Notes** [note-source](#note-source), [note-moved](#note-moved),
[note-ended](#note-ended)

### warn-null-dereference

> '{pointer}' may be null here

A dereference can be reached with a known null pointer. For `p->ready()`,
guard the call with `p != null && p->ready()` when null means absent.

**Notes** [note-source](#note-source), [note-branch](#note-branch)

### warn-inactive-access

> '{operation}' may use an inactive slot through '{pointer}'

An unchecked pointer reaches an ended slot. For `drop_at(p); inspect(p);`
rebuild before reading. A tracked root read by name has separate required
checks.

**Notes** [note-ended](#note-ended), [note-moved](#note-moved)

### warn-overlap

> source '{source}' may overlap destination '{destination}'

An Advanced assignment or `take` can use overlapping slots. If indices can
coincide in `items[i] = copy items[j];`, guard them or first complete an
independent copy with `(old copy items[j])`. Prefer the specific cleanup
warning when applicable.

**Notes** [note-source](#note-source), [note-cleanup](#note-cleanup)

### warn-result-cleanup

> cleanup may access '{place}' after its return

A later cleanup retains access to a relocatable `[result]` local. For a guard
holding `&record`, finish the guard before `return record;` if it needs the
record. A non-relocatable result remains in its final place.

**Notes** [note-return](#note-return), [note-cleanup](#note-cleanup)

### warn-shallow-copy

> copy of '{type}' may duplicate ownership of '{resource}'

A `copy` shares a raw resource that both destructors release. For a copied
file descriptor, duplicate the resource or omit copying. Sharing an observer
alone can be valid.

**Notes** [note-declaration](#note-declaration)

### warn-field-drop

> manual destruction of '{field}' may be followed by automatic cleanup

A `drop` body calls `drop_at(&self.file);` while the field still has automatic
cleanup. Leave the field for that cleanup, or explicitly rebuild it before
cleanup reaches it.

**Notes** [note-cleanup](#note-cleanup)

### warn-partial-cleanup

> cleanup of '{owner}' may reach the extracted part '{part}'

A field or element was moved out and the enclosing object can still clean it
up. For `let f: File = files[i];` restore the slot or use `take files[i]` if a
default is appropriate. Prefer [warn-empty-cleanup](#warn-empty-cleanup) for a
proven empty slot.

**Notes** [note-moved](#note-moved), [note-cleanup](#note-cleanup)

### warn-self-relocation

> relocating '{type}' may invalidate an address stored inside it

For example, `listeners.push(Listener(&bus));` can move a registered listener
into a growing container. If the bus keeps an address, use a non-relocatable
listener in stable storage and store pointers in the array.

**Notes** [note-source](#note-source), [note-moved](#note-moved)

## Errors by subject

- [Source and syntax](#source-and-syntax)
- [Modules and declarations](#modules-and-declarations)
- [Order and lifetime](#order-and-lifetime)
- [Types and expressions](#types-and-expressions)
- [Constant initializers](#constant-initializers)
- [Native unions](#native-unions)
- [Bit reinterpretation and field offsets](#bit-reinterpretation-and-field-offsets)
- [Labels, jumps and switches](#labels-jumps-and-switches)
- [Closed enums](#closed-enums)
- [Control flow and calls](#control-flow-and-calls)
- [Lifecycle methods](#lifecycle-methods)
- [Layout and attributes](#layout-and-attributes)
- [Inheritance and dispatch](#inheritance-and-dispatch)
- [C integration](#c-integration)
- [Build messages](#build-messages)

## Source and syntax

The lexer checks
[tokens and literals](huc0-specification.md#3-lexical-structure). The parser
checks [syntax](huc0.ebnf) before name and type resolution. Report the first
token that prevents the construct from continuing.

### err-encoding

> invalid UTF-8 at byte {offset}

An input buffer has an invalid byte sequence. Point to the first malformed
sequence and ask for UTF-8 source.

### err-token

> unexpected character '{character}'

An active source contains a character outside the token grammar. For example,
the bootstrap identifier alphabet is ASCII. Ignore content inside comments and
strings where it is permitted.

### err-unterminated

> unterminated {construct}

A block comment, string, character literal, or balanced region has no closing
delimiter. Point to the opener and where the scan stopped.

**Notes** [note-source](#note-source)

### err-invalid-number

> invalid {base} literal '{literal}'

A digit, prefix, exponent or suffix is invalid. For example, `089` is invalid
octal. Use `89` for decimal. A floating suffix requires a complete
[floating literal](huc0-specification.md#32-literals). Write `1.0f32`
for `1f32` and `0x1.8p0f32` for `0x1.8f32`. The token `0x1f32` is a
valid hexadecimal integer.

### err-digit-separator

> digit separator must be between two {base} digits

Reject `1__000`, `0x_FF`, `1_u32` and `1.0_f32`. Write `1_000`,
`0xFF`, `1u32` or `1.0f32`.

### err-literal-spelling

> invalid {kind} literal at '{spelling}'

A string or character literal fails the lexical rules. Point to the malformed
content, such as an invalid escape.

### err-expected

> expected {expected} before {token}

A required token or expression is missing or misplaced. For `f(,);` indicate
the empty argument. For a missing closing delimiter also show the opener.

**Notes** [note-source](#note-source)

### err-reserved-name

> '{name}' cannot be used as {role}

An identifier position uses a reserved word or the lone placeholder `_`. For
example, `import a as _;` creates no usable name.

### err-this

> 'this' is reserved, use 'self' for a method receiver

A method uses the old receiver spelling, as in `this.field`. Use `self.field`
with a declared receiver.

### err-runtime-syntax

> '{token}' is unavailable in runtime source

An input to the standalone runtime translator contains a reserved phase word
or another unsupported numbered construct, such as `if1`.

### err-directive

> preprocessor directive '{directive}' is only valid inside a C block

For example, a top-level `#include` cannot supply a runtime module. Put C
headers in `extern "C"` or use a source import.

### err-intrinsic-name

> '{name}' is a compiler intrinsic and cannot be used as {role}

An intrinsic is redeclared, overloaded, or taken as a function value. Call it
directly, for example `drop_at(p);`.

### err-intrinsic-arguments

> '{name}' expects {expected} but received {actual}

An intrinsic has the wrong type or value argument list. For example,
`size_of<T>()` takes one type and no value, and `source_line()` takes neither.

### err-nesting-limit

> {construct} nesting exceeds the limit of {limit}

The parser, scanner, or type walk hits its host nesting guard. Point to the
innermost construct and reduce nesting. This limit is separate from calls in
the evaluator.

## Modules and declarations

Use [module identity](huc0-specification.md#21-modules) and
[declaration order](huc0-specification.md#22-declaration-order) at the actual
source position. A missing provider, a hidden declaration and a misspelled
identifier call for different repairs.

### err-module-header

> expected a module declaration at the start of '{file}'

The file begins with imports or ordinary declarations. Start with
`module app.main;` and then write imports.

### err-module-not-found

> cannot find source for module '{module}'

No configured search root provides the requested module. Show the requested
name and search roots in order.

**Notes** [note-import](#note-import)

### err-module-identity

> conflicting providers for module '{module}'

The same logical name resolves to two providers or incompatible
configurations, or a provider declares a different module. Show both names and
paths. A second path to the same source is no conflict.

**Notes** [note-import](#note-import)

### err-module-section

> file '{file}' cannot open namespace '{module}'

An imported runtime file tries to open another namespace. The runtime root may
open several. Authored staged source has separate ownership rules.

**Notes** [note-declaration](#note-declaration)

### err-late-import

> import of '{module}' must be in the initial import block

An import follows a declaration or a later namespace section. Move it just
after the initial module declaration.

### err-duplicate-import

> module '{module}' was already imported in this file

Two direct imports resolve to the same module, including different aliases or
import forms. Keep one. A diamond through two other modules is valid.

**Notes** [note-import](#note-import)

### err-import-alias

> import alias '{alias}' conflicts with '{name}'

Two imported modules bind the same alias, or the alias is reserved, such as
`c`. Use a distinct alias or `as _`.

**Notes** [note-import](#note-import)

### err-import-cycle

> import of '{module}' closes a cycle

The requested module is still loading. Print the path from its first active
import to this edge, for example `a -> b -> a`.

For a cycle `main -> parser -> grammar -> parser`, place the error on the
import in `grammar` and show the earlier import of `parser`. A diamond
reaching a module whose processing has finished reports nothing.

**Notes** [note-import](#note-import)

### err-module-hidden

> module '{module}' is not visible here

A qualified name refers to a loaded module outside this file's visible set.
Add a direct import or a public re-export path.

**Notes** [note-import](#note-import)

### err-private-name

> '{name}' is private to '{file}'

The module is visible but another file owns the private declaration. Expose a
public interface or move the use.

**Notes** [note-declaration](#note-declaration)

### err-unknown-name

> no declaration of '{name}' is visible here

Lookup fails at the use site. For `let a: i32 = b;` before the declaration of
`b`, move the declaration earlier. A later definition cannot repair an earlier
lookup. A call such as `panic("missing");` also needs a visible
declaration. The language supplies no function by that name
([runtime functions](huc0-specification.md#71-runtime-functions)).

### err-duplicate-name

> '{name}' is already defined in this scope

A second declaration conflicts with an existing one. An ordinary method
or static function permits only one forward across the type and all its
`impl` blocks. A matching module-scope function forward may repeat.

**Notes** [note-declaration](#note-declaration)

### err-forward-mismatch

> definition of '{name}' disagrees with its declaration in {part}

Visibility, file ownership, declaration kind, signature, calling
convention, or export information differs. A `union` forward that a
`struct` completes is a kind mismatch. Show the original declaration
and the mismatched part.

**Notes** [note-declaration](#note-declaration)

### err-forward-attribute

> attribute '{attribute}' is not allowed on this forward declaration

Attach definition-only attributes to the definition. Function forwards must
repeat `callconv` and `export` when present.

**Notes** [note-declaration](#note-declaration)

### err-missing-definition

> '{name}' was declared but has no required definition

A function or ordinary declared method lacks its required body at the end of
the defining file. An opaque structure or union used only through
pointers can stay incomplete.

**Notes** [note-declaration](#note-declaration)

### err-entry-point

> executable root '{module}' requires exactly one 'fn main() -> i32'

The executable has no suitable runtime entry, or the signature or number of
entries is wrong. A private root `main` is sufficient.

**Notes** [note-declaration](#note-declaration)

### err-global-startup

> global '{name}' needs {operation} but this build has no 'main'

A build without a runtime entry would need startup or shutdown code. A
[constant initializer](huc0-specification.md#223-constant-initializers)
with no cleanup can be emitted as data. Show the first runtime step,
such as a stored pointer read, a relocation unsupported by the target
or an address of a C thread-local object. For a self-link such as
`&ring[which()]`, point to the call that computes the index.

**Notes** [note-declaration](#note-declaration)

## Order and lifetime

These are required checks, including when warnings are disabled. See
[evaluation order](huc0-specification.md#51-left-to-right-evaluation),
[tracked roots](huc0-specification.md#612-checked-use-of-relocated-roots) and
[manual storage](huc0-specification.md#67-manually-managed-storage).

### err-guarded-old

> 'old' cannot appear inside the {operand} of '{operator}'

Within a full expression reject an `old` marker anywhere in the right operand
of `&&` or `||` or a value arm of `?:`. Check before constant folding. Include
nested calls in that operand. Highlight both the marker and the guarding
operator.

```huc
p != null && (old p->ready());   // error
p != null && p->ready();         // perform the call at the usual time
(old p != null && p->ready());   // perform the entire test early
```

```text
error [err-guarded-old] 'old' cannot appear inside the right operand of '&&'
note [note-guard] '&&' can skip this operand
```

For `dst = flag ? wrap(old src) : make();` use an `if` with an
assignment per branch if the flag should be tested before cleanup.
If it must be tested later,
[save the input](guidelines.md#23-check-what-old-saves)
before the statement. A fix must preserve the intended timing.

**Notes** [note-guard](#note-guard)

### err-old-position

> 'old' must begin a parenthesized expression or the sole argument of a call

In `x = old f();` add parentheses around the marked expression. In
`f(old x, y)` write `f((old x), y)`. A single trailing comma is allowed.

### err-old-nested

> 'old' cannot occur inside another 'old' operand

In `(old f(old x))` the outer marker already moves the call earlier. Choose
one evaluation boundary.

**Notes** [note-source](#note-source)

### err-old-void

> 'old' requires a value, but '{expression}' returns void

A void operation cannot initialize the hidden local. Write `log();` as its own
statement instead of `(old log());`.

### err-inactive-root

> cannot {operation} '{place}' while it is {state}

A tracked local or by-value parameter is Inactive or MaybeActive where used.
Check named reads, address-taking, selection, and further transfers. Show the
move or branch that left it unavailable. Assignment to the whole mutable root
can initialize it.

```huc
if (send) { consume(x); }
inspect(&x);                   // x may have moved
```

Inspect `x` on the path that retains it, or reinitialize it first.
For `x = Text(x.size());` cleanup makes the local Inactive. Save
the size before assignment or write `x = Text(old x.size());`.

**Notes** [note-moved](#note-moved), [note-ended](#note-ended),
[note-branch](#note-branch), [note-declaration](#note-declaration)

### err-destination-root

> '{root}' must stay active until the store to '{destination}' completes

A store to a field or element consumes its containing tracked root, as in
`x.count = consume_and_count(x);`. The same rule applies to recognized aliases
such as `(&x)->count`.

**Notes** [note-moved](#note-moved)

### err-receiver-moved

> call arguments move the borrowed receiver '{root}'

An argument transfers the root needed by a borrowed receiver. In
`x.part.absorb(wrap(x))` the nested call transfers `x`. Pass an independent
input.

**Notes** [note-moved](#note-moved), [note-source](#note-source)

### err-argument-address

> call both takes the address of '{root}' and moves it

One argument passes the direct address of a tracked root or inline field while
another consumes the root. Both `f(&x, x)` and `f(x, (old &x))` fail.
Reordering does not resolve the conflict. A completed observation in
`f(length_of(&x), x)` is allowed.

**Notes** [note-moved](#note-moved), [note-source](#note-source)

### err-fixed-move

> cannot move '{place}' from a fixed or read-only source

Relocating an existing Advanced value, including an owned receiver, requires a
mutable binding or writable place. Use an explicit `copy` when available, or
accept a borrowed pointer.

**Notes** [note-declaration](#note-declaration)

### err-nonrelocatable

> cannot relocate an existing value of type '{type}'

A binding, return or argument tries to move a value out of an existing place.
This includes arrays or structures containing a non-relocatable part. Build a
fresh value at the destination. A marked fieldwise argument occupies a
separate local, while a normal by-value parameter can receive a fresh marked
argument directly.

**Notes** [note-declaration](#note-declaration),
[note-required-type](#note-required-type)

### err-copy-unavailable

> '{type}' does not support 'copy'

An explicit copy needs an eligible copy operation on each Advanced part. A
`[nocopy]` owner, an Advanced type with no copy, or an array of such elements
cannot be copied.

**Notes** [note-declaration](#note-declaration),
[note-member-unavailable](#note-member-unavailable)

### err-take-place

> 'take' requires an existing place

A temporary result such as `take make_file()` is not a place. Use the fresh
result directly.

### err-take-default

> 'take' cannot rebuild '{place}' because '{type}' has no default initializer

Advanced `take` needs an eligible writable source and a default replacement.
Supply a zero-argument init or replace the slot explicitly. A Basic `take`
only reads.

**Notes** [note-declaration](#note-declaration),
[note-member-unavailable](#note-member-unavailable)

### err-drop-target

> 'drop' requires a mutable named local or by-value parameter

Reject `drop self.file;`, `drop *p;`, and a fixed binding. For an eligible
root check that it is Active too. Manual destruction leaves automatic cleanup
due.

**Notes** [note-declaration](#note-declaration)

### err-active-target

> only a mutable named local or by-value parameter has a writable active flag

A field, global, borrowed `self` or indirect place cannot have its cleanup
changed this way. An owned `mut self` is eligible.

**Notes** [note-declaration](#note-declaration)

### err-active-form

> the active flag accepts only a statement assigning literal true or false

Reject reading `x.[active]`, assigning a variable or using a different name in
brackets. Write `x.[active] = false;` only when cancellation is intended.

### err-noinit

> 'noinit' cannot be used on {target}

Reject an initializer next to `[noinit]`, a parameter, or a fixed field or
global. A fixed local may get its first value later.

**Notes** [note-declaration](#note-declaration)

### err-fixed-reinit

> fixed local '{name}' may already have a value

Assigning a fixed `[noinit]` local requires it to be definitely Inactive. If
one branch already initialized it, assign only on the other branch.

**Notes** [note-branch](#note-branch), [note-source](#note-source)

### err-storage-pointer

> '{operation}' requires a writable pointer to a complete object, found
> '{type}'

`init_at` and `drop_at` need `mut T*`. A fixed pointer binding is fine if the
pointee is writable. Passing `T*` fails.

**Notes** [note-declaration](#note-declaration)

### err-result-declaration

> '{name}' cannot be a result local because {reason}

`[result]` belongs on a local whose type equals the function's value result.
Reject a parameter, field, global, a void or never result, and a simultaneous
`align` attribute.

**Notes** [note-required-type](#note-required-type)

### err-result-overlap

> result local '{name}' overlaps the scope of '{other}'

Only one result local can be in scope. Put independent results in separate
branch scopes.

**Notes** [note-declaration](#note-declaration)

### err-result-return

> return must name the in-scope result local '{name}'

An in-scope `[result]` local requires `return name;`. In place of
`return make();` assign the value to the local and return its name.

**Notes** [note-declaration](#note-declaration)

## Types and expressions

Use the expected type from the
[binding](huc0-specification.md#61-destructive-relocation-contexts), the
[literal rules](huc0-specification.md#521-contextual-numeric-literals) and
[casts](huc0-specification.md#55-casts).

### err-object-type

> '{type}' cannot be used as {role}

A binding or field requires a complete runtime object type. For example,
`void` and `never` cannot be ordinary parameter types.

**Notes** [note-declaration](#note-declaration)

### err-incomplete-type

> '{operation}' requires the complete type '{type}'

A field, variable, call or operation needs a complete type at its use.
After `struct Node;`, `size_of<Node*>()` works. Move `size_of<Node>()`,
`p->value` and `p + 1` below the definition. An inline method body sees
the complete structure. A field default still sees the unfinished type.

**Notes** [note-declaration](#note-declaration)

### err-recursive-layout

> '{type}' contains itself through '{path}'

An inline field, base, or array would require infinite size. Store a pointer
instead of an inline `Node` in `Node`.

**Notes** [note-declaration](#note-declaration)

### err-type-mismatch

> cannot use '{actual}' where '{expected}' is required

A value cannot bind to the destination, parameter or return type. For example,
`let n: i32 = p;` cannot read an `i32*`. Use `*p` only with a valid pointee.

**Notes** [note-required-type](#note-required-type)

### err-void-value

> '{operation}' returns void and cannot supply a value

A statement-only operation such as `init_at(p, x)` or Advanced assignment
appears in a value context. Use a separate statement.

### err-literal-kind

> cannot use this {kind} literal as '{type}'

Integer and floating literal kinds do not cross implicitly. Write
`let x: f32 = 1.0;` instead of using `1`.

**Notes** [note-required-type](#note-required-type)

### err-literal-range

> value {value} does not fit '{type}'

Check the exact result of unsuffixed literal-only integer arithmetic.
`let n: u8 = 200 + 100;` fails, while `200 + 100 - 50` fits. A candidate
eliminated by this test need not produce an error if another overload wins.

Check each floating literal after rounding to its suffixed or inferred
type. `1e200f32` would round to infinity and is an error. Rounding to a
finite value, including a subnormal or zero, is valid. For instance,
`1e-50f32` rounds to zero. See
[contextual numeric literals](huc0-specification.md#521-contextual-numeric-literals).

**Notes** [note-required-type](#note-required-type)

### err-literal-division

> zero divisor in a literal-only integer expression

The divisor of integer `/` or `%` is zero, as in `4 / (1 - 1)`. A division
executed on runtime operands follows the runtime arithmetic rules.

### err-literal-shift

> shift count {amount} is outside the range for '{type}'

For a literal-only shift the count must be nonnegative and smaller than the
inferred width. For example, `let b: u8 = 1 << 8;` fails.

### err-common-type

> '{left}' and '{right}' have no common type for '{operator}'

Operands or conditional arms cannot widen to a common type. For example, `u64`
and `i64` do not implicitly combine. Choose a conversion that is appropriate
for the values.

### err-operator

> '{operator}' cannot be applied to {operands}

The selected built-in operation has incompatible operands, for example
multiplication of two pointers. Check each operand's type.

### err-condition

> expected a boolean condition, found '{type}'

An integer or a closed enum is used as a condition or logical operand. Use
`count != 0` or compare with an enumerator. Raw pointers have a contextual
boolean conversion.

### err-not-place

> '{operation}' needs an addressable data place

Reject `&42`, `&make()` and `&f` for a function `f`. Bind a value first, or
use a function's name directly.

### err-read-only

> cannot modify '{place}' through {access}

The assignment, writable borrow or method call requires permission the source
lacks. A writable root still cannot overwrite a fixed field. Check each level
of pointer access.

**Notes** [note-declaration](#note-declaration)

### err-pointer-conversion

> cannot bind '{source}' to '{target}' without changing access or pointee type

For example, `T*` cannot become `mut T*` by binding or by `as`. A
pointer-to-pointer conversion cannot substitute a derived pointee slot for a
base slot.

**Notes** [note-required-type](#note-required-type)

### err-cast

> 'as' cannot convert '{source}' to '{target}'

No explicit conversion exists between these types. `as<Derived*>(base)` cannot
downcast a base pointer. An unchecked cast requires an independent proof about
the object. `as<Kind>(raw)` cannot produce a closed enum. Use `enum_as`, which
requires a named value.

### err-pointer-cast

> 'ptr_as' cannot convert '{source}' to '{target}'

Use raw pointer pairs, plain function pairs or the permitted conversions to
and from `usize`. A data pointer cannot convert directly to a function value.
A virtual slot has no such conversion.

### err-member-access

> use '{expected}' to access '{member}' on '{type}'

The access operator is wrong for the receiver. Use `p->field` for a pointer,
`obj.field` for a value and `Type::name` for a static function.

### err-unknown-member

> '{type}' has no visible member named '{member}'

There is no matching field or method when lookup takes place. An inline
method sees all members in its structure. To use a method defined in a
later `impl`, add a forward in the structure or in an earlier `impl`. For an
[`offset_of`](huc0-specification.md#674-target-layout-queries) path,
point to the first missing name. A base part has no member name.

**Notes** [note-declaration](#note-declaration)

### err-array-count

> array length {count} must be a positive integer literal

Reject a zero length or computed runtime length in the concrete array type.
For example, use `i32[4]`. A staged length must reduce to a valid count before
printing.

### err-array-index

> cannot index '{type}' with '{index_type}'

Indexing requires an array or eligible pointer and an integer index.
A constant index outside the bounds of an array is a separate case.
It gets [warn-array-bounds](#warn-array-bounds), or an error during
[required constant evaluation](#constant-initializers).

### err-array-literal

> array literal does not match '{type}' because {reason}

Report an empty literal, a non-array destination, a wrong element count or an
incompatible element. For `let a: i32[2] = [1];` give both counts. Without
context look for a common element type.

**Notes** [note-required-type](#note-required-type)

### err-layout-size

> layout of '{type}' exceeds the object size limit of {limit} bytes

The total layout overflows `usize` or the selected target's limit. For an
array, report the count and element size used before any wrapping.

**Notes** [note-declaration](#note-declaration)

### err-layout-query

> '{query}' requires one complete runtime object type

A layout query such as `size_of<void>()` cannot obtain an object layout. Type
aliases resolve before the check. No value argument is evaluated.

## Constant initializers

Apply the [constant rules](huc0-specification.md#223-constant-initializers)
at every optimization level. That section defines required constant
evaluation. Reject an unknown name even in a skipped arm. A valid
initializer requiring startup gets [err-global-startup](#err-global-startup)
only in a build without `main`. A comparison such as
`&"abc"[1] == &"bc"[0]` needs startup even when the compiler stores
the literals separately. For a runtime operation with known invalid
operands see
[warn-startup-undefined](#warn-startup-undefined).

### err-constant-conversion

> cannot convert {value} to '{type}' during constant evaluation

Point to the reached cast. In `let small: u8 = as<u8>(256.0);` the
floating value is outside the range of `u8`. For a conversion to an
unnamed enum value use [err-enum-member](#err-enum-member).

### err-constant-index

> index {index} is outside {range} in a constant address

Point to the failing index and give the bounds of that dimension.
For `grid: u32[4][2]`, `&grid[1][4]` is a valid end pointer.
In `&grid[2][0]` the first index is already out of range.

### err-constant-operation

> {reason} during constant evaluation of '{operation}'

Use this error when no more specific one applies. Show the operation,
operand values and types. Examples include signed overflow, a zero
integer divisor, an invalid shift count, ordering unrelated pointers
and arithmetic beyond the end pointer. In a constant global,
`1i32 / 0i32` fails here. Literal-only expressions keep
[err-literal-division](#err-literal-division) and
[err-literal-shift](#err-literal-shift).

### err-global-self-read

> global '{name}' cannot be read in its own initializer

Both `let n: i32 = n;` and `let n: i32 = *&n + 1;` read the value
being initialized. Point to the name that supplies the value, even
in a skipped operand.

For [self-links](huc0-specification.md#223-constant-initializers),
check the index separately. In `&ring[ring[0].index]` the second
`ring` reads a field. In `&ring[which()]` the array supplies only
storage. If the call must run in a build without `main`, report
[err-global-startup](#err-global-startup).

**Notes** [note-declaration](#note-declaration)

## Native unions

Use the [union rules](huc0-specification.md#412-native-unions)
and the existing messages.

| Failure | Diagnostic |
|---|---|
| Empty body, an initializer or an attribute on a member | [err-expected](#err-expected) at the offending token |
| Conflicting forward or repeated member name | [err-forward-mismatch](#err-forward-mismatch) or [err-duplicate-name](#err-duplicate-name) |
| Missing layout or recursive inline storage | [err-incomplete-type](#err-incomplete-type) or [err-recursive-layout](#err-recursive-layout) |
| Forbidden attribute, insufficient packing cap or address of an under-aligned member | [err-attribute-target](#err-attribute-target), [err-pack-alignment](#err-pack-alignment) or [err-packed-field](#err-packed-field) |
| Union in a `callconv(c)` signature, even by typed pointer or alias | [err-c-signature](#err-c-signature) |
| An `impl` that names a union | [err-impl-target](#err-impl-target) |

An Inactive local still gets the usual binding error. An Active
binding can contain an empty union. Apply the
[replacement warnings](huc0-specification.md#84-warnings-and-checking-builds)
when two paths overlap. Member lifetime violations in runtime
code remain unchecked.

## Bit reinterpretation and field offsets

Check [`bit_as`](huc0-specification.md#551-reinterpreting-bits-with-bit_as)
after typing the operand independently. Check the
[`offset_of` path](huc0-specification.md#674-target-layout-queries)
one field at a time. Use these diagnostics for syntax and type errors.

| Failure | Diagnostic |
|---|---|
| Redeclaring either intrinsic or using it as a function value | [err-intrinsic-name](#err-intrinsic-name) |
| Wrong value count for `bit_as` | [err-intrinsic-arguments](#err-intrinsic-arguments) |
| Ineligible source or target, including an array of an excluded type | [err-object-type](#err-object-type) with the role `a bit_as source`, `a bit_as target` or `an offset_of record`. Check eligibility before comparing sizes |
| Missing leading dot, value expression, index, call or `->` in a field path | [err-expected](#err-expected) at the first unexpected token |
| Undeclared type name in `offset_of` | [err-unknown-name](#err-unknown-name) at the use. A later type declaration cannot supply the name |
| Unknown field in a complete record | [err-unknown-member](#err-unknown-member) on the first missing name in the original path, using the type reached so far |
| Incomplete record at the query | [err-incomplete-type](#err-incomplete-type) or [err-c-incomplete](#err-c-incomplete) |

For `offset_of<Packet>(header.length)` suggest `.header.length`.
An under-aligned field alone is valid here. No address is taken.

### err-bit-as-size

> 'bit_as' requires equal sizes, but '{source}' has size {source_size} and
> '{target}' has size {target_size}

Show both types and sizes in target bytes. For `bit_as<u32>(1.0)`,
the operand is `f64` (8 bytes) and `u32` needs 4 bytes.
Use `1.0f32` to read a single-precision pattern.

### err-offset-field

> cannot use '{name}' in 'offset_of' on '{type}': {reason}

Point to the first invalid field in the path. Identify a bit-field,
a method or an intermediate type through which the path cannot
continue. Suppose that `header` in `Packet` had the type `Header*`.
Then `offset_of<Packet>(.header.length)` could not follow that
pointer, and the error would point to `length`. Show the declaration
when available.

**Notes** [note-declaration](#note-declaration)

## Labels, jumps and switches

The [label rules](huc0-specification.md#732-labels-and-goto) require
checking declarations before resolving jumps. These checks also apply
when no jump uses the label. The following rules use existing messages.

| Rule | Message |
|---|---|
| Two statements with the same label in one block | [err-duplicate-name](#err-duplicate-name) at the second declaration, pointing to the first |
| `label`, `goto`, `switch`, `case` or `enum` where an identifier is required, such as a local's name. After `.`, `->` or `::` a keyword is a name, as in `c::label()` | [err-reserved-name](#err-reserved-name) |
| A missing colon in `label done;`, a missing statement after `label done:`, a colon before an arm body, a late or second `else`, or an invalid exit such as `break label rows;` | [err-expected](#err-expected) |
| A selector that is no integer, `c8`, `bool` or closed enum | [err-object-type](#err-object-type) with the role `a switch selector` |
| A literal outside its own suffix's range, or a case value outside the selector's range after applying any minus | [err-literal-range](#err-literal-range) |
| A hint other than `likely` or `unlikely` on an arm, or a list on `switch` itself | [err-attribute-target](#err-attribute-target) |
| `break;` or `continue;` in an arm with no enclosing loop | [err-loop-control](#err-loop-control). A `switch` supplies no loop |
| A use that fails after a legal jump, or where the arms join | [err-inactive-root](#err-inactive-root) at the use, with [note-moved](#note-moved) or [note-branch](#note-branch) |

For `retry: client::open();` suggest `label retry: client::open();`.
For `x: i32 = 1;` suggest a `let` declaration (see
[err-binding-syntax](#err-binding-syntax)). An empty target is
`label done: {}`.

### err-unknown-label

> no label named '{name}' is visible here

Point to the name after `goto`, `break` or `continue`. In
`let rows: i32 = 0; break rows;` the variable supplies no label.

### err-loop-target

> label '{name}' must name a loop enclosing this '{statement}'

For [a named loop exit](huc0-specification.md#733-labeled-loop-exits)
resolve the name first, then check the statement it labels. Point
to `rows` in the exit and show the label on the block.

```huc
label rows: {
    while (more()) {
        continue rows;    // error, rows labels a block
    }
}
```

To select the loop, put `label rows:` directly before `while`.
A label on a loop that has already ended also gives this error.

**Notes** [note-declaration](#note-declaration)

### err-multiple-labels

> a statement can have only one label

Report the second prefix once, even if the names are the same.
In `label a: label b: {}` show the first prefix in the note.

**Notes** [note-declaration](#note-declaration)

### err-label-shadow

> label '{name}' shadows a label in an enclosing block

A label in an inner block has the same name as an enclosing label.
Report the inner label and show the outer declaration, even if it
comes later. Avoid repeating the conflict at each jump.

**Notes** [note-declaration](#note-declaration)

### err-jump-binding

> jump to '{label}' skips the declaration of '{name}'

Point to the label name in `goto`. Show the skipped declaration and
the target, even for an uninitialized binding.

```huc
if (skip()) { goto ready; }   // error, skips the binding of file
let [noinit] mut file: File;
label ready: file = open(path);
```

Move the declaration above the `if` to bring the slot into scope on
both paths.

**Notes** [note-declaration](#note-declaration)

### err-switch-coverage

> switch does not cover {missing} and has no 'else'

Point to `switch`. Give one missing integer or boolean value, or the
original name of an omitted enumerator. Suggest a case or a final `else`.

### err-duplicate-case

> case value {value} is already covered

Point to the second occurrence, even within one list. With an `i32`
selector, `case -1u8, 255` repeats the value 255. The note points to
`-1u8`.

**Notes** [note-case](#note-case)

### err-case-value

> '{value}' cannot be a case value for '{type}'

The [case](huc0-specification.md#731-switch-statements) requires a
permitted literal or constant for the selector type. A fixed global
or a member of another enum fails this check. For `case -128i8`
report [err-literal-range](#err-literal-range) at `128i8`. For
`case -1` on a `u8` selector show the whole signed value.

## Closed enums

Check the [enumerators](huc0-specification.md#411-closed-enums) in
declaration order. The following rules use existing messages.

| Rule | Message |
|---|---|
| A repeated enumerator name, or a method named like an enumerator | [err-duplicate-name](#err-duplicate-name) |
| A value outside the representation's range. Check this before duplicates | [err-literal-range](#err-literal-range) |
| A bare reference such as `word = name` | [err-expected](#err-expected), showing the required form `Kind::name` |
| A reference to itself, to a later member or to an unknown member | [err-unknown-member](#err-unknown-member) |
| A reference to a member of another enum | [err-type-mismatch](#err-type-mismatch) |
| A representation that is no built-in integer type or `c8` | [err-object-type](#err-object-type) with the role `an enum representation` |
| A default for an enum without a named zero | [err-missing-init](#err-missing-init), naming the binding or subobject that needs the default |
| `as<E>(raw)`, or `as<T>(e)` where `T` is not the representation | [err-cast](#err-cast) |
| An `enum_as` operand whose type is not exactly the representation | [err-type-mismatch](#err-type-mismatch) |
| An enum where an integer or another enum is required, or the reverse | [err-type-mismatch](#err-type-mismatch) |
| Arithmetic or a bit operation on an enum | [err-operator](#err-operator) |
| An enum as a condition | [err-condition](#err-condition) |
| A lifecycle or virtual method in an enum `impl` | [err-impl-member](#err-impl-member) |
| A native enum in a `callconv(c)` signature | [err-c-signature](#err-c-signature) |
| A native enum as a variadic argument | [err-c-variadic](#err-c-variadic) |

For `as<Kind>(raw)` explain that
[`enum_as<Kind>(raw)`](huc0-specification.md#55-casts) requires a
named value of the exact representation type.

### err-enum-value

> value {value} of '{name}' is already named '{original}'

Show the original declaration in the note. For `name = 1, word = 1`
point to the second initializer and suggest `word = Kind::name` if
an alias was intended. An offset such as `Kind::name + 0` requests a
distinct value. For `name = 1, end = 0, word` the implicit value of
`word` is already taken. Point to `word` and suggest assigning an
unused value.

An alias leaves numbering unchanged. In `enum E:u8 { a, b=E::a, c, d=1 }`,
`c` has value 1, so `d` conflicts with it.

**Notes** [note-declaration](#note-declaration)

### err-enum-member

> value {value} names no member of '{type}'

Point to the literal operand or reached constant conversion in
`enum_as` and show the enum declaration. For untrusted input, check
membership before converting.

**Notes** [note-declaration](#note-declaration)

## Control flow and calls

See [control flow](huc0-specification.md#7-functions-and-control-flow),
[overload resolution](huc0-specification.md#75-overload-resolution) and
[function values](huc0-specification.md#411-function-types).

### err-binding-syntax

> expected a declaration of the form 'let name: Type'

Reject a type-first declaration or missing binding type in runtime source.
Write `let count: usize = 0;`. Use the declaration grammar for the active
language.

### err-initializer-required

> fixed binding '{name}' requires an initializer

A fixed local or global omits its initializer. Supply a value. A fixed local
with `[noinit]` can instead be initialized once later.

**Notes** [note-declaration](#note-declaration)

### err-assignment-target

> cannot assign to '{expression}'

An assignment requires a place. For example, `(c ? a : b) = x;` tries to
overwrite a conditional value. Select an address or write separate
assignments.

### err-block-required

> expected a braced body after '{construct}'

Single statements and empty loop bodies need braces. Write
`if (ready) { run(); }`.

### err-for-header

> expected a three-part 'for' header with two semicolons

A range-style loop or a declaration in the update list is invalid. Use
`for (let mut i: usize = 0; i < n; i += 1)` followed by a block.

### err-loop-control

> '{statement}' has no enclosing loop

An unnamed `break;` or `continue;` is outside a loop in the same
function. For generated statements use the insertion context.
For a named exit, use the [label diagnostics](#labels-jumps-and-switches).

### err-return

> cannot return {value} from a function returning '{type}'

The return lacks a required value, supplies a value to a void function or
appears in a `never` function. Check the declared result.

**Notes** [note-required-type](#note-required-type)

### err-fallthrough

> function '{name}' can reach its end without {requirement}

A reachable path falls through a value-returning function, or a `never` body
can complete normally. A final expression is not an implicit return.

**Notes** [note-declaration](#note-declaration)

### err-not-callable

> '{expression}' has type '{type}' and cannot be called

A non-function value is used as a callee. For example, check for a local named
`size` where `size()` was intended.

**Notes** [note-declaration](#note-declaration)

### err-call-arity

> '{callee}' expects {expected} arguments but received {actual}

A call does not supply the declared argument list. A function-valued field
takes exactly its written arguments. No receiver is inserted.

**Notes** [note-declaration](#note-declaration)

### err-no-match

> no matching {kind} for '{call}'

No eligible candidate accepts the supplied argument types, count, permissions
or literal values. Show why each relevant candidate failed, including the
offending argument.

**Notes** [note-candidate](#note-candidate),
[note-required-type](#note-required-type)

### err-ambiguous-call

> call to '{callee}' is ambiguous

Two or more viable candidates tie. For inits taking `u8` and `u16`, `V(1)`
ties. `V(1u8)` names the intended argument type.

**Notes** [note-candidate](#note-candidate)

### err-function-type

> invalid function type '{type}' because {reason}

Use a list of parameter types, an explicit result, and only permitted
attributes. Reject names and binding permissions inside the list and
`mut fn(...)`. A writable pointer to a function slot uses a pointer layer.

### err-function-value

> '{name}' cannot be used as a function value

A lifecycle operation, intrinsic, bound method, or other ineligible callable
is used as a value. For `object.run` use the eligible unbound `Type::run` and
supply the receiver explicitly.

**Notes** [note-declaration](#note-declaration)

### err-function-signature

> function type '{actual}' does not match '{expected}'

Parameter types, including receiver and pointer permissions, result, calling
convention and virtual slot kind must match. Plain callbacks and virtual slots
cannot be exchanged.

**Notes** [note-required-type](#note-required-type),
[note-declaration](#note-declaration)

### err-virtual-slot

> invalid virtual function slot for '{name}' because {reason}

A virtual function type requires a pointer receiver to a virtual structure, no
simultaneous calling convention, and a matching virtual method. A free
function supplies no slot.

**Notes** [note-declaration](#note-declaration)

### err-function-comparison

> cannot compare '{left}' with '{right}' using '{operator}'

Function values support the specified equality comparisons, including null. A
comparison of incompatible signatures or ordering by code address is invalid.

## Lifecycle methods

See
[structures and fieldwise construction](huc0-specification.md#46-structures),
[methods](huc0-specification.md#463-methods-and-impl) and
[explicit copying](huc0-specification.md#66-explicit-logical-copying).

### err-impl-target

> cannot define methods for '{type}' in this 'impl'

An `impl` must name an eligible HUC structure or closed enum directly, in the
owning file and namespace. Do not extend a foreign type, a native union
or a type alias this way.

When the name resolves, point to its declaration.

**Notes** [note-declaration](#note-declaration)

### err-impl-member

> '{member}' cannot be introduced by this 'impl'

Declare lifecycle and virtual methods in the structure before supplying
their bodies in an `impl`. Only ordinary methods and static functions
can have forwards in an `impl`. These are also the only members allowed
in an `impl` for a closed enum.

**Notes** [note-declaration](#note-declaration)

### err-receiver

> invalid receiver for '{method}', expected {expected}

A receiver must be first, have the declared permission and use the right form.
A static function has no `self`. A call such as `p->change()` needs a writable
pointee if the receiver is `&mut self`.

**Notes** [note-declaration](#note-declaration)

### err-init-signature

> 'init' must borrow a writable receiver and declare no result type

Use `fn init(&mut self, n: i32)` followed by the entries and body or a
permitted declaration. An owned receiver would require an object that has yet
to be built.

### err-missing-init

> '{type}' has no initializer for {use}

The operation needs an available init. A mutable field of structure type
without an initializer, for example, needs a zero-argument init unless its
declaration skips initialization. A closed enum has a default only when zero
has a name.

**Notes** [note-declaration](#note-declaration),
[note-member-unavailable](#note-member-unavailable)

### err-field-initializer

> initializer of '{type}' leaves fixed field '{field}' uninitialized

A fixed field has neither a declaration initializer nor an entry. Supply
`field = value` in every relevant init. Assignment in the body is too late.

**Notes** [note-declaration](#note-declaration)

### err-init-entry

> invalid initializer entry for '{field}' because {reason}

A named entry must select an eligible earlier field exactly once and follow
declaration order. List `x = x, y = y` when `x` precedes `y`.

**Notes** [note-declaration](#note-declaration), [note-source](#note-source)

### err-fieldwise-form

> fieldwise '{member}' must be a complete declaration in the structure body

A fieldwise `init` or `copy` ends with a semicolon and accepts no body or
initializer list. A later `impl` cannot supply one. `[fieldwise]` on `drop` is
invalid.

**Notes** [note-declaration](#note-declaration)

### err-fieldwise-parameter

> fieldwise parameter '{parameter}' must name an earlier field in declaration
> order

A parameter is duplicated, names no matching field, names a base field or
padding, or occurs out of order. A field below the init is unavailable.

**Notes** [note-declaration](#note-declaration)

### err-fieldwise-mut

> fieldwise parameter '{parameter}' cannot have binding 'mut'

Remove `mut` before the parameter name. In `p: mut Item*` the permission is
part of the type and remains valid.

### err-fieldwise-type

> parameter '{parameter}' of type '{source}' cannot initialize field type
> '{target}'

The parameter type selects the init. Its value must convert to the field's
type without relying on an implicit narrowing conversion.

**Notes** [note-declaration](#note-declaration),
[note-required-type](#note-required-type)

### err-copy-signature

> 'copy' must have the signature 'fn copy(&self) -> {type}'

Reject a writable receiver, extra parameter, wrong result, or second copy
declaration. Make duplication explicit through `copy value`.

**Notes** [note-declaration](#note-declaration)

### err-nocopy-method

> '{type}' forbids copying and cannot declare 'copy'

`[nocopy]` on the structure rules out both a written and a fieldwise copy.
On a base it rules out only a fieldwise copy in the derived structure, with
[err-fieldwise-copy](#err-fieldwise-copy).

**Notes** [note-declaration](#note-declaration)

### err-fieldwise-copy

> fieldwise copy of '{type}' cannot copy '{part}'

At completion, report the particular non-copyable field or base part. For an
owning pointer that is mechanically copyable, logical independence remains the
author's responsibility.

**Notes** [note-declaration](#note-declaration)

### err-drop-signature

> 'drop' must have the signature 'fn drop(&mut self) -> void'

Reject extra parameters, a fixed or owned receiver, a result other than void,
or a second drop definition.

**Notes** [note-declaration](#note-declaration)

### err-lifecycle-call

> cannot call lifecycle method '{name}' directly

Use construction, `copy x`, or `drop x;` with an eligible binding. For a
manually managed slot, use the corresponding storage operation.

**Notes** [note-declaration](#note-declaration)

### err-relocation-hook

> '{operation}' cannot customize relocation or assignment

An attempt to declare a special move constructor or assignment operator is
invalid. Use a named operation for a custom replacement strategy.

## Layout and attributes

Check [attributes](huc0-specification.md#49-attributes) with the selected
target. Report the declaration, argument, and target property that together
make an operation invalid.

### err-unknown-attribute

> unknown attribute '{name}'

An attribute has no definition in the current language. For example,
`[alini(8)]` cannot request alignment. Use `[align(8)]`.

### err-attribute-target

> '{name}' does not apply to {target}

An attribute is attached to the wrong construct, for example
`if [align(8)] (flag)` or `noalias` on a non-pointer parameter.

### err-attribute-conflict

> '{attribute}' conflicts with '{other}' on this declaration

Two entries repeat or contradict each other, for example `[inline, noinline]`.
Identify both spans.

**Notes** [note-source](#note-source)

### err-attribute-argument

> '{name}' expects {expected}, found {actual}

The number, kind or range of operands is invalid. For `align(3)` explain the
power-of-two constraint. For `unroll(0)` give the valid range.

### err-alignment

> alignment {requested} is invalid for '{type}' on {target}

The request lowers natural alignment or exceeds target support. Give the
natural and maximum alignments with the target type.

**Notes** [note-declaration](#note-declaration)

### err-pack-alignment

> packing to {cap} bytes would lower the explicit alignment of '{field}'

A packed field, including a nested part, carries a stronger explicit
requirement. Increase the cap or store an indirect object.

**Notes** [note-declaration](#note-declaration)

### err-packed-field

> cannot {operation} under-aligned field '{field}'

Taking its address, using a method receiver, constructing directly on it, or
storing an Advanced field there requires alignment the field lacks. For a
Basic value use an aligned local and copy by value. The fieldwise init rule
provides that copy for a supplied argument.

**Notes** [note-declaration](#note-declaration)

### err-bit-field

> invalid bit-field '{field}' because {reason}

Use the permitted integer or boolean type and width. `bits(0)` requires
unnamed padding. A named boolean takes exactly one bit. A bit-field cannot
also request alignment.

If zero-width padding alone leaves a structure with no storage, point
to the padding. Remove the padding to declare an empty structure.

**Notes** [note-declaration](#note-declaration)

### err-bit-field-address

> bit-field '{field}' has no address

Even a full-width bit-field cannot supply `&flags.mode`. Copy to an
addressable local and write back if needed.

**Notes** [note-declaration](#note-declaration)

### err-inline-required

> direct call to '{function}' cannot satisfy 'inline'

A required direct inline expansion fails, for example on an all-inline
recursive cycle. An indirect function-value call does not impose this
requirement.

**Notes** [note-declaration](#note-declaration)

### err-kernel-declaration

> invalid GPU kernel '{name}' because {reason}

The target must support the kernel convention, the result must be void, and
launch bounds must be valid for the target. Distinguish an unsupported target
from an invalid block size.

### err-kernel-call

> GPU kernel '{name}' must be launched through the GPU library

A direct call or an attempt to take the kernel as a function value cannot
launch it. A launch-time limit violation is a library report.

**Notes** [note-declaration](#note-declaration)

## Inheritance and dispatch

See [inheritance](huc0-specification.md#410-inheritance-and-virtual-methods)
and [function values](huc0-specification.md#411-function-types).

### err-base-type

> '{type}' cannot be a base of '{derived}' because {reason}

A single complete eligible HUC base is required. A foreign type, a leaf, a
second base or a cycle is invalid.

**Notes** [note-declaration](#note-declaration)

### err-hierarchy-attribute

> '{attribute}' is invalid in this hierarchy

A virtual root already permits derivation. Reject `[base, virtual]`, adding
`[virtual]` below a root, or packing a base or derived type.

**Notes** [note-declaration](#note-declaration)

### err-inherited-name

> '{name}' would hide an inherited member

A declared field, function or method shares an inherited name. Only a matching
virtual override may do so.

**Notes** [note-declaration](#note-declaration)

### err-base-entry

> base initialization of '{type}' must be the first unnamed entry

A base entry is late, repeated, or written for a structure without a base. To
supply base arguments, write the base expression first in an ordinary init.

**Notes** [note-declaration](#note-declaration)

### err-base-conversion

> converting '{derived}' to a '{base}' value requires an explicit cast

There is no implicit slicing of a whole value. A method taking an owned base
receiver also needs `as<Base>(derived)` when that conversion is permitted.

**Notes** [note-required-type](#note-required-type)

### err-invalid-slice

> cannot form a '{base}' value from '{source}' because {reason}

A slice requests an abstract destination, a non-relocatable source, a fixed
Advanced source, or a type outside the ancestry. Consider borrowing a base
pointer.

**Notes** [note-declaration](#note-declaration)

### err-virtual-member

> '{method}' cannot be declared {attribute} here

A new virtual or abstract method needs a virtual hierarchy and a base that
permits derivation. It must borrow its receiver. A static function, `init` or
`copy` cannot be virtual.

**Notes** [note-declaration](#note-declaration)

### err-override

> '{method}' does not match an inherited virtual method

Check the name, receiver, parameter types and result. An override requires an
exact match, including the result. Do not change the return type covariantly.

**Notes** [note-declaration](#note-declaration)

### err-missing-override

> overriding '{method}' requires 'override'

A derived definition replaces an inherited virtual entry without the
attribute. Declare the override in the structure body.

**Notes** [note-declaration](#note-declaration)

### err-virtual-drop

> invalid virtual destruction declaration on '{type}'

A `drop` cannot be abstract or an override. Only an eligible virtual base can
first declare virtual destruction. An inherited virtual drop needs no repeated
marker.

**Notes** [note-declaration](#note-declaration)

### err-abstract-body

> abstract method '{name}' cannot have a body

An `[abstract]` declaration is complete at its semicolon. Give the
implementation in a derived override.

**Notes** [note-declaration](#note-declaration)

### err-abstract-leaf

> leaf '{type}' does not implement '{method}'

An abstract method remains unresolved in a leaf. Override it or make the
structure an eligible base.

**Notes** [note-declaration](#note-declaration)

### err-abstract-value

> '{type}' is abstract and cannot supply a whole value here

An abstract object is used in storage, a function definition with a
body or a call. Use a pointer when passing an object of a derived
type. A function type or declaration can name an abstract type by value.
Construction and fieldwise copying of a base part remain available.

**Notes** [note-declaration](#note-declaration)

### err-abstract-call

> '{method}' has no implementation in '{type}'

A qualified direct call, a plain callback, or a direct call from the abstract
structure's own init or drop requests a missing implementation. A virtual slot
may still name the method. If indirect dispatch reaches the abstract slot
during `init` or `drop`, the result is a
[fatal runtime error](huc0-specification.md#65-destruction-order).

**Notes** [note-declaration](#note-declaration)

### err-qualified-method

> '{qualifier}' cannot qualify this member access

Use `obj.Base::run()` only for a method call through the object's type or one
of its bases. `obj.Base::field` and a bound method without a call are invalid.

### err-virtual-table-limit

> virtual table entry for '{method}' exceeds the slot encoding limit

At the structure definition check that the byte offset of every entry plus one
is below `2^31`. Identify the first entry that exceeds it.

**Notes** [note-declaration](#note-declaration)

## C integration

Check [C declarations](c-integration.md#3-c-names-in-huc) at their point of
use and apply the target
[calling rules](c-integration.md#6-ownership-and-values-at-the-boundary).
Preserve Clang's message when Clang diagnoses the C itself.

### err-c-block

> invalid C block because {reason}

A C block belongs at module scope, with no `pub`. Balance raw braces across
all preprocessor branches. Finish each declaration, conditional and macro call
within one block.

### err-c-module-import

> '{directive}' cannot load a module here

A directive in a C block uses `#import` or a Clang module import. A header may
use `#import` but cannot load a Clang module. Include headers or use a source
import.

### err-c-macro-conflict

> conflicting definitions of C macro '{name}'

A local redefinition differs from an imported macro without an intervening
`#undef`, or the code uses a macro with conflicting imported definitions.
Report both definitions.

**Notes** [note-import](#note-import), [note-declaration](#note-declaration)

### err-c-name

> unknown C entity '{name}'

No earlier C block or visible import provides the entity here. For `c::EOF`
when only a macro exists, publish an enumeration constant inside the C block.
A field spelled using a macro also needs its real path.

See [publishing a C macro](c-integration.md#52-macros) for the full example
and the associated note.

**Notes** [note-c-macro](#note-c-macro), [note-declaration](#note-declaration)

### err-c-incomplete

> C type '{type}' is incomplete at this use

A layout, field access, or by-value operation precedes the C definition. A
later block cannot complete the earlier use. Move the operation below the
definition or pass a pointer.

**Notes** [note-declaration](#note-declaration)

### err-c-conflict

> incompatible C declarations of '{name}' in module '{module}'

A declaration or import introduces a second meaning. Compare link names, type
compatibility, complete layouts and distinct static definitions. At import,
diagnose even an unused conflicting declaration.

**Notes** [note-declaration](#note-declaration), [note-import](#note-import)

### err-c-tag

> C tag spelling '{name}' conflicts with an ordinary C name

HUC code uses a mapped tag such as `c::struct_stat` whose spelling also names
an ordinary C entity. Give the intended type an unambiguous typedef.

**Notes** [note-declaration](#note-declaration)

### err-c-static-owner

> C entity '{name}' is private to the C unit of '{module}'

HUC code tries to name a static function or global supplied only by an import.
Put a public wrapper in the owning module.

**Notes** [note-declaration](#note-declaration), [note-import](#note-import)

### err-c-static-definition

> used static C function '{name}' has no definition in its unit

A call would leave an unresolved internal function, including when C alone
uses it. Supply the definition in that unit.

**Notes** [note-declaration](#note-declaration)

### err-c-type

> cannot represent C type '{type}' for {operation}

Report an unsupported foreign construct at use, such as an atomic type,
volatile bit-field, or pointer to under-aligned storage. A large unused header
alone need not fail. A defined C record with size zero can be named
through a pointer, but using its layout gives this error. A missing
definition gives [err-c-incomplete](#err-c-incomplete).

**Notes** [note-declaration](#note-declaration)

### err-c-volatile

> '{operation}' requires a pointer to a supported scalar type

A volatile intrinsic needs a scalar pointee and a valid value and permission
for a store. For example, a record pointer cannot be passed as a scalar to
`volatile_load`.

### err-c-variadic

> C variadic argument {index} cannot have type '{type}'

Only eligible Basic scalars and pointers may cross the variadic part. Pass an
owner's scalar field or appropriate pointer instead of the owner. A native
closed enum is not eligible. Pass `as<R>(e)`, its representation.

### err-c-returns-twice

> cannot call '{name}' from HUC because it may return twice

A direct or resolved call would invoke a function like `setjmp`. Keep the
non-local transfer entirely inside C.

**Notes** [note-declaration](#note-declaration)

### err-c-convention

> 'callconv(c)' cannot apply to '{name}'

The declaration is a method, a static member, `main`, or another ineligible
function. Use a free function with an eligible fixed signature.

**Notes** [note-declaration](#note-declaration)

### err-c-signature

> '{type}' cannot cross this C-ABI signature at {position}

A HUC-defined C entry exposes an unsupported result or parameter. Examples
include a native enum or union, a pointer to either or to a HUC
structure, a by-value aggregate, `never`, a virtual slot or a
variadic definition.
Use an enum's representation type. An opaque byte pointer can carry context.

**Notes** [note-declaration](#note-declaration)

### err-c-callback

> '{function}' does not match C callback type '{expected}'

The callback lacks `callconv(c)` or differs in target ABI, parameter types,
result or pointer permissions. An ordinary HUC function does not acquire the C
convention at the call.

**Notes** [note-required-type](#note-required-type),
[note-declaration](#note-declaration)

### err-c-prototype

> C declaration of '{name}' disagrees with the exported definition in {part}

A C prototype and export differ in mapped type, convention, link identity or
ABI details such as extension. Show both declarations.

**Notes** [note-declaration](#note-declaration)

### err-export

> cannot export '{name}' because {reason}

An export lacks `callconv(c)`, uses a C keyword, or conflicts with another
visible definition of that symbol. `pub` and `export` control different kinds
of visibility.

**Notes** [note-declaration](#note-declaration)

## Build messages

These failures belong to the driver or toolchain. Preserve the failing phase,
source location and the original external message. A compiler invariant
failure uses the [internal error path](../compiler-architecture.md) in section
4.3.

### err-input

> cannot read '{path}' because {reason}

A required source, header or recorded input is unavailable. Identify the input
that requested it, for example the importing file.

**Notes** [note-import](#note-import)

### err-output

> cannot write '{path}' because {reason}

A requested output cannot be created or completed. Report the failed path and
the system error.

### err-unsupported

> '{feature}' is unavailable for {configuration}

A feature lies outside the implemented subset or target, such as an indirect
call on a target without one. Report that limit explicitly.

**Notes** [note-source](#note-source)

### err-target-layout

> incompatible target layout for '{item}' on {target}

The backend cannot represent the required layout, or target triples or layouts
disagree across components. Report the conflicting facts rather than accepting
an approximate layout.

### err-floating-mode

> {target} cannot implement the requested floating-point mode '{mode}'

For example, a target lacking gradual underflow cannot silently flush
subnormals in strict mode.

### err-c-input-changed

> C input '{input}' changed since staging

A dependency digest, resolved path, file test or recorded configuration
changed. Recreate the source and input record together. Changing between
optimization level zero and a higher level is visible to C.

### err-c-frontend

> C frontend failed while processing '{unit}'

An embedded C frontend error or failure interrupted processing. Preserve the
original diagnostic, source line and C unit. Keep the cause of a tool failure
distinct from a source error.

### err-code-generation

> code generation failed for '{item}' on {target}

For example, an assembly operand may be rejected only during lowering.
Preserve its backend text and map the range back to the original C unit or
source.

**Notes** [note-source](#note-source)

### err-link

> linking '{output}' failed

The linker reports a missing definition, duplicate symbol or another toolchain
failure. Include its text. Point to the matching HUC declaration when
available.

**Notes** [note-declaration](#note-declaration)

## Related locations

Use notes to show the evidence for a primary message. Suppressing the primary
also suppresses its notes. Show the shortest useful chain.

### note-case

> this case covers {value}

Point to the first occurrence of the value in
[err-duplicate-case](#err-duplicate-case), even if both values
appear in one list.

### note-declaration

> '{name}' was declared here

Point to the declaration that fixes the type, permission, or lifetime. For a
duplicate, show the first declaration.

### note-candidate

> candidate '{signature}' {reason}

Show the competing overloads or explain why a near match failed. A rejected
candidate in a successful call needs no message.

### note-required-type

> '{type}' is required here

Point to the parameter, field, result, or destination that supplies the
expected type.

### note-import

> '{module}' was imported here

Show the import edge that brought a declaration into scope or closes a cycle.

### note-guard

> '{operator}' can skip this operand

Underline the enclosing operator and the operand that contains the marker. Use
the nearest disallowing operator in the full expression.

### note-moved

> '{place}' was moved here

Point to the transfer that ended the source, including an argument or an owned
receiver.

### note-ended

> the lifetime of '{place}' ended here

Point to the earlier destruction, handover, or storage release. A change to an
active flag alone ends no lifetime.

### note-cleanup

> '{place}' is scheduled for cleanup here

Point to the assignment, explicit destruction, or exit that would destroy the
slot. Name an implicit cleanup when there is no written call.

### note-branch

> '{place}' may be inactive on this path

Highlight the branch or loop edge that brings an inactive state to the use.

### note-call

> '{caller}' calls '{callee}' here

Show a direct call on the path to a later global. A recursive path needs each
edge in the explanation only once.

### note-storage

> '{slot}' provides {bytes} bytes with alignment {alignment}

Show the declaration and the target layout used for the bounds or alignment
calculation.

### note-capacity

> {required} bytes are required but only {remaining} remain

Attach when the object exceeds the remaining space. Include zero remaining
bytes at the end pointer.

### note-alignment

> offset {offset} cannot provide the required alignment of {alignment} bytes

Attach only when the known base alignment and offset prove misalignment.

### note-return

> storage for '{place}' expires when this call returns

Identify the local, by-value parameter, or temporary containing the returned
address.

### note-result

> the call reserves '{place}' for its result

Show the receiving slot when a call gets an independent pointer to that slot.

### note-source

> the original operation is here

Connect a reported use to the source expression that produced it, for example
a saved pointer or an earlier cast.

### note-c-macro

> '{name}' is a C macro. Publish it as a C entity or use a helper

Show the C macro definition when lookup found no real entity with that name. A
same-named C function remains callable.

### note-member-unavailable

> '{type}' has no usable '{member}' because {reason}

Explain the first missing condition, such as a field without a default
initializer or a base that cannot be copied. Name that part and its type.

### note-active-flag

> this sets the cleanup flag for '{place}' without building a value

Pair with the later destruction or access when an explicit `.[active] = true;`
makes the root appear live but the slot remains empty. The statement alone is
valid.
