# HUC Default Formatting

Status: default style for HUC 0.1; a formatter is not implemented yet

This guide gives HUC one familiar layout across projects. It is not an extra
set of compiler rules. Different indentation, line wrapping, or operator
spacing remains valid when it preserves the tokens and their meaning.
Projects may enforce this style with a future formatter without making it a
requirement for compiling HUC.

The [language specification](huc0/huc0-specification.md) and the grammars
([HUC0](huc0/huc0.ebnf) and [HUC1](huc1/huc1.ebnf)) define required punctuation.
In particular, declarations
use `name: Type`, control-flow bodies require braces, and statements retain
their semicolons. Digit separators and trailing commas are optional syntax.

## Indentation and blocks

Use four spaces per indentation level, not tabs. Aim for at most 100 columns;
do not change string contents or split an indivisible token to fit that width.
Remove trailing whitespace and end each file with a newline.

Put an opening brace on the same line as the completed header. Put a closing
brace on its own line, except for an empty block or a following `else`:

```huc
if (ready) {
    run();
} else if (waiting) {
    wait();
} else {
    stop();
}
```

Use a blank line between top-level declarations. Avoid aligning unrelated
declarations into columns; renaming one should not require reformatting all
the others.

## Parentheses and braces in HUC0

Omit redundant parentheses and braces. Keep pairs that the grammar
requires or that preserve meaning. Write `return a + b * c;` and
`return (a + b) * c;` for the two different groupings. Use
`if (ready) { work(); }` even for a single call.

