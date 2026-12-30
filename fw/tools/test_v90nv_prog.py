#!/usr/bin/env python3
"""The extra programs in "prog" (mkprog.py, nvprog.c): written by an upgrade,
read back, and never in the way of a start. The boxes, the models of the boot
programs and the power cuts are test_v90nv_boot.py's.

    python3 fw/tools/test_v90nv_prog.py
"""
import io, lzma, os, struct, sys, tarfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mkgsfw as G
import mkprog as P
import test_release as R
import test_v90nv_boot as B

BASE, PROG = R.PARTS['base'], R.PARTS['prog']


def noise(seed, n):                     # xz makes nothing smaller of it
    out, x = bytearray(), seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out += struct.pack('<I', x)
    return bytes(out[:n])


PACK1 = P.archive([('openvpn', noise(1, 21000))])
PACK2 = P.archive([('openvpn', noise(2, 9000)), ('other', noise(3, 700))])
BIG = P.archive([('openvpn', noise(4, 60000))])
OLD_TEXT = b'v90d: not used\n\0'


@B.memo
def release(sysimg, pack, version='90.0.2.0', prog=None):
    return G.build([('core', B.LOADER), ('base', sysimg), ('prog', prog or P.payload(pack))], model='ht802', version=version,
                   cpu='dvf9918', when=B.WHEN)


@B.memo
def installed(s, pack, sysimg=B.OLD_SYS):
    """our file with a pack in it, put into set s by the stock upgrade page"""
    f = bytearray(B.stock_flash())
    if s == 1:
        for kind in R.PARTS:
            a, b = R.PARTS[kind]
            n = R.SIZE[kind]
            f[a:a + n], f[b:b + n] = f[b:b + n], f[a:a + n]
    return R.stock_upgrade(bytes(f), G.parse(release(sysimg, pack))[0], 1 - s, R.HT802)


