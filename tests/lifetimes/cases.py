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
    yield from storage()
    yield from residues()
    for folder, levels in [('accept', ()), ('programs', (0, 2))]:
        for path in sorted((ROOT / folder).glob('*.huc0')):
            yield Case(f'{folder}/{path.stem}', path.read_text(), native=levels)


def storage():
    """The boundary and the use occupy separate lines in every generated function."""
    prelude = '''module test;
struct Item {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
    fn get(&self) -> i32 { return self.n; }
    fn drop(&mut self) -> void {}
}
struct View { let p: i32*; fn [fieldwise] init(&mut self, p: i32*); }
struct Holder { let mut p: Item*; fn [fieldwise] init(&mut self, p: Item*); }
fn make() -> Item { return Item(3); }
fn other() -> void {}
fn change(q: mut (mut i32*)*) -> void { *q = null; }
fn f(c: bool) -> i32 {
'''
    def case(name, setup, access, reject=True):
        source = prelude + setup + '\n' + access + '\n}\n'
        end = prelude.count('\n') + setup.count('\n') + 1 if reject else 0
        return Case('storage/' + name, source, end + 1 if reject else 0, cause=end)

    pointer = 'let mut p: mut i32* = null;\n'
    block = '{ let mut x: i32 = 3; p = &x; }'
    for name, access in {
        'read': 'return *p;', 'write': '*p = 5; return 0;', 'update': '*p += 5; return 0;',
        'init': 'init_at(p, 5); return 0;', 'load': 'return volatile_load(p);',
        'store': 'volatile_store(p, 5); return 0;', 'copy': 'let q: i32* = p; return *q;',
        'after-call': 'other(); return *p;',
    }.items():
        for binding, decl in [('mutable', pointer), ('fixed', 'let [noinit] p: mut i32*;\n')]:
            yield case(binding + '-' + name, decl + block, access)

    item = 'let mut p: mut Item* = null;\n{ let mut item: Item = Item(3); p = &item; }'
    for name, access in {
        'method': 'return p->get();', 'field': 'p->n = 5; return 0;',
        'destroy': 'drop_at(p); return 0;',
        'construct': 'init_at(p, Item(7)); return 0;',
    }.items():
        yield case(name, item, access)

    for name, setup in {
        'temporary': 'let p: i32* = &make().n;', 'old': 'let p: i32* = &(old make()).n;',
        'both-arms': pointer + '{ let mut x: i32 = 3; if(c){p=&x;}else{p=&x;} }',
        'indirect': pointer + 'let q: mut (mut i32*)* = &p;\n{ let mut x: i32 = 3; *q = &x; }',
    }.items():
        yield case(name, setup, 'return *p;')
    yield case('view', 'let v: View = View(&make().n);', 'return *v.p;')
    yield case('holder', 'let mut h: Holder = Holder(null);\n{ let x: Item = Item(3); h.p = &x; }',
               'return h.p->get();')
    yield case('copy-holder', 'let mut h: Holder = Holder(null);\n'
               '{ let x: Item = Item(3); let g: Holder = Holder(&x); h = g; }', 'return h.p->get();')
    yield case('elements', 'let a: i32*[2] = [&make().n, null];', 'return *a[0];')
    yield case('element-store', 'let mut a: i32*[2] = [null,null];\n{ let x:i32=3; a[0]=&x; }',
               'return *a[0];')
    yield case('array', pointer + '{ let mut a:i32[3]=[1,2,3]; p=&a[0]; }', 'return p[2];')
    yield case('walk', pointer + '{ let mut a:i32[3]=[1,2,3]; p=&a[0]; p+=1; }', 'return *p;')
    for name, use in {
        'address': 'return &*p == p ? 1 : 0;', 'reassigned': 'change(&p); return *p;',
        'basic-drop': 'drop_at(p); return 0;', 'unreachable': 'if(false){return *p;} return 0;',
        'compare': 'let q:i32* = p; let mut y:i32=4; p=&y; return q==null ? 0 : *p;',
    }.items():
        yield case(name, pointer + block, use, reject=False)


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
