#!/usr/bin/env python3
"""How deep the player's stack goes, from the disassemblies.

    stackdepth.py <player.dis> <stock.dis> [function ...]

For each function: the bytes it pushes and takes off sp, plus the deepest of
what it calls, followed into the stock firmware. Stock functions have no
names: one starts at every address something calls and runs to the next one.
Calls through a register (the file system's tables of functions, callbacks)
cannot be followed and are counted instead, so the figure is a lower bound:
"at least this, plus whatever the N calls through pointers reach".
The ui task the player runs in has 2048 words (8192 bytes), set at 0x6022b0a.
"""
import re, sys
sys.setrecursionlimit(100000)
LINE = re.compile(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$')

def regs(s):
    n = 0
    for part in s.split(','):
        part = part.strip()
        m = re.match(r'r(\d+)-r(\d+)$', part)
        n += abs(int(m.group(1)) - int(m.group(2))) + 1 if m else 1
    return n

def load(path):
    ins = []
    for l in open(path, errors='replace'):
        m = LINE.match(l)
        if m:
            ins.append((int(m.group(1), 16), m.group(3).replace('#', '').strip(), len(m.group(2).split())))
    return ins

RAM, RAMEND, FL = 0x136340, 0x144340, 0x61b70b8   # Divoom's RAM code and where the image keeps it

def target(a, n, t, word):
    """where a call or goto at a (n bytes long) goes: the address the disassembler names, or a + n + offset"""
    m = re.match(word + r' (-?\d+)(?: <.*?([0-9a-f]+)\s*>)?$', t)
    if not m:
        return None
    if m.group(2):
        to = int(m.group(2), 16)
    else:
        if FL <= a < FL + RAMEND - RAM:
            a += RAM - FL                # this code runs in RAM
        to = a + n + int(m.group(1))
    if RAM <= to < RAMEND:
        to += FL - RAM
    return to

def build(ins):
    targets = set()
    for a, t, n in ins:
        to = target(a, n, t, 'call')
        if to is not None:
            targets.add(to)
    return targets

def main():
    pl, st = load(sys.argv[1]), load(sys.argv[2])
    names = {}
    cur = None
    for l in open(sys.argv[1]):
        m = re.match(r'^(\w+):$', l.strip())
        if m:
            cur = m.group(1)
            continue
        m = LINE.match(l)
        if m and cur:
            names[int(m.group(1), 16)] = cur
            cur = None
    allins = sorted(pl + st)
    starts = build(allins) | set(names)
    names.update({a: '%x' % a for a in starts if a not in names})
    funcs = {}          # start -> (frame, [callees], indirect)
    f = None
    far = 0             # the furthest place a branch of this function goes to
    ended = True
    for a, t, n in allins:
        if a in starts or ended and a >= far:
            f = a
            far = 0
            funcs[f] = [0, 0, set(), 0]      # pushed, biggest sp drop, callees, indirect
        ended = False
        e = funcs[f]
        m = re.match(r'\[--sp\] = \{(.*)\}', t)
        if m:
            e[0] = max(e[0], 4 * regs(m.group(1)))
        elif re.match(r'\[--sp\] = ', t):
            e[0] = max(e[0], 4)
        m = re.match(r'sp \+= (-\d+)', t)
        if m:
            e[1] = max(e[1], -int(m.group(1)))
        to = target(a, n, t, 'call')
        if to is not None:
            e[2].add(to)
        elif re.match(r'call(ns)? r\d+', t):
            e[3] += 1
        m = re.search(r'(goto -?\d+.*)$', t)
        to = target(a, n, m.group(1), 'goto') if m else None
        if to is not None:
            if to in starts and to != f:
                e[2].add(to)                 # a jump into another function: a call that does not come back
            elif to > far:
                far = to
        if t == 'rts' or t.startswith('pc = [sp++]') or re.match(r'\{pc.*\} = \[sp\+\+\]', t) or \
           re.match(r'goto (-?\d+|r\d+)', t) or t.startswith('tbb') or t.startswith('tbh'):
            ended = True
    memo = {}
    def depth(a, seen):
        if a in memo:
            return memo[a]
        if a not in funcs or a in seen:
            return (0, 0, [])
        pushed, drop, callees, ind = funcs[a]
        best = (0, 0, [])
        tot_ind = ind
        for c in callees:
            d = depth(c, seen | {a})
            if d[0] > best[0]:
                best = d
        r = (pushed + drop + best[0], ind + best[1], [a] + best[2])
        memo[a] = r
        return r
    byname = {v: k for k, v in names.items()}
    want = sys.argv[3:] or ['player_main']
    for w in list(want):
        # "from-to": the deepest of the functions that start in that range of addresses (a guess at
        # what a call through a pointer into that part of the firmware could reach)
        m = re.match(r'([0-9a-f]+)-([0-9a-f]+)$', w)
        if m:
            want.remove(w)
            lo, hi = int(m.group(1), 16), int(m.group(2), 16)
            best = max((depth(a, frozenset()) + (a,) for a in funcs if lo <= a < hi), key=lambda d: d[0])
            print('%s: the deepest is %x, at least %d bytes; %d calls through pointers on that path' % (w, best[3], best[0], best[1]))
            print('   ' + ' > '.join(names.get(a, '%x' % a) for a in best[2]))
    for w in want:
        d = depth(byname[w] if w in byname else int(w, 16), frozenset())
        print('%s: at least %d bytes of 8192; %d calls through pointers on that path' % (w, d[0], d[1]))
        print('   ' + ' > '.join(names.get(a, '%x' % a) for a in d[2]))
main()
