"""Auto Modellista's LZ compression: the game's sub_000E59D0 (Xbox build),
in 16-bit little-endian words.

    loop:
      if no flag bits left: flags = next word, mask = 0x8000
      if flags & mask == 0: copy one word (a literal)
      else:
        w = next word; length = w >> 11; dist = w & 0x7FF
        if length == 0: length = next word
        if dist:        copy `length` words from `dist` words back (may overlap)
        elif length:    write `length` zero words
        else:           end of stream
      mask >>= 1
"""
import struct


def decompress(src, limit=64 << 20):
    """The decompressed bytes, or raise ValueError on a malformed stream."""
    n = len(src) & ~1
    words = struct.unpack_from("<%dH" % (n // 2), src)
    out = []
    i = 0
    mask = 0
    flags = 0
    try:
        while True:
            if mask == 0:
                flags = words[i]; i += 1
                mask = 0x8000
            if not (flags & mask):
                out.append(words[i]); i += 1
            else:
                w = words[i]; i += 1
                length, dist = w >> 11, w & 0x7FF
                if length == 0:
                    length = words[i]; i += 1
                if dist:
                    if dist > len(out):
                        raise ValueError("back-reference before the start")
                    start = len(out) - dist
                    for k in range(length):          # word by word: overlaps repeat
                        out.append(out[start + k])
                elif length:
                    out.extend([0] * length)
                else:
                    break
            mask >>= 1
            if len(out) > limit // 2:
                raise ValueError("output too large")
    except IndexError:
        raise ValueError("ran off the end of the input")
    return struct.pack("<%dH" % len(out), *out), i * 2
