"""Sony TIM2 images (the textures in Auto Modellista's archives).

File: "TIM2", version, alignment (0: 16-byte headers, 1: 128), picture count
(u16), 8 reserved bytes; then each picture: a header (total, CLUT and image
sizes, header size, CLUT colours, format, mip count, CLUT type, image type,
width, height, GS registers), the image, the CLUT.
Image types: 1 RGB16, 2 RGB24, 3 RGB32, 4 4-bit indexed, 5 8-bit indexed.
CLUT type: low bits 1/2/3 = 16/24/32-bit entries; bit 0x80 clear = CSM1,
where an 8-bit palette's entries come in blocks of 8 with the 2nd and 3rd of
every 4 blocks swapped. Alpha is PS2-scaled: 0x80 is opaque.
"""
import struct


class Picture:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def csm1_index(i):
    """A palette index -> where CSM1 stores it (its own inverse)."""
    return (i & ~0x18) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)


def parse(data, at=0):
    """The pictures of the TIM2 file starting at data[at]."""
    if data[at:at + 4] != b"TIM2":
        raise ValueError("not TIM2")
    align = data[at + 5]
    count = struct.unpack_from("<H", data, at + 6)[0]
    p = at + (128 if align == 1 else 16)
    pics = []
    for _ in range(count):
        total, clut_size, img_size, hdr_size, colors = struct.unpack_from("<IIIHH", data, p)
        pf, mips, clut_type, img_type = data[p + 16:p + 20]
        w, h = struct.unpack_from("<HH", data, p + 20)
        if not (0 < w <= 4096 and 0 < h <= 4096) or total < hdr_size or p + total > len(data):
            raise ValueError("bad picture header")
        img_at = p + hdr_size
        pics.append(Picture(width=w, height=h, img_type=img_type, clut_type=clut_type, colors=colors,
                            mips=mips, image=data[img_at:img_at + img_size],
                            clut=data[img_at + img_size:img_at + img_size + clut_size],
                            offset=p, total=total))
        p += total
    return pics


def palette_rgba(pic):
    """The CLUT as a list of (r, g, b, a) in index order (a as stored)."""
    ct = pic.clut_type & 0x3F
    n = pic.colors
    raw = []
    for i in range(n):
        if ct == 3:
            r, g, b, a = pic.clut[i * 4:i * 4 + 4]
        elif ct == 2:
            r, g, b = pic.clut[i * 3:i * 3 + 3]; a = 0x80
        elif ct == 1:
            v = struct.unpack_from("<H", pic.clut, i * 2)[0]
            r, g, b = (v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3
            a = 0x80 if v & 0x8000 else 0
        else:
            raise ValueError("CLUT type %d" % ct)
        raw.append((r, g, b, a))
    if n == 256 and not (pic.clut_type & 0x80):          # CSM1
        raw = [raw[csm1_index(i)] for i in range(256)]
    return raw


def indices(pic):
    """Per-pixel palette indices, row-major."""
    if pic.img_type == 5:
        return pic.image[:pic.width * pic.height]
    if pic.img_type == 4:
        out = bytearray(pic.width * pic.height)
        for i in range(len(out)):
            b = pic.image[i >> 1]
            out[i] = (b >> 4) if i & 1 else (b & 15)
        return bytes(out)
    raise ValueError("not indexed")


def rgba(pic):
    """The picture as RGBA bytes (alpha scaled 0x80 -> 0xFF)."""
    w, h = pic.width, pic.height
    out = bytearray(w * h * 4)
    if pic.img_type in (4, 5):
        pal = [(r, g, b, min(255, a * 2)) for r, g, b, a in palette_rgba(pic)]
        for i, k in enumerate(indices(pic)):
            out[i * 4:i * 4 + 4] = bytes(pal[k] if k < len(pal) else (0, 0, 0, 0))
    elif pic.img_type == 3:
        for i in range(w * h):
            r, g, b, a = pic.image[i * 4:i * 4 + 4]
            out[i * 4:i * 4 + 4] = bytes((r, g, b, min(255, a * 2)))
    elif pic.img_type == 2:
        for i in range(w * h):
            r, g, b = pic.image[i * 3:i * 3 + 3]
            out[i * 4:i * 4 + 4] = bytes((r, g, b, 255))
    elif pic.img_type == 1:
        for i in range(w * h):
            v = struct.unpack_from("<H", pic.image, i * 2)[0]
            out[i * 4:i * 4 + 4] = bytes(((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3,
                                          255 if v & 0x8000 else 0))
    else:
        raise ValueError("image type %d" % pic.img_type)
    return bytes(out)
