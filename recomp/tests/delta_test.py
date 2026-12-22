# SPDX-License-Identifier: GPL-3.0-or-later
"""The mod swap's partial lift (nxrecomp/delta.py) against full lifts of the same patched module: every function whose C++ differs from the
unmodded lift must be in the delta, with the full lift's text; so must every same-file caller of one. Made-up code only (random functions
of hand-assembled instructions), with random patches and hook sites. Also: what the delta refuses, and that the tables it writes have the
runtime's layout (runtime/include/nxrt/mod_swap.h). Run: python recomp/tests/delta_test.py [seeds]"""
import os
import random
import re
import struct
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'recomp'))
os.environ['NXRECOMP_OPT'] = 'flags,vstore,tregs,loopbar,nvlocal'          # as fefw's config.py
from nxrecomp import config, delta, program  # noqa: E402
from nxrecomp.image import Image  # noqa: E402

BASE = 0x7100000000
SIZE = 0x10000
RET, NOP = 0xd65f03c0, 0xd503201f
FUNCS, SHARDS = 90, 6


def quiet(*a):
    pass


def branch(pc, to, op=0x14000000):
    return op | (((to - pc) >> 2) & 0x3FFFFFF)


def bl(pc, to):
    return branch(pc, to, 0x94000000)


def made_up_code(rnd):
    """-> (image bytes, [(entry, end)]): leaves, callers, loops, a function that uses x19 without saving it, tail calls."""
    mem, funcs, pc = bytearray(SIZE), [], 0x100
    for i in range(FUNCS):
        start, w = pc, []
        at = lambda: BASE + start + 4 * len(w)                # noqa: B023
        near = lambda: BASE + funcs[rnd.randrange(max(0, i - 8), i) if rnd.random() < .7 else rnd.randrange(i)][0]      # noqa: B023
        kind = rnd.randrange(7) if i > 5 else 0
        if kind in (0, 1):                                    # a leaf
            for _ in range(rnd.randrange(2, 9)):
                w.append(rnd.choice([0x8b010000, 0xcb010000, 0xca010000, 0x91000400, 0xd37ff800, 0xf1000c1f, 0x9a810000]))
            w.append(RET)
        elif kind == 2:                                       # uses x19 and does not save it: a class its callers depend on
            w += [0x8b130000, 0x91000673, RET]
        elif kind == 3:                                       # a tail call
            w += [0x91000400, branch(at() + 4, near())]
        else:                                                 # calls, with a frame; x19 saved
            w += [0xa9be7bfd, 0xf9000bf3, 0x910003fd, 0xaa0003f3]
            for _ in range(rnd.randrange(1, 4)):
                w.append(bl(at(), near()))
                w.append(rnd.choice([0x8b130000, 0xaa1303e0, 0x91000673]))
            if kind == 5:                                     # a loop: sub x19, #1; cbnz x19, back to the add
                w += [0x8b130000, 0xd1000673, 0xb5000000 | ((-2 & 0x7FFFF) << 5) | 19]
            w += [0xf9400bf3, 0xa8c27bfd, RET]
        for j, x in enumerate(w):
            struct.pack_into('<I', mem, start + 4 * j, x)
        funcs.append((start, start + 4 * len(w)))
        pc = start + 4 * len(w)
    return mem, funcs


def image(mem, funcs):
    img = Image('main', BASE, bytes(mem), (0, SIZE))
    img.symtab_is_dynamic, img.abs_is_addr = False, True
    img.symbols = lambda: [('fn_%d' % i, 2, 1, 1, BASE + a, b - a) for i, (a, b) in enumerate(funcs)]
    return img


def spec_of(sites=None, plain=()):
    return {'kind': 'test', 'path': None, 'base': BASE, 'name': 'main', 'game': 'generic', 'patches': None, 'sites': sites, 'index': None,
            'plain': list(plain), 'layout': [], 'entries': []}


DEF = re.compile(r'^(?:__attribute__\(\(.*?\)\) |NX_OPTNONE )*(?:static inline )?void (fi|f|u)_([0-9a-f]+)\(')


