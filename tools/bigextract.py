#!/usr/bin/env python3
"""Get files out of NHL 14's .big archives, for making mods.

  bigextract.py list <archive.big> [filter]            every file: size, path
  bigextract.py extract <archive.big> <dir> [filter]   write the files under <dir>
  bigextract.py find <disc folder> <filter>            which archive has a file

filter keeps paths that contain it (any case). files come out exactly as the archive stores them, which is
what the game reads, so a file put back in a mod unchanged loads the same. a lot of them are "chunklzx"
streams (compressed; the first 8 bytes say so), which the game unpacks itself.

two archive kinds are on the disc: "EB" (all the .big files) and "BIG4" (options.viv). big-endian throughout.
EB: 0x04 entry count, 0x0C name table offset, 0x14 name slot size (u8), folder slot size (u8), folder count
(u16); entries at 0x30, 16 bytes each: offset/16, packed size (0 = stored), size, hash. each name slot is a
u16 folder index then the name; the folder table follows the names, both padded to 16.
"""
import struct
import sys
import zlib
from pathlib import Path, PurePosixPath


class BadArchive(Exception):
    pass


def u32(d, o):
    if o + 4 > len(d):
        raise BadArchive(f"truncated at {o:#x}")
    return struct.unpack_from('>I', d, o)[0]


def slot(d, o, n):
    raw = d[o:o + n]
    return raw.split(b'\0', 1)[0].decode('latin-1')


def entries_eb(d):
    count = u32(d, 4)
    names = u32(d, 0x0C)
    name_slot, folder_slot = d[0x14], d[0x15]
    folder_count = struct.unpack_from('>H', d, 0x16)[0]
    if name_slot < 3 or 0x30 + count * 16 > len(d):
        raise BadArchive("header doesn't fit the file")
    folders_at = names + ((count * name_slot + 15) & ~15)
    folders = [slot(d, folders_at + i * folder_slot, folder_slot) for i in range(folder_count)]
    for i in range(count):
        offset, packed, size, _ = struct.unpack_from('>IIII', d, 0x30 + 16 * i)
        name_at = names + i * name_slot
        folder = struct.unpack_from('>H', d, name_at)[0]
        name = slot(d, name_at + 2, name_slot - 2)
        path = f"{folders[folder]}/{name}" if folder < folder_count and folders[folder] else name
        yield path.replace('\\', '/'), offset * 16, packed, size


def entries_big4(d):
    count = u32(d, 8)
    o = 16
    for _ in range(count):
        offset, size = u32(d, o), u32(d, o + 4)
        end = d.index(b'\0', o + 8)
        yield d[o + 8:end].decode('latin-1').replace('\\', '/'), offset, 0, size
        o = end + 1


def read_entry(d, offset, packed, size):
    if packed == 0:
        if offset + size > len(d):
            raise BadArchive(f"entry at {offset:#x} runs past the end")
        return d[offset:offset + size]
    # packed entries (none on the retail disc, kept for other archives): a chunkzip stream of deflate chunks
    data = d[offset:offset + packed]
    if data[:8] != b'chunkzip':
        raise BadArchive("packed entry isn't a chunkzip stream")
    chunks, align = u32(data, 0x14), u32(data, 0x18)
    out, o = bytearray(), 0x28
    for _ in range(chunks):
        csize, kind = u32(data, o), u32(data, o + 4)
        chunk = data[o + 8:o + 8 + csize]
        if kind == 1:
            out += zlib.decompress(chunk, -15)
        elif kind == 4:
            out += chunk
        else:
            raise BadArchive(f"chunk type {kind} isn't handled")
        rel = o + 8 + csize - 0x28
        o = 0x28 + ((rel + align - 1) & ~(align - 1))
    if len(out) != size:
        raise BadArchive(f"unpacked {len(out)} bytes, the archive says {size}")
    return bytes(out)


def entries(d):
    if d[:4] == b'EB\0\3':
        return list(entries_eb(d))
    if d[:4] == b'BIG4':
        return list(entries_big4(d))
    raise BadArchive("not an EB or BIG4 archive")


def safe_path(root, path):
    # names come from the file: nothing may land outside <dir>
    # ':' too: on Windows "C:" in a part switches drives
    p = PurePosixPath(path)
    if p.is_absolute() or not p.parts or any(part == '..' or ':' in part for part in p.parts):
        raise BadArchive(f"refusing path {path!r}")
    base = root.resolve()
    out = base.joinpath(*p.parts).resolve()
    if base not in out.parents:  # a symlink already under <dir> pointing elsewhere
        raise BadArchive(f"refusing path {path!r}")
    return out


def keep(path, flt):
    return not flt or flt.lower() in path.lower()


def main(argv):
    if len(argv) < 3 or argv[1] not in ('list', 'extract', 'find'):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    cmd = argv[1]
    if cmd == 'find':
        if len(argv) < 4:
            print(__doc__.strip(), file=sys.stderr)
            return 2
        hits = 0
        for archive in sorted(Path(argv[2]).glob('*')):
            if archive.suffix.lower() not in ('.big', '.viv'):
                continue
            for path, *_ in entries(archive.read_bytes()):
                if keep(path, argv[3]):
                    print(f"{archive.name}: {path}")
                    hits += 1
        return 0 if hits else 1

    d = Path(argv[2]).read_bytes()
    if cmd == 'list':
        flt = argv[3] if len(argv) > 3 else ''
        for path, _, packed, size in entries(d):
            if keep(path, flt):
                print(f"{size:>10}  {path}")
        return 0

    if len(argv) < 4:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    root, flt = Path(argv[3]), (argv[4] if len(argv) > 4 else '')
    written, skipped = 0, 0
    for path, offset, packed, size in entries(d):
        if not keep(path, flt):
            continue
        try:
            out = safe_path(root, path)
        except BadArchive as e:
            print(f"bigextract: skipped: {e}", file=sys.stderr)
            skipped += 1
            continue
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(read_entry(d, offset, packed, size))
        written += 1
    print(f"{written} files written under {root}" + (f", {skipped} skipped" if skipped else ""))
    return 1 if skipped else 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv))
    except (BadArchive, OSError, ValueError) as e:
        print(f"bigextract: {e}", file=sys.stderr)
        sys.exit(1)
