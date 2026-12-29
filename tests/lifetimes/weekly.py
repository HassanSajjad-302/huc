"""Check valid repairs across indices, union choices and wide control flow."""
import itertools
import random

from arrays import array, fill
from cases import Case

ITEM = """module test;
struct [nocopy] Item {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
}
"""


def rotated(width, offset, levels):
    # The interpreter knows this is a permutation. Each index is deliberately
    # read through one or more immutable local pointers in the loop.
    initial = ', '.join('Item(0)' for _ in range(width))
    reads = ['        let k0: usize = (i + %dusize) %% %dusize;' % (offset, width)]
    for level in range(1, levels + 1):
        reads.append(f'        let k{level}: usize{"*" * level} = &k{level-1};')
    index = '*' * levels + f'k{levels}'
    source = ITEM + f"""fn [noinline] rotate(p: mut Item[{width}]*) -> void {{
    drop_at(p);
    for (let mut i: usize = 0; i < {width}; i += 1) {{
{chr(10).join(reads)}
        init_at(&(*p)[{index}], Item(as<i32>(i) + 1));
    }}
}}
fn main() -> i32 {{
    let mut a: Item[{width}] = [{initial}];
    rotate(&a);
    for (let mut i: usize = 0; i < {width}; i += 1) {{
        if (a[(i + {offset}usize) % {width}usize].n != as<i32>(i) + 1) {{ return 1; }}
    }}
    return 0;
}}
"""
    return Case(f'rotate/{width}-{levels}', source, native=(0, 2))


def union_choice(width, swap):
    # The same byte address does not settle which union member was selected.
    left, right = ('b', 'a') if swap else ('a', 'b')
    source = ITEM + f"""union Pair {{ let mut a: Item; let mut b: Item; }}
fn [noinline] read(first: bool, n: i32) -> i32 {{
    let mut pair: Pair;
    let q: mut Item* = first ? &pair.{left} : &pair.{right};
    init_at(q, Item(n));
    return first ? pair.{left}.n : pair.{right}.n;
}}
fn main() -> i32 {{
    for (let mut i: i32 = 0; i < {width}; i += 1) {{
        if (read(i % 2 == 0, i) != i) {{ return 1; }}
    }}
    return 0;
}}
"""
    return Case(f'union/arms-{int(swap)}', source, native=(0, 2))


def generated_branches(n):
    # Different arms build different positions. Only the maximum number of
    # completed slots is relevant. The final drop must fail for a short array.
    statements = [f'if (i == {k}usize) {{ {fill(2*k)} }} else {{ {fill(2*k+1)} }}'
                  for k in range(n)]
    yield array(f'wide/partial-{n}', 2*n, '\n'.join(statements), True)
    yield array(f'wide/full-{n}', 2*n, '\n'.join(statements + [fill(k) for k in range(2*n)]), False)


def bulk(n, fail):
    # A diagnostic after a large amount of independent work must survive.
    lines = [f'    init_at(p + {k}usize, Item({k}));' for k in range(n)]
    lines.append('    if (early) { return; }')
    lines.extend(f'    drop_at(p + {k}usize);' for k in range(n))
    if fail:
        lines.append('    drop_at(p);')
    source = ITEM + 'fn f(p: mut Item*, early: bool) -> void {\n' + '\n'.join(lines) + '\n}\n'
    use = len(source.splitlines()) - 1 if fail else 0
    return Case(f'bulk/{n}-{int(fail)}', source, use, cause=use - n if fail else 0)


def nested():
    # At each level the two children can be followed by zero, one or two
    # extra integers. This varies the strides without changing field identity.
    for depth in range(1, 5):
        for padding in itertools.product(range(3), repeat=depth):
            source = ITEM + 'struct Row { let mut a: Item; let mut b: Item; let mut n: i32; }\n'
            inner = 'Row'
            for i, count in enumerate(padding):
                extra = f' let mut pad: i32[{count}];' if count else ''
                source += f'struct T{i} {{ let mut rows: {inner}[2];{extra} }}\n'
                inner = f'T{i}'
            args = ', '.join(f'i{k}: usize' for k in range(depth))
            source += f'fn f(all: mut {inner}[2]*, j: usize, {args}) -> i32 {{\n'
            first = '(*all)[0]' + '.rows[0]' * depth
            other = '(*all)[j]' + ''.join(f'.rows[i{k}]' for k in range(depth))
            source += f'    drop_at(&{first}.a);\n'
            name = 'nested/' + ''.join(str(n) for n in padding)
            use = f'    return {first}.a.n;\n}}\n'
            missing = source + f'    {other}.n = 2;\n' + use
            line = len(missing.splitlines()) - 1
            yield Case(name + '-other-field', missing, line, cause=line - 2)
            repaired = source + f'    init_at(&{other}.a, Item(2));\n' + use
            yield Case(name + '-possible-repair', repaired)


def generate(seed):
    yield from nested()
    for width in (2, 3, 5, 16):
        offset = random.Random(f'rotate {seed} {width}').randrange(width)
        for levels in (1, 2, 3):
            yield rotated(width, offset, levels)
    for swap in (False, True):
        yield union_choice(127, swap)
    for n in (32, 128, 512):
        yield from generated_branches(n)
        yield bulk(n, False)
        yield bulk(n, True)
    yield array('wide/sparse', 1048576, fill('i % 1048576'), True)