def lifted(d):
    """{(kind, entry): C++ text} and {entry: file} of the functions in a lift's files."""
    texts, files = {}, {}
    for n in sorted(os.listdir(d)):
        if not re.fullmatch(r'(c|swap)_\d+\.cpp', n):
            continue
        key = None
        with open(os.path.join(d, n), encoding='utf-8') as f:
            for line in f:
                m = DEF.match(line) if key is None else None
                if m:
                    key, text = (m.group(1), int(m.group(2), 16)), []
                if key is None:
                    continue
                text.append(line)
                if line == '}\n' or (m and line.rstrip().endswith('}')):
                    texts[key] = ''.join(text)
                    if key[0] == 'f':
                        files[key[1]] = n
                    key = None
    return texts, files


def called(text):
    return {int(a, 16) for a in re.findall(r'\bfi?_([0-9a-f]+)\(', text.split('{', 1)[1])}


def one_mod(rnd, mem, funcs, tmp, base_texts, base_files, facts):
    """A random mod, lifted in full and as a delta -> how many functions the delta replaces or adds."""
    mem, plain, words = bytearray(mem), [], []
    for _ in range(rnd.choice([0, 1, 4])):
        a, b = rnd.choice(funcs)
        p = rnd.randrange(a, b, 4)
        t, u = rnd.choice(funcs)
        w = rnd.choice([NOP, RET, bl(BASE + p, BASE + t), branch(BASE + p, BASE + t), branch(BASE + p, BASE + rnd.randrange(t, u, 4)), 0x8b130000])
        struct.pack_into('<I', mem, p, w)
        plain.append((p, p + 4))
        words.append('%x: %08x' % (p, w))
    lines = [program.MOD_SITES_MARK]
    for _ in range(rnd.choice([0, 1, 3]) if plain else rnd.choice([1, 3])):
        a, b = rnd.choice(funcs)
        kind = rnd.choice(['midhook', 'inline', 'entryhook'])
        lines.append('%s 0x%x' % (kind, BASE + (a if kind == 'entryhook' else rnd.randrange(a, b, 4))))
    sites = os.path.join(tmp, 'mod.sites')
    with open(sites, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    what = '; '.join(words + lines[1:])
    program.open_image = lambda spec: image(mem, funcs)
    full, part = os.path.join(tmp, 'full'), os.path.join(tmp, 'part')
    for d in (full, part):
        for n in os.listdir(d) if os.path.isdir(d) else ():
            os.remove(os.path.join(d, n))
    program.lift_module(spec_of(sites, sorted(plain)), full, 1, SHARDS, log=quiet)
    r = delta.lift_delta(spec_of(sites, sorted(plain)), facts, part, log=quiet)
    want, have = lifted(full)[0], lifted(part)[0]
    assert {a for k, a in have if k == 'f'} == set(r['functions']), what
    for key, text in have.items():
        assert key not in want or want[key] == text, '%s: %s_%x differs from the full lift' % ((what,) + key)
    gone = {a for k, a in base_texts if k == 'f'} - {a for k, a in want if k == 'f'}
    ends = {BASE + a: BASE + b for a, b in funcs}
    for key, text in want.items():
        # an entry nothing branches to any more: the full lift has it in the function before it, the delta keeps the two
        if text != base_texts.get(key) and key not in have:
            assert any(key[1] < g < ends.get(key[1], g + 1) for g in gone), '%s: %s_%x is missing' % ((what,) + key)
    for a, n in base_files.items():                          # what the host compiler may have inlined old code into
        if a not in r['functions']:
            stale = {c for c in called(base_texts['f', a]) if c in r['functions'] and base_files.get(c) == n}
            assert not stale, '%s: f_%x may hold a copy of f_%x' % (what, a, min(stale))
    return len(r['functions'])


def refuses(why, *args):
    with tempfile.TemporaryDirectory() as out:
        try:
            delta.lift_delta(*args, out, log=quiet)
        except delta.Refused as e:
            assert why in str(e), e
            return
    raise AssertionError('not refused: ' + why)


def one_game(seed):
    rnd = random.Random(seed)
    mem, funcs = made_up_code(rnd)
    make_env = program.Env.__init__
    edges = {}
    for _ in range(12):                                       # inlined copies across files (GameConfig.inline_edges)
        a, c = rnd.sample(range(6, FUNCS), 2)
        edges.setdefault(BASE + funcs[a][0], []).append(BASE + funcs[c][0])

    def init(self, *a, **k):
        make_env(self, *a, **k)
        self.inline_edges = {a: list(c) for a, c in edges.items()}
    open_image = program.open_image
    program.Env.__init__ = init
    try:
        with tempfile.TemporaryDirectory() as tmp:
            program.open_image = lambda spec: image(mem, funcs)
            facts, base, again = (os.path.join(tmp, n) for n in ('facts', 'base', 'again'))
            program.lift_module(spec_of(), base, 1, SHARDS, log=quiet)
            program.lift_module(spec_of(), again, 1, SHARDS, log=quiet, facts=facts)
            for n in os.listdir(base):                       # saving the facts changes nothing in the lift
                with open(os.path.join(base, n), 'rb') as f, open(os.path.join(again, n), 'rb') as g:
                    assert f.read() == g.read(), n
            assert sorted(os.listdir(base)) == sorted(os.listdir(again))
            texts, files = lifted(base)
            assert delta.lift_delta(spec_of(), facts, os.path.join(tmp, 'none'), log=quiet) == {'functions': [], 'files': []}
            sizes = [one_mod(rnd, mem, funcs, tmp, texts, files, facts) for _ in range(12)]
            assert any(sizes) and max(sizes) < len(files)
            # what can't be swapped
            program.open_image = lambda spec: image(mem, funcs)
            hot, p = BASE + funcs[10][0], funcs[10][0]
            load = config.load_game

            def native(name, lift=None):
                cfg = load(name, lift)
                cfg.inline_replace = {hot: ('x(c);', ())}
                return cfg
            config.load_game = native
            try:
                refuses('replaces with its own', spec_of(plain=[(p, p + 4)]), facts)
            finally:
                config.load_game = load
            with open(facts, 'r+b') as f:
                f.write(b'\0\0\0\0')
            refuses('can\'t be read', spec_of(plain=[(p, p + 4)]), facts)
            refuses('can\'t be read', spec_of(), facts + '.none')
    finally:
        program.open_image, program.Env.__init__ = open_image, make_env
    return sizes


def tables():
    """delta.py's declarations and the runtime's are the same."""
    with open(os.path.join(ROOT, 'runtime', 'include', 'nxrt', 'mod_swap.h'), encoding='utf-8') as f:
        rt = f.read()
    assert int(re.search(r'kModSwapFormat = (\d+)', rt).group(1)) == delta.SWAP_FORMAT

    def fields(text, name):
        body = re.search(r'struct %s \{(.*?)\};' % name, text, re.S).group(1)
        body = re.sub(r'//[^\n]*', '', body).replace('::', '')
        out = []
        for stmt in body.split(';'):
            stmt = re.sub(r'\s+', ' ', stmt).strip().replace('* ', '*').replace(' *', '*')
            if stmt:
                head, _, names = stmt.partition(' ') if '(' in stmt else stmt.rpartition('*') if '*' in stmt else stmt.partition(' ')
                out += [(head, n.strip()) for n in names.split(',')]
        return out
    for name in ('NxSwapImport', 'NxSwap'):
        assert fields(rt, name) == fields(delta.TABLE_TYPES, name), (fields(rt, name), fields(delta.TABLE_TYPES, name))


def main():
    tables()
    for seed in range(int(sys.argv[1]) if len(sys.argv) > 1 else 4):
        sizes = one_game(seed)
        print('game %d: 12 mods, %d to %d functions replaced of %d' % (seed, min(sizes), max(sizes), FUNCS), flush=True)
    print('delta_test: ok')


if __name__ == '__main__':
    main()
