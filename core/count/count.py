"""count.py CALLS LIBRARY-VERSION READELF ARM-OBJECTS OUT: makes ../hot.txt, run by "make -C srv hot-count".

CALLS is calls.c with the library built with -finstrument-functions. Every kind of call below is made with the near end answering and placing it, once undisturbed and once for each event: a retrain, a rate renegotiation and a hang-up by each end, a lost and an extra sample, a lost block, a burst of noise. The result is in how many of the 10 ms blocks each function runs: one that is not in the instruction memory costs time in each of these blocks."""
import collections, glob, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

CLASSES = [     # a function belongs to the first class in whose calls it runs in REGULAR of the blocks of a start or of data
    ('main', 'v34 v34+w v34+b v34+n v34+a v34+l v90 v90+w v90+a v92 v92+c v92+ca'),
    ('older', 'v32bis v32bis+w v32bis+l v32terbo v22bis v22bis+w bell212a v21 v21+w bell103 v23'),
    ('x2', 'x2'), ('K56flex', 'k56flex'), ('V.FC', 'vfc'), ('HST', 'hst'),
]
REGULAR, EVENT = 0.01, 0.02     # EVENT: the least share of the blocks after an event in a main call
ORDER = [c for c, _ in CLASSES] + ['event', 'seldom', 'never']
ONLY_ANSWERED = 'x2', 'K56flex'
EVENTS = 'none retrain far-retrain renegotiate far-renegotiate lost-sample extra-sample lost-block noise hangup far-hangup'.split()
calls, version, readelf, objects, out = sys.argv[1:6]

def functions(tool, path):
    file = ''
    for f in map(str.split, subprocess.run([tool, '-sW', path], capture_output=True, text=True, check=True).stdout.splitlines()):
        if len(f) < 8: continue
        if f[3] == 'FILE': file = re.sub(r'\.c$', '', f[7])
        if f[3] == 'FUNC': yield int(f[1], 16), '' if f[4] != 'LOCAL' else file, re.sub(r'\..*', '', f[7].removeprefix('v90m__i_')), f[6]

name_at = {a: (file, name) for a, file, name, _ in functions('readelf', calls)}
marked, public = {}, {}         # of the library for ARM: whether a function has the mark V90M_HOT, and the file of a public one
for o in glob.glob(objects + '/**/*.o', recursive=True):
    hot = {m[1] for m in re.finditer(r'\[\s*(\d+)\] \.text\.v90m_hot', subprocess.run([readelf, '-SW', o], capture_output=True, text=True, check=True).stdout)}
    for _, file, name, section in functions(readelf, o):
        base = os.path.basename(o)[:-2]
        marked[base, name] = section in hot
        if not file: public[name] = base

def call(job):
    text = subprocess.run([calls, *job[1:]], capture_output=True, text=True).stdout
    if 'no data mode' in text: sys.exit('count.py: no data mode: ' + ' '.join(job[1:]))
    blocks = [int(b) for b in re.search(r'blocks (\d+) (\d+) (\d+)', text).groups()]
    return job[0], [(int(a, 16), [int(n) / max(b, 1) for n, b in zip(c, blocks)]) for a, *c in re.findall(r'^([0-9a-f]+) (\d+) (\d+) (\d+)$', text, re.M)]

jobs = [(c, m, role, e) for c, modes in CLASSES for m in modes.split() for role in ('a' if c in ONLY_ANSWERED else 'ao') for e in EVENTS]
share = collections.defaultdict(lambda: collections.defaultdict(lambda: [0, 0, 0]))
with ThreadPoolExecutor(os.cpu_count()) as pool:
    for c, counts in pool.map(call, jobs):
        for a, n in counts:
            if a in name_at:
                file, name = name_at[a]
                f = file or public.get(name), name
                if f in marked: share[f][c] = [max(x) for x in zip(share[f][c], n)]

rows = {}
for f, by in share.items():
    regular = {c: max(by[c][:2]) for c in by}
    c = next((c for c, _ in CLASSES if regular.get(c, 0) >= REGULAR), None)
    if c: rows[f] = c, regular[c]
    elif 'main' in by: rows[f] = 'event' if by['main'][2] >= EVENT else 'seldom', max(by['main'])
# A marked function that no call ran (another symbol rate, another trellis code) is taken for what most of its file is.
files = collections.defaultdict(collections.Counter)
for (file, _), (c, _) in rows.items(): files[file][c] += 1
for f, m in marked.items():
    if m and f not in rows: rows[f] = files[f[0]].most_common(1)[0][0] if files[f[0]] else 'never', 0
rows = sorted((ORDER.index(c), -round(1000 * n), *f) for f, (c, n) in rows.items())
with open(out, 'w') as f:
    f.write('# Made by "make -C srv hot-count" (core/count/count.py) with libv90modem %s: make it again for a new version.\n'
            '# For hot.py: the class of calls that needs a function, in how many of 1000 blocks of 10 ms it runs there, its file, its name.\n'
            '# main: V.34, V.90 and V.92. older: V.32bis, V.32terbo, V.22bis, V.21, V.23, Bell. event, seldom: only in a main call, most often after an event\n'
            '# as a retrain or a lost sample. never: marked V90M_HOT by the library, for the side of the analogue line.\n' % version)
    f.writelines('%s %d %s %s\n' % (ORDER[c], -n, file, name) for c, n, file, name in rows)
print('%d calls, %d functions in %s: %s' % (len(jobs), len(rows), out, dict(collections.Counter(ORDER[r[0]] for r in rows))))
