"""Generate small HUC functions and enumerate possible states independently.

Use a bounded interpreter for fields, moves, pointer copies, branches and loops.
Allow repairs after calls and stores to shared storage. Continue after a
missing use so a later diagnostic can also be checked against every path.
"""
from dataclasses import dataclass, field
import itertools
import random

from cases import Case


# The objects and their sizes, counted in items. `x` and `ys` are local variables of the function,
# and `E` is memory that belongs to the caller.
ITEMS_OF = {'E': 12, 'h': 2, 'g': 1, 'xs': 3, 'x': 2, 'ys': 3}
LOCAL_OBJECTS = {'x', 'ys'}
# A pointer that comes from outside can lead to the caller's memory or to a global. After a cast it
# can also lead into the global array.
TARGETS = [('E', 0), ('E', 2), ('E', 4), ('h', 0), ('xs', 0), ('xs', 1)]
INDICES = [0, 1, 2]
POINTERS, NUMBERS = ('p', 'q', 'c', 'gc'), ('i', 'j', 'gi')
ROUNDS, MOST_STATES = 4, 20000

ORDINARY_HEAD = '''struct {item} {{
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
{drop}    fn touch(&self) -> void {{}}
}}
struct Pair {{
    let mut a: Item;
    let mut b: Item;
    fn [fieldwise] init(&mut self, a: Item, b: Item);
    fn touch(&self) -> void {{}}
}}
let [noinit] mut g: Item;
let [noinit] mut h: Pair;
let [noinit] mut xs: Item[3];
let mut gi: usize;
let [noinit] mut gc: mut Pair*;
fn tick() -> void {{}}
fn look(p: mut Item*) -> void {{}}
fn look_pair(p: mut Pair*) -> void {{}}
fn turn(i: mut usize*) -> void {{}}
fn next(c: mut (mut Pair*)*) -> void {{}}
fn f(p: mut Pair*, q: mut Pair*, mut c: mut Pair*, i: usize, mut j: usize, mut x: Pair,
     mut ys: Item[3], b: bool[9], mut n: i32[9], s: i32[9]) -> void {{
    let mut sum: i32 = 0;
    let [noinit] mut room: Item[60];
    let [noinit] mut rooms: Pair[60];
    room.[active] = true;
    rooms.[active] = true;
    let bag: mut Item* = &room[0];
    let bags: mut Pair* = &rooms[0];
    let lx: mut Pair* = &x;
    let ly: mut Item* = &ys[0];
    let lw: mut Item[3]* = &ys;
    room.[active] = false;
    rooms.[active] = false;
    ys.[active] = false;
'''


@dataclass(frozen=True)
class Place:
    text: str  # how the function writes it
    kind: str  # Item, Pair or Array
    start: object  # a pointer variable or a fixed address
    index: str = ''  # an index that is added
    step: int = 1  # the number of items that one step of the index covers
    offset: int = 0

    def outside(self):
        return isinstance(self.start, str)

    def names(self):
        return {name for name in (self.start, self.index) if isinstance(name, str) and name}


def places():
    yield Place('g', 'Item', ('g', 0))
    yield Place('h', 'Pair', ('h', 0))
    yield Place('h.a', 'Item', ('h', 0))
    yield Place('h.b', 'Item', ('h', 1))
    for start, text in (('p', 'p'), ('q', 'q'), ('c', 'c'), ('gc', 'gc'), (('x', 0), 'lx')):
        yield Place(f'(*{text})', 'Pair', start)
        yield Place(f'{text}->a', 'Item', start)
        yield Place(f'{text}->b', 'Item', start, offset=1)
    for start in 'pc':
        yield Place(f'{start}[1].a', 'Item', start, offset=2)
    for index in 'ij':
        yield Place(f'p[{index}].a', 'Item', 'p', index, 2)
    for start, text in ((('xs', 0), 'xs'), (('ys', 0), 'ly')):
        yield Place(f'{text}[0]', 'Item', start)
        yield Place(f'{text}[1]', 'Item', start, offset=1)
        for index in NUMBERS:
            yield Place(f'{text}[{index}]', 'Item', start, index)
            yield Place(f'{text}[{index} + 1]', 'Item', start, index, offset=1)
            yield Place(f'{text}[{index} - 1]', 'Item', start, index, offset=-1)
    yield Place('(*lw)', 'Array', ('ys', 0))
    yield Place('xs', 'Array', ('xs', 0))