class Prog(unittest.TestCase):
    def read(self, b, pack):
        p = B.subprocess.run(B.NV + ['-f', b.path, 'prog-read', P.pack_id(pack)], capture_output=True)
        return p.returncode, p.stdout

    def holds(self, b, *packs):
        """exactly one of the packs, or none: which"""
        got = []
        for k in packs:
            rc, out = self.read(b, k)
            self.assertIn(rc, (0, 1))
            self.assertEqual(out, k if rc == 0 else b'')
            if rc == 0:
                got.append(k)
        self.assertLessEqual(len(got), 1)
        return got[0] if got else None

    def test_payload(self):
        for pack in (PACK1, PACK2, BIG):
            p = P.payload(pack)
            self.assertEqual(p, P.payload(pack))
            for n in range(P.STUB, len(p) + 1, P.SECTOR):
                self.assertEqual(G.checksum(p[:n]), 0)
            self.assertEqual((0x200 + len(p)) % P.SECTOR, 0)
        with tarfile.open(fileobj=io.BytesIO(lzma.decompress(PACK2))) as t:
            self.assertEqual([(m.name, m.size, m.mode) for m in t], [('openvpn', 9000, 0o755), ('other', 700, 0o755)])
        self.assertRaises(ValueError, P.payload, bytes(P.ROOM))

    def test_installed_by_the_stock_page(self):
        for s in (0, 1):
            b = B.Box(self, installed(s, PACK1))
            self.assertEqual(b.start(), ('loader', s, s, B.crc_of(B.OLD_SYS)))
            self.assertEqual(self.holds(b, PACK1, PACK2), PACK1)
            self.assertEqual(b.where()['installed'], 'whole')

    def test_nothing_there(self):
        for flash in (B.loader_flash(0), B.old_flash(), B.stock_flash()):
            b = B.Box(self, flash)
            self.assertIsNone(self.holds(b, PACK1))
            self.assertEqual(b.get(), flash)

    def test_upgrade_writes_both(self):
        # from a release before the programs moved, and from one after it,
        # to a smaller and a larger pack
        for s in (0, 1):
            for make in (lambda: B.loader_flash(s), lambda: installed(s, PACK1), lambda: installed(s, BIG)):
                b = B.Box(self, make())
                before = b.get()
                path = b.file('fw.bin', release(B.NEW_SYS, PACK2))
                self.assertEqual(b.nv('check', path)[0], 0)
                self.assertEqual(b.get(), before)
                rc, out = b.nv('upgrade', path)
                self.assertEqual(rc, 0, out)
                after = b.get()
                self.assertTrue(B.within(B.diff(before, after), [(BASE[s], BASE[s] + R.SIZE['base']), (PROG[s], PROG[s] + R.SIZE['prog'])]))
                self.assertEqual(R.gsboot_set(after), s)
                self.assertEqual(b.start(), ('loader', s, s, B.crc_of(B.NEW_SYS)))
                self.assertEqual(self.holds(b, PACK1, PACK2, BIG), PACK2)
                # the header: its length alone may have changed
                h0, h1 = (x[PROG[s]:PROG[s] + 0x200] for x in (before, after))
                self.assertEqual(h0[:12] + h0[16:], h1[:12] + h1[16:])
                b.set(after)
                rc, out = b.nv('upgrade', path)
                self.assertEqual(rc, 0, out)
                self.assertIn('already', out)
                self.assertEqual(b.get(), after)
                self.assertEqual(b.nv('to-stock')[0], 0)
                self.assertEqual(b.start(), ('stock', 1 - s))

    def test_files_without_programs_leave_them(self):
        for data in (B.NEW_SYS, B.release(B.NEW_SYS)):
            b = B.Box(self, installed(0, PACK1))
            before = b.get()
            self.assertEqual(b.nv('upgrade', b.file('x', data))[0], 0)
            self.assertTrue(B.within(B.diff(before, b.get()), [(BASE[0], BASE[0] + R.SIZE['base'])]))
            self.assertEqual(self.holds(b, PACK1), PACK1)

    def test_the_bench_scheme_has_no_place_for_them(self):
        b = B.Box(self, B.old_flash())
        before = b.get()
        path = b.file('x', release(B.NEW_SYS, PACK1))
        rc, out = b.nv('upgrade', path)
        self.assertEqual(rc, 0, out)
        self.assertTrue(B.within(B.diff(before, b.get()), [(BASE[0], BASE[0] + R.SIZE['base'])]))
        before = b.get()
        self.assertEqual(b.nv('prog-write', P.pack_id(PACK1), path)[0], 1)
        self.assertEqual(b.get(), before)

    def test_prog_write(self):
        path = None
        for s in (0, 1):
            for make in (lambda: B.loader_flash(s), lambda: installed(s, BIG)):
                b = B.Box(self, make())
                before = b.get()
                path = b.file('x', release(B.NEW_SYS, PACK1))
                rc, _ = b.nv('prog-write', P.pack_id(PACK2), path)      # not the one asked for
                self.assertEqual(rc, 1)
                self.assertEqual(b.nv('prog-write', P.pack_id(PACK1), b.file('y', B.release(B.NEW_SYS)))[0], 1)     # none in it
                self.assertEqual(b.nv('prog-write', P.pack_id(PACK1), b.file('y', B.NEW_SYS))[0], 1)
                self.assertEqual(b.get(), before)
                rc, out = b.nv('prog-write', P.pack_id(PACK1), path)
                self.assertEqual(rc, 0, out)
                self.assertTrue(B.within(B.diff(before, b.get()), [(PROG[s], PROG[s] + R.SIZE['prog'])]))
                self.assertEqual(self.holds(b, PACK1, BIG), PACK1)
                self.assertEqual(b.start(), ('loader', s, s, B.crc_of(B.OLD_SYS)))

    def test_the_file_is_used_up(self):
        # a download lies in RAM: with V90NV_TAKE it is gone once it is read,
        # so that the box never holds it twice
        b = B.Box(self, B.loader_flash(0))
        for cmd in (['upgrade'], ['prog-write', P.pack_id(PACK1)]):
            path = b.file('x', release(B.NEW_SYS, PACK1))
            rc, out = b.nv(*cmd, path, extra_env={'V90NV_TAKE': '1'})
            self.assertEqual((rc, os.path.getsize(path)), (0, 0), out)
            self.assertEqual(self.holds(b, PACK1), PACK1)
            self.assertEqual(b.start(), ('loader', 0, 0, B.crc_of(B.NEW_SYS)))

    def test_damaged(self):
        # in flash: not handed out, whatever is wrong with it
        for at in (0x1000, 0x1004, 0x1007, 0x1008, 0x1020, 0x2100):
            f = bytearray(installed(0, PACK1))
            f[PROG[0] + at] ^= 0x55
            self.assertIsNone(self.holds(B.Box(self, bytes(f)), PACK1), hex(at))
        # in the file: the whole file is refused, nothing is written
        good = P.payload(PACK1)
        for at in (P.STUB + 4, P.STUB + 9, P.STUB + 500):
            p = bytearray(good)
            p[at] ^= 1
            b = B.Box(self, B.loader_flash(0))
            rc, out = b.nv('upgrade', b.file('x', release(B.NEW_SYS, PACK1, prog=bytes(p))))
            self.assertEqual(rc, 1, out)
            self.assertEqual(b.get(), B.loader_flash(0))
        file = bytearray(release(B.NEW_SYS, PACK1))
        file[-3000] ^= 1
        b = B.Box(self, B.loader_flash(0))
        self.assertEqual(b.nv('upgrade', b.file('x', bytes(file)))[0], 1)
        self.assertEqual(b.get(), B.loader_flash(0))

    def test_power_cut_while_the_programs_are_written(self):
        # at every step, whole and torn: the box starts what it started, from
        # our set, and has the old pack, the new one or none. It can be
        # written again.
        for s, make, old in ((0, lambda: installed(0, BIG), BIG), (1, lambda: B.loader_flash(1), None)):
            b = B.Box(self, make())
            path = b.file('x', release(B.NEW_SYS, PACK1))
            for torn in (False, True):
                for cut in range(0, 100000):
                    b.set(make())
                    rc, out = b.nv('prog-write', P.pack_id(PACK1), path, cut=cut, torn=torn)
                    if rc == 0:
                        break
                    self.assertEqual(rc, 99, out)
                    self.assertEqual(R.gsboot_set(b.get()), s, (cut, torn))
                    got = self.holds(b, PACK1, BIG)
                    self.assertIn(got, (old, None), (cut, torn))
                    if cut % 9 == 0:
                        self.assertEqual(b.nv('prog-write', P.pack_id(PACK1), path)[0], 0)
                        self.assertEqual(self.holds(b, PACK1, BIG), PACK1)
                    if cut % 25 == 0:
                        self.assertEqual(b.start(), ('loader', s, s, B.crc_of(B.OLD_SYS)))
                self.assertGreater(cut, 85)

    def test_any_torn_length_is_a_good_one(self):
        # the one write into the partition's first sector: each bit of the
        # length that goes to 0 may go before or after any other
        f = bytearray(installed(0, BIG))
        n, = struct.unpack_from('<I', f, PROG[0] + 12)
        self.assertEqual(n & 0xFFF, P.STUB)
        for k in range(n >> 12):
            if k & ~(n >> 12) == 0:
                struct.pack_into('<I', f, PROG[0] + 12, k << 12 | P.STUB)
                self.assertEqual(R.gsboot_set(bytes(f)), 0, k)

    def test_flash_that_refuses(self):
        # a set that is half installed gets nothing
        f = bytearray(installed(0, PACK1))
        f[PROG[0]:PROG[0] + 4] = bytes(4)
        b = B.Box(self, bytes(f))
        self.assertEqual(b.nv('prog-write', P.pack_id(PACK2), b.file('x', release(B.NEW_SYS, PACK2)))[0], 1)
        self.assertEqual(b.get(), bytes(f))


def make_box(prog, with_it, without, file):
    """for test_prog.sh: a box with this payload in flash, one from before
    there was any, and the firmware file"""
    with open(prog, 'rb') as f:
        payload = f.read()
    fw = release(B.NEW_SYS, None, prog=payload)
    for path, data in ((with_it, R.stock_upgrade(B.stock_flash(), G.parse(fw)[0], 1, R.HT802)), (without, B.loader_flash(0)), (file, fw)):
        with open(path, 'wb') as f:
            f.write(data)


if __name__ == '__main__':
    if sys.argv[1:2] == ['--make-box']:
        make_box(*sys.argv[2:])
    else:
        unittest.main()