A block can end a guard's lifetime before the next statement.
Keep its braces so that cleanup still runs at that point. The
[HUC0 printer](huc1/huc1-specification.md#grouping-in-printed-huc0)
follows the same rule for generated code.

## Spaces and declarations

- Use one space after a comma and after a declaration colon, none before them.
- Use spaces around binary operators, assignment, and `->` in a return type.
- Keep prefix operators next to their operands, such as `!ready`, `*pointer`,
  and `&value`. Binary `&` still gets surrounding spaces: `left & right`.
- Keep calls tight: `run(value)`, not `run ( value )`.
- Put a space after a control-flow keyword: `if (ready)`.
- Keep type suffixes attached: `Widget*`.
- Put `mut` before the name to allow reassignment. Put `mut` in a pointer type
  to allow writes through it.
- Put one space before and after an attribute list, with no spaces inside
  the brackets: `struct [align(64)] Cat`, `if [unlikely] (err)`. Separate
  attributes with a comma and one space: `[inline, cold]`. Write a generated
  entry without a space after `#`, as in `[#gpu_attrs::kernel<Gpu>()]`.
- Put one space on each side of the colon of a base clause, as before a
  constructor initializer list: `struct Circle : Shape {`.

```huc
let mut widget: Widget = Widget(42);
let observer: Widget* = &widget;

fn inspect(widget: Widget*) -> i32 {
    return widget->value;
}
```

These are presentation choices, not restrictions on operator spacing.
For example, `a+b`, `a + b`, and `a+ b` are all valid binary additions in HUC.

## Unions

Use the structure brace style and one `let mut` member per line.
Put any `align` attribute after `union`. A forward declaration
takes no attributes. See [native unions](huc0/huc0-specification.md#412-native-unions).

## Enums, switches and labels

Write an enum's representation after a spaced colon. Put one enumerator
per line in a multiline declaration. Keep `::` tight and space an offset
like ordinary arithmetic.

```huc
enum Kind : u8 {
    end,
    name = 1,
    number = Kind::name + 1,
    word = Kind::name,
}
```

Write `switch (value)` with the opening brace on the same line.
Indent each arm once and its body once more. A hint goes immediately
after `case` or `else`. Put the opening brace after the last case value.

```huc
switch (kind) {
    case Kind::word, Kind::number {
        read_token();
    }
    case [unlikely] Kind::end {
        goto done;
    }
}
advance();
label done: {}
```

Keep the colon against the label name. A short target may follow on
the same line, as in `label retry: read();`. For a longer target put
`label retry:` on its own line, indented like the statement it names.
The semicolon belongs to `goto done;`. An empty target uses `{}`.

## Loop headers

Keep a short C-style header on one line, with a space after each semicolon
and between update expressions:

```huc
for (let mut index: usize = 0; index < count; index += 1, remaining -= 1) {
    process(index);
}

for1 (let1 mut index: usize = 0; index < 3; index += 1) {
    io::println(index);
}
```

Use `for (;;) { ... }` when all clauses are empty. If a header is too long,
put each clause on its own line and the closing parenthesis with the opening
brace. A long update list can wrap further, following the usual list style:

```huc
for (
    let mut index: usize = 0;
    index < count;
    index += 1,
    remaining -= 1,
) {
    process(index);
}
```

The final comma is optional syntax, not a required part of a `for` loop.
Only the updates form a list; the initializer and condition do not.

## Deferred and generic declarations

Keep angle-bracket binders attached to the family name. A function's value
parameters follow in parentheses. Use `<>` for a deferred definition without
parameters. Fields and working locals use `let`; `let1` is for explicit
compiler storage:

```huc
fn identity<T: auto>(mut value: T) -> T {
    return value;
}

struct Cell<T: auto> {
    let mut value: T;
}

struct BuildOptions<> {
    let tracing: bool;
}

fn build_limit<>() -> usize {
    let limit: usize = 64;
    return limit;
}
```

For a partial specialization, attach the pattern after the binders. The body
follows the completed header; any `if1` belongs inside the body:

```huc
fn identity<T: auto><T*>(value: T*) -> T* {
    return value;
}
```

A full specialization has an empty first list: `fn identity<><i32>(value: i32) -> i32`.
Calls use at most one angle list, and omit it when arguments are deduced or
defaulted: `identity(42)`, `identity<i32>(42)`, and `@build_limit()`.

Keep a [list binder](huc1/huc1-specification.md#variadic-families)
last. Write `fn send<Types: meta::Args>(args: Types) -> void`. Keep
the index next to the name in `Types[i]`, `args[i]` and `$args[i]`.
For a specialization of the empty list write `send<><>`.

Generic variables always have a block. Repeat the family name on the inner
`let`; put attributes, `mut` on the name, the type, and the initializer
there, never on the outer header:

```huc
let counter<Alignment: usize> {
    let [align(Alignment)] mut counter: u64 = 0;
}

let value<T: auto><T*> {
    let mut value: T* = null;
}
```

An empty `<>` still requires the block. There is no direct-declaration or
implicit-name shorthand; these are grammar rules, not formatting preferences.

Attach `@`, `#` and `$` to what follows. Write `@build_limit()`,
`#counter_decl();`, `$item` and `.item`. Keep a name ending adjacent
as in `__all_$item`. Declare builders at module scope with `fn1`.
Omit the result type. A block parameter comes first.

Use one line for a short fragment. Indent a longer one as a block.
Either style works for a module action.

```huc
let1 declaration: meta::Code = meta::local { let result: i32 = 42; };
#meta::local { $declaration }

fn1 when(body: meta::Block, enabled: bool) {
    return meta::local {
        if ($enabled) $body
    };
}

#meta::module { fn answer() -> i32 { return 42; } }
```

Attach a caller block with a colon after the closing parenthesis
and one space before the brace. A semicolon ends the insertion and
leaves any following block separate.

```huc
#loop_forward(widgets, .item, .index): {
    item->draw(index);
}
```

## Lists and trailing commas

Write the explicit receiver first, with no type annotation. Use `self.field`
inside methods, `&self` for its address, and `Type::function()` for static
functions. A method defined in the structure sees the complete structure.
Generated HUC0 always places method and static function bodies in
`impl Type { ... }`. Keep constructor entries with their bodies. For a
foreign specialization, put `specialize canonical.module`
on the preceding line when the combined declaration would be long.

Keep a short list on one line without a trailing comma. When a list wraps,
normally put each item on its own line and include a trailing comma:

```huc
process(first, second);

process(
    first,
    second,
);

fn combine(
    left: i32,
    right: i32,
) -> i32 {
    return left + right;
}
```

Use the same convention for binders, angle arguments, specialization
patterns, and constructor initializer lists. In a multiline constructor
initializer list, put the body brace on the next line after the final comma:

```huc
fn init(&mut self, x: i32, y: i32)
    : x = x,
      y = y,
{
}
```

Lay out a fieldwise init as a declaration: its parameter list, and then a
semicolon. It has no initializer list and no body. When the list wraps, put
the receiver and each parameter on a line of its own, like any other
parameter list:

```huc
fn [fieldwise] init(&mut self, x: i32, y: i32);

fn [fieldwise] init(
    &mut self,
    x: i32,
    y: i32,
    width: i32,
    height: i32,
    near: f32,
    far: f32,
    dirty: bool,
);
```

The compiler accepts either trailing-comma choice on one line or several
lines. An empty list stays `()`, never `(,)`. A parenthesized condition or a
grouped expression is not a list and does not gain a trailing comma.

## Numbers and comments

Use digit separators when they help the reader: `1_000_000`, `0xFFFF_0000`,
or `0b1010_0011`. Plain `1000000` remains fine. There is no compulsory digit
count or grouping size, and a formatter should preserve the author's valid
grouping rather than guess whether digits represent a count, mask, or code.

Prefer `//` comments, with one space after `//`. An inline comment gets one
space after the code. Keep existing non-nesting `/* ... */` comments available.
Formatting must preserve comment boundaries and string/character contents.

This guide does not introduce interpolation, implicit returns, destructuring,
optional semicolons, omitted type annotations, or another declaration order.