PLACES = list(places())


@dataclass
class Statement:
    kind: str
    line: int
    place: Place = None
    change: object = None  # for a variable: its name and its new value


@dataclass
class Choice:
    arms: list


@dataclass
class Loop:
    body: list


@dataclass
class Function:
    lines: list = field(default_factory=list)
    body: list = None
    user_code: bool = True  # `Item` has its own `drop`, which is other code
    used: set = field(default_factory=set)

    def text(self, number):
        head = ORDINARY_HEAD.format(item='Item' if self.user_code else '[nocopy] Item',
                           drop='    fn drop(&mut self) -> void {}\n' if self.user_code else '')
        self.first = head.count('\n') + 1
        return (f'module exact_{number};\n' + head + '\n'.join(self.lines) +
                '\n}\nfn main() -> i32 { return 0; }\n')


# --- Write a random function.


class Writer:
    def __init__(self, r):
        self.r, self.f = r, Function(user_code=r.random() < .5)
        self.places = r.sample(PLACES, r.randrange(2, 5))
        if r.random() < .6:  # Often add the other parts of the same object.
            start = self.places[0].start
            self.places += [p for p in PLACES if p.start == start and p.kind != 'Array']
        # The generator can choose any of these names. The model only
        # needs the ones actually present in the emitted statements.
        self.available = set().union(*(place.names() for place in self.places))
        self.conditions = self.loops = self.moved = self.saved = 0
        self.flag = r.random() < .3
        self.f.used |= {'x?'}

    def emit(self, text, depth):
        self.f.lines.append('    ' * depth + text)
        return len(self.f.lines)

    def function(self):
        if not self.flag:
            self.emit('x.[active] = false;', 1)
        self.f.body = [] if self.flag else [Statement('set', 1, change=('x?', lambda v: False))]
        if self.r.random() < .25:  # End a whole array, and then build it piece by piece.
            whole = self.r.choice([p for p in PLACES if p.kind == 'Array'])
            parts = [p for p in PLACES if p.start == whole.start and p.kind == 'Item']
            self.places = self.r.sample(parts, 4)
            for place in self.places:
                self.available |= place.names()
            line = self.emit(f'drop_at(&{whole.text});', 1)
            self.f.body.append(Statement('drop', line, whole))
            if self.r.random() < .5:  # With an index that goes up in a loop.
                self.places = [p for p in PLACES if p.start == whole.start and p.index == 'j']
                self.available.add('j')
                self.f.used.add('j')
                self.loops += 1
                self.emit('while (n[0] > 0) {', 1)
                self.emit('n[0] -= 1;', 2)
                body = self.block(2, 1, True)
                line = self.emit('j += 1;', 2)
                body.append(Statement('set', line, change=('j', lambda v: v['j'] + 1)))
                self.emit('}', 1)
                self.f.body.append(Loop(body))
        self.f.body += self.block(1, 2, False)
        self.f.body.append(Statement('leave', len(self.f.lines) + 1))
        return self.f

    def block(self, depth, nesting, loop):
        r, out = self.r, []
        for _ in range(r.randrange(1, 5)):
            k = r.random()
            if nesting and k < .20 and self.conditions < 9:
                out.append(self.choice(depth, nesting, loop))
            elif nesting and k < .28 and self.loops < 9:
                self.loops += 1
                name = f'n[{self.loops - 1}]'
                self.emit(f'while ({name} > 0) {{', depth)
                self.emit(f'{name} -= 1;', depth + 1)
                out.append(Loop(self.block(depth + 1, nesting - 1, True)))
                self.emit('}', depth)
            elif k < .31 and self.conditions < 9 and depth > 1:
                how = r.choice(['return', 'break', 'continue'] if loop else ['return'])
                self.conditions += 1
                line = self.emit(f'if (b[{self.conditions - 1}]) {{ {how}; }}', depth)
                out.append(Choice([[Statement('leave' if how == 'return' else how, line)], []]))
            else:
                out.append(self.statement(depth))
        return out

    def choice(self, depth, nesting, loop):
        self.conditions += 1
        number = self.conditions - 1
        arms = []
        if self.r.random() < .15:
            self.emit(f'switch (s[{number}]) {{', depth)
            for head in ('case 0 {', 'case 1, 2 {', 'else {'):
                self.emit(head, depth)
                arms.append(self.block(depth + 1, nesting - 1, loop))
                self.emit('}', depth)
        else:
            self.emit(f'if (b[{number}]) {{', depth)
            arms.append(self.block(depth + 1, nesting - 1, loop))
            if self.r.random() < .6:
                self.emit('} else {', depth)
                arms.append(self.block(depth + 1, nesting - 1, loop))
            else:
                arms.append([])
        self.emit('}', depth)
        return Choice(arms)

    def statement(self, depth):
        r = self.r
        changing = sorted(self.available & {'c', 'gc', 'j', 'gi'})
        if changing and r.random() < .16:
            return self.variable(r.choice(changing), depth)
        if r.random() < .04:
            on = r.random() < .3
            line = self.emit(f'x.[active] = {"true" if on else "false"};', depth)
            return Statement('set', line, change=('x?', lambda v: on))
        place = r.choice(self.places)
        if r.random() < .05 and place.kind == 'Item' and depth == 1:
            return self.save(place, depth)
        if r.random() < .05:
            return Statement('call', self.emit('tick();', depth))
        self.f.used |= place.names()
        kinds = {'move': 30, 'take': 4, 'drop': 16, 'fill': 18, 'assign': 10, 'read': 14,
                 'method': 5, 'show': 3}
        if place.kind == 'Array':
            kinds = {'drop': 1, 'fill': 1}
        if place.kind == 'Pair':
            del kinds['read']
        kind = r.choices(list(kinds), kinds.values())[0]
        value = {'Item': 'Item(1)', 'Pair': 'Pair(Item(1), Item(2))',
                 'Array': '[Item(1), Item(2), Item(3)]'}[place.kind]
        self.moved += kind == 'move'
        bag = 'bag' if place.kind == 'Item' else 'bags'
        look = 'look' if place.kind == 'Item' else 'look_pair'
        text = {
            'move': f'init_at(&{bag}[{self.moved}], {place.text});',
            'take': f'{{ let t: {place.kind} = {place.text}; }}',
            'drop': f'drop_at(&{place.text});',
            'fill': f'init_at(&{place.text}, {value});',
            'assign': f'{place.text} = {value};',
            'read': f'sum += {place.text}.n;',
            'method': f'{place.text}.touch();',
            'show': f'{look}(&{place.text});',
        }[kind]
        return Statement(kind, self.emit(text, depth), place)

    def save(self, place, depth):
        """A saved pointer keeps its address when an index or a pointer changes later."""
        self.f.used |= place.names()
        self.saved += 1
        name = f'r{self.saved}'
        line = self.emit(f'let {name}: mut Item* = &{place.text};', depth)
        self.places += [Place(f'(*{name})', 'Item', name if place.outside() else place.start,
                              offset=0 if place.outside() else place.offset)]
        if place.outside() or place.index:
            self.places[-1] = Place(f'(*{name})', 'Item', name)
        self.f.used.add(name)
        return Statement('save', line, place, (name, None))

    def variable(self, name, depth):
        self.f.used.add(name)
        r = self.r
        forms = {
            'j': [('j += 1;', lambda v: v['j'] + 1), ('j -= 1;', lambda v: v['j'] - 1),
                  ('j = i;', lambda v: v['i']), ('j = 0;', lambda v: 0), ('turn(&j);', None)],
            'gi': [('gi += 1;', lambda v: v['gi'] + 1), ('gi = i;', lambda v: v['i']),
                   ('gi = 1;', lambda v: 1)],
            'c': [('c += 1;', lambda v: move(v['c'], 2)), ('c -= 1;', lambda v: move(v['c'], -2)),
                  ('c = q;', lambda v: v['q']), ('c = p + 1;', lambda v: move(v['p'], 2)),
                  ('c = &h;', lambda v: ('h', 0)), ('c = lx;', lambda v: ('x', 0)),
                  ('next(&c);', None)],
            'gc': [('gc += 1;', lambda v: move(v['gc'], 2)), ('gc = p;', lambda v: v['p']),
                   ('gc = lx;', lambda v: ('x', 0)), ('gc = &h;', lambda v: ('h', 0))],
        }[name]
        text, value = r.choice(forms)
        for other in ('i', 'p', 'q'):
            if f'= {other}' in text:
                self.f.used.add(other)
        line = self.emit(text, depth)
        return Statement('set' if value else 'give', line, change=(name, value))


