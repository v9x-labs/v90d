"""check.py READELF ELF HOT.LDS: the modem's two parts in the daemon (image.lds). ELF is linked with -q.
1. Nothing in them refers to anything outside them. Allowed: one call of free (v90m_run of a modem the library allocated itself; the daemon gives the memory) and one of raise (a division by zero).
2. Every function that HOT.LDS (hot.py) names is in the hot part, unless nothing in the daemon calls it."""
import re, subprocess, sys
readelf, elf, hot_lds = sys.argv[1:4]
def table(option):
    return subprocess.run([readelf, option, elf], capture_output=True, text=True, check=True).stdout.splitlines()
def plain(name):
    """without the library's prefix for internal names and the compiler's suffixes"""
    return re.sub(r'\.(isra|part|constprop|cold)\b.*', '', name.removeprefix('v90m__i_'))

sec = {}
for l in table('-SW'):
    m = re.match(r'\s*\[\s*\d+\] (\.modem_\w+)\s+\S+\s+([0-9a-f]+) [0-9a-f]+ ([0-9a-f]+)', l)
    if m: sec[m[1]] = (int(m[2], 16), int(m[3], 16))
if set(sec) != {'.modem_hot', '.modem_cold'}: sys.exit('check.py: the two parts are not there')
def part_of(a):
    return next((s for s, (b, n) in sec.items() if b <= a < b + n), None)

hot = set(); every = set(); mark = {}
for f in map(str.split, table('-sW')):
    if len(f) < 8: continue
    if f[3] == 'FUNC': every.add(plain(f[7]))
    if f[3] == 'FUNC' and part_of(int(f[1], 16)) == '.modem_hot': hot.add(plain(f[7]))
    if f[7] in ('core_listed', 'core_hot_end'): mark[f[7]] = int(f[1], 16)

allowed = {'free': 1, 'raise': 1, '__GI_raise': 1}
outside = set(); seen = 0; part = None
for l in table('-rW'):
    m = re.match(r"Relocation section '\.rel(\.\S+)'", l)
    if m: part = m[1]; continue
    f = l.split()
    if part not in sec or len(f) < 5 or not f[2].startswith('R_ARM_'): continue
    seen += 1
    if f[2] in ('R_ARM_V4BX', 'R_ARM_NONE') or part_of(int(f[3], 16)): continue
    allowed[f[4]] = allowed.get(f[4], 0) - 1
    if allowed[f[4]] < 0: outside.add((f[4], f[2], f[3]))

named = {plain(n) for n in re.findall(r'\w+', ' '.join(re.findall(r'\) /\* (.*?) \*/', open(hot_lds).read())))} & every
print('hot part: %d octets used, %d of them for the modem, %d functions named in hot.lds; cold part %d octets; %d references'
      % (mark['core_hot_end'] - sec['.modem_hot'][0], mark['core_hot_end'] - mark['core_listed'], len(named), sec['.modem_cold'][1], seen))
bad = ['refers to something outside: %s %s %s' % b for b in sorted(outside)]
bad += ['named in hot.lds, but not in the hot part: ' + n for n in sorted(named - hot)]
for b in bad: print('check.py:', b)
sys.exit(bool(bad) or not seen)
