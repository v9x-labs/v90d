"""hot.py READELF LIBRARY-OBJECTS HOT.TXT OUT: which functions of the modem go into the second core's instruction memory.

HOT.TXT says in which calls a function is needed often, by counted calls (count/count.py). The memory is filled class by class in the order below, within a class with the functions first that run in most blocks. Code that is not in this memory runs from main memory through a cache of 16 KB: each line of 32 octets that is missing there costs time, so that a call needs more of the core, by what it runs in every block.
OUT is the list for image.lds. The report says what is in and what is out, and which names of HOT.TXT the library no longer has. An error if a class with must = True does not fit."""
import collections, glob, os, re, subprocess, sys

ROOM = 0x44000 - 0x4680     # the memory, less start code, core.c, dce_line.c and the compiler's functions
CLASSES = [
    ('main', True, 'V.34, V.90 and V.92 on the digital line, both ends, with V.42, V.42bis and V.44: start-up and data'),
    ('older', False, 'V.32bis, V.32terbo, V.22bis, V.21, V.23, Bell 103 and 212A: start-up and data'),
    ('event', False, 'V.34, V.90 and V.92: retrain, renegotiation, line faults, hang-up'),
    ('x2', False, 'start-up and data'),
    ('K56flex', False, 'start-up and data'),
    ('seldom', False, 'V.34, V.90 and V.92: single blocks'),
    ('V.FC', False, 'start-up and data'),
    ('HST', False, 'start-up and data'),
]
readelf, objects, hot_txt, out = sys.argv[1:5]
def lines(option, path): return subprocess.run([readelf, option, path], capture_output=True, text=True, check=True).stdout.splitlines()

octets, names, section_of, marked = collections.Counter(), collections.defaultdict(set), {}, {}     # by section name: the archive has those of one name as one
for o in glob.glob(objects + '/**/*.o', recursive=True):
    section = {}
    for l in lines('-SW', o):
        m = re.match(r'\s*\[\s*(\d+)\] (\.text\S+)\s+\S+\s+[0-9a-f]+ [0-9a-f]+ ([0-9a-f]+)', l)
        if m: section[m[1]] = m[2]; octets[m[2]] += (int(m[3], 16) + 3) & ~3
    for f in map(str.split, lines('-sW', o)):
        if len(f) < 8 or f[3] != 'FUNC' or f[6] not in section: continue
        key = os.path.basename(o)[:-2], re.sub(r'\..*', '', f[7].removeprefix('v90m__i_'))
        section_of.setdefault(key, set()).add(section[f[6]]); names[section[f[6]]].add(key[1])
        if '.v90m_hot.' in section[f[6]]: marked[key] = 1

wanted, gone, known = collections.defaultdict(dict), [], set()
for l in open(hot_txt):
    if l[0] == '#': continue
    c, share, *key = l.split()
    known.add(tuple(key))
    if tuple(key) not in section_of: gone.append('%s (%s, %s)' % (key[1], key[0], c))
    for s in section_of.get(tuple(key), ()): wanted[c].setdefault(s, int(share))

left, placed, missing, text = ROOM, set(), [], []
print('second core, instruction memory: %d octets for the modem' % ROOM)
for c, must, why in CLASSES:
    mine = [s for s in sorted(wanted[c], key=lambda s: (-wanted[c][s], s)) if s not in placed]
    put = []
    for s in mine:
        if octets[s] <= left: put.append(s); left -= octets[s]
    placed.update(put)
    rest = [s for s in mine if s not in placed]
    print('  %-8s %3d functions, %6d octets: %s' % (c, len(mine), sum(octets[s] for s in mine),
          'out: %d functions, %d octets' % (len(rest), sum(octets[s] for s in rest)) if rest else 'in'))
    if rest and must: missing.append(c)
    text.append('/* %s: %s */' % (c, why))
    text += ['*libv90modem-fax*.a:*(%s) /* %s */' % (s, ' '.join(sorted(names[s]))) for s in put]
print('  free: %d octets' % left)
new = sorted('%s (%s)' % (n, f) for f, n in marked if (f, n) not in known)
if gone: print('hot.txt: not in this library: ' + ', '.join(sorted(gone)))
if new: print('hot.txt: marked V90M_HOT by the library, but not counted: ' + ', '.join(new))
if gone or new: print('hot.txt: "make -C srv hot-count" makes it for this library')
if missing: sys.exit('hot.py: does not fit the instruction memory: ' + ', '.join(missing))
open(out, 'w').write('\n'.join(text) + '\n')