def move(address, items):
    return address[0], address[1] + items


# --- Run it in every situation.

NEEDS = {'move', 'take', 'drop', 'assign', 'read', 'method'}


class TooLarge(Exception):
    pass


class Model:
    """A state is a triple: the empty slots with the lines that emptied them, the values of the
    variables, and the local variables whose address other code has."""

    def __init__(self, function):
        self.f = function
        self.fine, self.causes, self.steps = {}, {}, 0
        self.used = function.used
        start = {'x?': [True]}
        start.update({name: TARGETS for name in POINTERS if name in self.used})
        start.update({name: INDICES for name in NUMBERS if name in self.used})
        self.attempts = 0
        self.partition(start)

    def partition(self, start):
        # Each transition acts on one state, so splitting initial values
        # preserves the union of outcomes even for a mutable variable.
        # Prefer immutable inputs, which keep the groups separate longer.
        if self.attempts >= 64:
            raise TooLarge
        self.attempts += 1
        self.steps = 0
        self.breaks, self.continues = set(), set()
        states = {(frozenset(), tuple(sorted(zip(start, values), key=str)), frozenset())
                  for values in itertools.product(*start.values())}
        try:
            self.run(self.f.body, states)
            return
        except TooLarge:
            keys = [k for k in ('p', 'q', 'i', 'j', 'c') if len(start.get(k, ())) > 1]
            if not keys:
                raise
        key = keys[0]
        for value in start[key]:
            self.partition({**start, key: [value]})

    def wrong(self):
        return {line for line, fine in self.fine.items() if not fine}

    def run(self, block, states):
        """Return the states after the block. Jumps out of it go to `breaks` and `continues`."""
        for part in block:
            self.steps += len(states)
            if self.steps > 15 * MOST_STATES or len(states) > MOST_STATES:
                raise TooLarge
            if isinstance(part, Choice):
                states = set().union(*(self.run(arm, states) for arm in part.arms))
            elif isinstance(part, Loop):
                states = self.loop(part, states)
            elif part.kind in ('break', 'continue'):
                (self.breaks if part.kind == 'break' else self.continues).update(states)
                return set()
            else:
                states = set().union(*(self.step(part, *state) for state in states))
                if part.kind == 'leave':
                    return set()
        return states

    def loop(self, part, states):
        outer = self.breaks, self.continues
        self.breaks, self.continues = set(), set()
        after, now = set(states), states
        for _ in range(ROUNDS):
            now = self.run(part.body, now) | self.continues
            self.continues = set()
            now -= after
            if not now:
                break
            after |= now
        after |= self.breaks
        self.breaks, self.continues = outer
        return after

    def slots(self, place, values):
        """The slots of a place, or None if it lies outside its object."""
        name, offset = values[place.start] if place.outside() else place.start
        offset += place.offset + (place.step * values[place.index] if place.index else 0)
        size = {'Item': 1, 'Pair': 2, 'Array': 3}[place.kind]
        if offset < 0 or offset + size > ITEMS_OF[name]:
            return None
        slots = {(name, offset + n) for n in range(size)}
        if place.kind == 'Pair':
            slots.add((name, offset, 'whole'))  # Its fields alone do not build a structure.
        return slots

    def step(self, s, absent, values, known):
        values = dict(values)
        place, slots = s.place, set()
        if place:
            slots = self.slots(place, values)
            if slots is None:
                return
        needs = slots if s.kind in NEEDS else set()
        if s.kind == 'leave' and values['x?']:  # automatic cleanup of `x`
            needs = {('x', 0), ('x', 1), ('x', 0, 'whole')}
        if needs:
            missing = {line for slot, line in absent if slot in needs}
            self.fine[s.line] = self.fine.get(s.line, False) or not missing
            self.causes.setdefault(s.line, set()).update(missing)
        absent, known = set(absent), set(known)
        root = next(iter(slots))[0] if slots else None
        ended = {(slot, s.line) for slot in slots}
        kept = {entry for entry in absent if entry[0] not in slots}

        # What the statement does before other code runs.
        if s.kind in ('move', 'take'):
            absent = kept | ended
        elif s.kind == 'fill':
            absent = kept
        elif s.kind in ('method', 'show'):
            known |= {root} & LOCAL_OBJECTS
        elif s.kind == 'save':
            values[s.change[0]] = next(iter(slots))
        elif s.kind == 'set':
            name, value = s.change
            values[name] = value(values)
            if name == 'gc' or name in known:
                self.publish(name, values, known)
        elif s.kind == 'give':
            known.add(s.change[0])
            self.publish(s.change[0], values, known)

        other_code = s.kind in ('call', 'method', 'show', 'give') or (
            self.f.user_code and s.kind in ('take', 'drop', 'assign'))
        store = s.kind in ('fill', 'assign') and place.outside()
        if other_code:
            absent = {entry for entry in absent if entry[0][0] in LOCAL_OBJECTS - known}
        for new in self.changes(values, known) if other_code or store else [values]:
            left, shown = absent, known
            # What it does after that.
            if s.kind == 'drop':
                left = {entry for entry in absent if entry[0] not in slots} | ended
            elif s.kind == 'assign':
                left = {entry for entry in absent if entry[0] not in slots}
            if s.kind in ('drop', 'assign') and self.f.user_code:
                # The destructor may save its receiver for a later call.
                shown = known | ({root} & LOCAL_OBJECTS)
            yield frozenset(left), tuple(sorted(new.items(), key=str)), frozenset(shown)

    def publish(self, name, values, known):
        """Other code can read this pointer. So it also knows where the pointer leads."""
        if isinstance(values[name], tuple):
            known |= {values[name][0]} & LOCAL_OBJECTS

    def changes(self, values, known):
        """Other code sets the variables that it can reach to any value."""
        names = [name for name in ('gi', 'gc', 'j', 'c')
                 if name in self.used and (name[0] == 'g' or name in known)]
        # A call or indirect store may leave all inputs unchanged, even
        # after an earlier calculation moved one outside its initial range.
        yield values
        if not names:
            return
        targets = TARGETS + [('x', 0)] * ('x' in known) + [('ys', 0), ('ys', 1)] * ('ys' in known)
        for chosen in itertools.product(*(INDICES if n in NUMBERS else targets for n in names)):
            yield dict(values, **dict(zip(names, chosen)))


def generate(seed, count, selected=None):
    for number in range(count):
        name = f'ordinary/{number}'
        if selected and name != selected:
            continue
        function = Writer(random.Random(f'exact {seed} {number}')).function()
        source = function.text(number)
        try:
            model = Model(function)
        except TooLarge:
            yield Case(name, source, model='state-limit')
            continue
        offset = function.first
        good = {line + offset: flag for line, flag in model.fine.items()}
        causes = {line + offset: {n + offset for n in sites}
                  for line, sites in model.causes.items()}
        yield Case(name, source, model=(good, causes, bool(model.wrong())))
