"""Check whole-array repairs by enumerating sets of completed element indices."""
import itertools
import random

from cases import Case

ITEM = """module test;
struct Item { let mut n:i32; fn [fieldwise] init(&mut self,n:i32); fn drop(&mut self)->void {} }
"""


def fill(index):
    return f'init_at(&(*p)[{index}], Item(1));'


def array(name, n, body, incomplete, uncertain=False):
    source = ITEM + f"""fn f(p:mut Item[{n}]*,i:usize,j:usize,b:bool,c:bool)->void {{
    drop_at(p);
{body}
    drop_at(p);
}}
"""
    line = len(source.splitlines()) - 1 if incomplete else 0
    return Case(name, source, line, cause=4 if incomplete else 0,
                model='possible' if uncertain else None)


def grid():
    # All sets of stores in the two arms and the common suffix.
    for n in (2, 3):
        def writes(mask):
            return ' '.join(fill(i) for i in range(n) if mask & (1 << i))

        for a, b, tail in itertools.product(range(1 << n), repeat=3):
            text = f'if (b) {{ {writes(a)} }} else {{ {writes(b)} }}\n{writes(tail)}'
            incomplete = all((mask | tail) != (1 << n) - 1 for mask in (a, b))
            yield array(f'grid/{n}-{a}-{b}-{tail}', n, text, incomplete)


def indices(n):
    return [('0', lambda i, j: 0), (f'i % {n}', lambda i, j: i),
            (f'j % {n}', lambda i, j: j), (f'(i % {n} + 1) % {n}', lambda i, j: (i + 1) % n),
            (str(n - 1), lambda i, j: n - 1)]


def dynamic():
    for n in (2, 3, 4, 6):
        slots = indices(n)
        for a, b, t in itertools.product(range(len(slots)), repeat=3):
            left, right, last = (fill(slots[k][0]) for k in (a, b, t))
            for mode in ('branch', 'linear'):
                text = (f'if (b) {{ {left} }} else {{ {right} }}'
                        if mode == 'branch' else left + right)
                sequences = [(a, t), (b, t)] if mode == 'branch' else [(a, b, t)]
                possible = any(len({slots[k][1](i, j) for k in seq}) == n
                               for i, j, seq in itertools.product(range(n), range(n), sequences))
                yield array(f'{mode}/{n}-{a}-{b}-{t}', n, text + '\n' + last, not possible)


def branches():
    for n in (1, 2, 3, 4, 5, 6, 8, 12, 20, 32):
        for dynamic_index in (False, True):
            def write(pos, width):
                return fill(f'(i % {width} + {pos}) % {width}' if dynamic_index else pos)

            def choose(k, a, b):
                return f'if ((j & {1 << k}usize) != 0) {{ {a} }} else {{ {b} }}'

            choices = '\n'.join(choose(k, write(2*k, 2*n), write(2*k+1, 2*n)) for k in range(n))
            tag = f'{n}-' + ('variable' if dynamic_index else 'fixed')
            yield array('half/' + tag, 2*n, choices, True)
            all_slots = '\n'.join(fill(k) for k in range(2*n))
            yield array('all/' + tag, 2*n, choices + '\n' + all_slots, False)
            if n == 1:  # Both arms already write the only element.
                continue
            # Exactly one choice of indices suffices. Removing the last store
            # makes every possible construction incomplete.
            lines = [choose(k, write(k, n), write(0, n)) for k in range(n)]
            yield array('one-path/' + tag, n, '\n'.join(lines), False)
            yield array('short/' + tag, n, '\n'.join(lines[:-1]), True)


def varied(seed, count, selected=None):
    for number in range(count):
        name = f'varied/{number}'
        if selected and name != selected:
            continue
        rng = random.Random(f'array {seed} {number}')
        n = rng.choice((2, 3, 4, 5, 6, 7, 9))
        options = [(str(x), lambda i, j, x=x: x) for x in range(n)]
        for variable in ('i', 'j'):
            for offset in range(3):
                expr = f'({variable} % {n} + {offset}) % {n}'
                options.append((expr, lambda i, j, s=variable, k=offset:
                                ((i if s == 'i' else j) + k) % n))
            options.append((f'{variable} % {n}', lambda i, j, s=variable: i if s == 'i' else j))

        def group():
            return [rng.choice(options) for _ in range(rng.randrange(5))]

        def statements(parts):
            return ' '.join(fill(text) for text, _ in parts)

        choices = []
        lines = []
        for cond in ('b', 'c'):
            if rng.random() < .8:
                left, right = group(), group()
                choices.append((left, right))
                lines.append(f'if ({cond}) {{ {statements(left)} }} else {{ {statements(right)} }}')
        if not choices or rng.random() < .65:
            tail = group()
            choices.append((tail,))
            lines.append(statements(tail))
        paths = [sum(parts, []) for parts in itertools.product(*choices)]
        complete = any(len({fn(i, j) for _, fn in path}) == n
                       for i, j, path in itertools.product(range(n), range(n), paths))
        # Arithmetic collisions may go beyond the language's required facts.
        # Too few distinct constructions is an independent, mandatory check.
        enough = any(len({expr for expr, _ in path}) >= n for path in paths)
        yield array(name, n, '\n'.join(lines), not complete, not complete and enough)
