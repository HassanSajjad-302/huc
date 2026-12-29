"""Read the table of fixed functions and keep source locations stable."""
from dataclasses import dataclass
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parent
EMPTY = 'err-empty-slot'


@dataclass
class Case:
    name: str
    source: str
    line: int = 0
    code: str = EMPTY
    cause: int = 0
    model: object = None
    native: tuple = ()


def marked(source, suffix):
    found = [n for n, s in enumerate(source.splitlines(), 1)
             if s.rstrip().endswith((suffix, '// error cause'))]
    if len(found) > 1:
        raise ValueError(f'multiple {suffix} markers')
    return found[0] if found else 0


def fixed():
    for path in sorted((ROOT / 'cases').glob('*.txt')):
        head, *entries = re.split(r'^--- ', path.read_text(), flags=re.M)
        if not entries or head.count('BODY') != 1:
            raise ValueError(f'invalid case template in {path.name}')
        before, after = head.split('\n', 1)[1].strip('\n').split('BODY')
        pad = before[before.rindex('\n') + 1:]
        for entry in entries:
            title, text = entry.split('\n', 1)
            kind, name, *wanted = title.split()
            if (kind not in ('accept', 'reject', 'cleanup') or len(wanted) > 1 or
                    (wanted and kind == 'accept')):
                raise ValueError(f'bad case declaration in {path.name} ({title})')
            body = '\n'.join(pad + line for line in text.rstrip('\n').split('\n')).lstrip(' ')
            source = f'module test;\n{before}{body}{after}\n'
            error = marked(source, '// error')
            cause = marked(source, '// cause')
            if (kind == 'reject') != bool(error):
                raise ValueError(f'expected // error only on explicit rejections in {title}')
            if kind == 'cleanup':
                # The return or closing brace immediately follows the substituted body.
                error = before.count('\n') + body.count('\n') + 3
            if kind == 'accept' and (error or cause):
                raise ValueError(f'unexpected diagnostic marker in {title}')
            code = wanted[0] if wanted else EMPTY
            if error and code == EMPTY and not cause:
                raise ValueError(f'missing // cause in {title}')
            yield Case(f'{path.stem}/{name}', source, error, code, cause)
    yield from residues()
    for folder, levels in [('accept', ()), ('programs', (0, 2))]:
        for path in sorted((ROOT / folder).glob('*.huc0')):
            yield Case(f'{folder}/{path.stem}', path.read_text(), native=levels)


def containers():
    head = (ROOT / 'container.huc0.in').read_text()
    for path in sorted((ROOT / 'containers').glob('*.txt')):
        for item in ('Item', 'Counted'):
            source = head + path.read_text().replace('ITEM', item)
            yield Case(f'containers/{path.stem}-{item}', source, native=(1,))


def residues():
    # An odd coefficient is invertible at the target width, so some i
    # makes the index zero. With an even coefficient the index stays odd
    # before the final sum and no small repetition below can reach zero.
    for width in (2, 3, 4, 5, 7, 9, 11):
        for repeat in (1, 2, 3):
            source = f'''module test;
struct [nocopy] Item {{ let mut n:i32; fn [fieldwise] init(&mut self,n:i32); }}
fn f(p: mut Item*, i: usize) -> i32 {{
    let k: usize = {' + '.join(['i'] * width)} + 1;
    let m: usize = {' + '.join(['k'] * repeat)};
    drop_at(p);
    init_at(&p[m], Item(1));
    return p->n;
}}
'''
            rejected = width % 2 == 0
            yield Case(f'residue/{width}-{repeat}', source, 8 if rejected else 0,
                       cause=6 if rejected else 0)
