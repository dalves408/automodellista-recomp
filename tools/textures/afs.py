"""CRI AFS archives (Auto Modellista's src/afs/*.afs): the entry table and the
name directory.

Layout: "AFS\\0", u32 count, then count x (u32 offset, u32 size); right after
the table, one more (offset, size) pair points at the directory: count x 48
bytes, a 32-byte name, six u16 of date and time, u32 size.
"""
import struct


class Entry:
    __slots__ = ("index", "offset", "size", "name")

    def __init__(self, index, offset, size, name):
        self.index, self.offset, self.size, self.name = index, offset, size, name


def read_afs(path):
    with open(path, "rb") as f:
        head = f.read(8)
        if head[:4] != b"AFS\0":
            raise ValueError(f"{path}: not an AFS archive")
        count = struct.unpack_from("<I", head, 4)[0]
        table = f.read(8 * (count + 1))
        pairs = [struct.unpack_from("<II", table, 8 * i) for i in range(count + 1)]
        names = [None] * count
        doff, dsize = pairs[count]
        if doff and dsize >= 48 * count:
            f.seek(doff)
            d = f.read(48 * count)
            for i in range(count):
                raw = d[48 * i:48 * i + 32].split(b"\0", 1)[0]
                try:
                    names[i] = raw.decode("ascii") or None
                except UnicodeDecodeError:
                    names[i] = None
    return [Entry(i, pairs[i][0], pairs[i][1], names[i]) for i in range(count)]


def read_entry(path, e):
    with open(path, "rb") as f:
        f.seek(e.offset)
        return f.read(e.size)
