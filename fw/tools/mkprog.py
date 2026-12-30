#!/usr/bin/env python3
"""The payload of the "prog" partition: a stub the stock boot loader is
content with, and behind it our extra programs, packed (DESIGN.md, "The
extra programs in prog").

    mkprog.py OUT ID NAME=FILE...       OUT the payload, ID what the pack is
                                        known by: its CRC-32 and SHA-256

The payload, from the end of the partition's 512-octet header:
    0x0000  text, zeros; the last two octets make its 16-bit words add up to 0
    0x0E00  (the partition's second sector) sectors of 4094 octets of the
            pack and two that make the sector's words add up to 0
The pack, over those sectors: 32 octets ("V90P", length and CRC-32 of what
follows, little endian, zeros), then a tar archive in .xz.

So every length of the payload that ends with a sector adds up to 0, and the
partition's header can be cut down to the stub by clearing bits of its
length alone (nvprog.c, prog_trim). ID is what the system image carries to
know its own pack by: the CRC-32 is its name, for the flash tool; the SHA-256
is what the box goes by before it runs anything of it (prog.sh), because a
pack may have come over the network."""
import hashlib, io, lzma, os, struct, sys, tarfile, zlib

SECTOR, HDR = 4096, 0x200
STUB = SECTOR - HDR
DATA = SECTOR - 2
ROOM = 3324 * 1024
MAGIC = b'V90P'
TEXT = (b'v90d: the first part of this partition is not used. It is here because the\n'
        b'stock boot loader only starts a set whose third part names the other two.\n'
        b'Behind it are programs of v90d that are unpacked when they are wanted.\n')


def balanced(data, size):
    """data, zeros up to size, the last 16-bit word such that all add up to 0"""
    if len(data) > size - 2:
        raise ValueError('%d octets do not fit %d' % (len(data), size - 2))
    b = data + bytes(size - 2 - len(data))
    return b + struct.pack('<H', -sum(struct.unpack('<%dH' % ((size - 2) // 2), b)) & 0xFFFF)


def pack_id(archive):
    return '%08x' % (zlib.crc32(archive) & 0xFFFFFFFF)


def payload(archive):
    pack = MAGIC + struct.pack('<II', len(archive), zlib.crc32(archive) & 0xFFFFFFFF) + bytes(20) + archive
    out = balanced(TEXT, STUB) + b''.join(balanced(pack[i:i + DATA], SECTOR) for i in range(0, len(pack), DATA))
    if HDR + len(out) > ROOM:
        raise ValueError('the programs take %d octets, the partition holds %d' % (HDR + len(out), ROOM))
    return out


def archive(files):
    """files: (name, octets) pairs. The same octets for the same files."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode='w', format=tarfile.USTAR_FORMAT) as t:
        for name, data in files:
            i = tarfile.TarInfo(name)
            i.size, i.mode, i.mtime = len(data), 0o755, 0
            t.addfile(i, io.BytesIO(data))
    # a dictionary of 1 MiB: the box has 32 MiB of memory
    return lzma.compress(raw.getvalue(), check=lzma.CHECK_CRC32,
                         filters=[{'id': lzma.FILTER_LZMA2, 'preset': 9 | lzma.PRESET_EXTREME, 'dict_size': 1 << 20}])


def main(argv):
    if len(argv) < 4 or any('=' not in a for a in argv[3:]):
        sys.exit(__doc__)
    files = []
    for a in argv[3:]:
        name, path = a.split('=', 1)
        with open(path, 'rb') as f:
            files.append((name, f.read()))
    pack = archive(files)         # no time in it: it changes when a program does
    for path, data in ((argv[1], payload(pack)), (argv[2], ('%s %s\n' % (pack_id(pack), hashlib.sha256(pack).hexdigest())).encode())):
        with open(path + '.part', 'wb') as f:
            f.write(data)
        os.replace(path + '.part', path)
    print('%s: %d octets in %d files, %d packed, id %s' % (argv[1], sum(len(d) for _, d in files), len(files), len(pack), pack_id(pack)))


if __name__ == '__main__':
    main(sys.argv)
