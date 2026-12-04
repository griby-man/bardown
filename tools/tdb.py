#!/usr/bin/env python3
"""EA "DB" databases (cacheboot/db/*.db): tables of bit-packed records.

  tdb.py tables <file.db>                 every table: name, fields, records
  tdb.py dump <file.db> <table> [n]       a table's first n records, field by field
  tdb.py find <file.db> <text>            which table and field holds a string
"""
import struct
import sys


def be(d, o, n):
    return int.from_bytes(d[o:o + n], 'big')


def bits(rec, off, n):
    # big-endian bit order inside the record
    v = 0
    for i in range(n):
        b = rec[(off + i) >> 3]
        v = (v << 1) | ((b >> (7 - ((off + i) & 7))) & 1)
    return v


def parse(d):
    assert d[:2] == b'DB'
    count = be(d, 0x10, 4)
    base = 0x18 + 8 * count
    tables = []
    for i in range(count):
        name = d[0x18 + 8 * i:0x1C + 8 * i].decode('latin1')
        off = base + be(d, 0x1C + 8 * i, 4)
        tables.append((name, off))
    out = {}
    for name, off in tables:
        h = d[off:off + 40]
        t = dict(name=name, off=off, raw=h.hex())
        t['rec_bytes'] = be(d, off + 8, 4)
        t['rec_bits'] = be(d, off + 12, 4)
        t['max'] = be(d, off + 20, 2)
        t['count'] = be(d, off + 22, 2)
        t['nfields'] = d[off + 28]
        t['nindex'] = d[off + 29]
        fields = []
        fo = off + 40
        for k in range(t['nfields']):
            typ, boff, fname, blen = struct.unpack_from('>II4sI', d, fo + 16 * k)
            fields.append(dict(type=typ, off=boff, name=fname.decode('latin1'), bits=blen))
        t['fields'] = fields
        t['data'] = fo + 16 * t['nfields']
        out[name] = t
    return out


def records(d, t, n=None):
    for r in range(t['count'] if n is None else min(n, t['count'])):
        o = t['data'] + r * t['rec_bytes']
        rec = d[o:o + t['rec_bytes']]
        row = {}
        for f in t['fields']:
            if f['type'] == 0:  # string
                s = bytes(bits(rec, f['off'] + 8 * i, 8) for i in range(f['bits'] // 8))
                row[f['name']] = s.split(b'\0')[0].decode('latin1')
            elif f['type'] == 4 and f['bits'] == 32:
                row[f['name']] = struct.unpack('>f', bits(rec, f['off'], 32).to_bytes(4, 'big'))[0]
            else:
                v = bits(rec, f['off'], f['bits'])
                if f['type'] == 2 and v >> (f['bits'] - 1):
                    v -= 1 << f['bits']
                row[f['name']] = v
        yield row


if __name__ == '__main__':
    cmd, path = sys.argv[1], sys.argv[2]
    d = open(path, 'rb').read()
    tabs = parse(d)
    if cmd == 'tables':
        for name, t in tabs.items():
            print(f"{name} recs {t['count']}/{t['max']} bytes {t['rec_bytes']} fields {t['nfields']} "
                  f"types {''.join(str(f['type']) for f in t['fields'])}")
    elif cmd == 'dump':
        t = tabs[sys.argv[3]]
        print([(f['name'], f['type'], f['bits']) for f in t['fields']])
        for row in records(d, t, int(sys.argv[4]) if len(sys.argv) > 4 else 10):
            print(row)
    elif cmd == 'find':
        want = sys.argv[3].lower()
        for name, t in tabs.items():
            if not any(f['type'] == 0 for f in t['fields']):
                continue
            for i, row in enumerate(records(d, t)):
                for k, v in row.items():
                    if isinstance(v, str) and want in v.lower():
                        print(name, i, k, v)
                        break
