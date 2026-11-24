"""Writes uncompressed A8R8G8B8 DDS textures with a full mip chain and computes the hash Remix gives each one.

Images are numpy arrays of shape (height, width, 4), uint8, channels R, G, B, A. Width and height are powers of two.
The Remix texture hash is XXH3-64 over mip 0 as the D3D9 texture holds it: rows of B, G, R, A bytes, no padding.
"""

import struct

import numpy as np
import xxhash

DDSD_CAPS = 0x1
DDSD_HEIGHT = 0x2
DDSD_WIDTH = 0x4
DDSD_PITCH = 0x8
DDSD_PIXELFORMAT = 0x1000
DDSD_MIPMAPCOUNT = 0x20000
DDPF_ALPHAPIXELS = 0x1
DDPF_RGB = 0x40
DDSCAPS_COMPLEX = 0x8
DDSCAPS_TEXTURE = 0x1000
DDSCAPS_MIPMAP = 0x400000


def bgra(image: np.ndarray) -> bytes:
    return np.ascontiguousarray(image[:, :, [2, 1, 0, 3]]).tobytes()


def mip_chain(image: np.ndarray) -> list:
    """Mip 0 down to 1x1, each a 2x2 box filter of the one above (in the stored values, as most tools do)."""
    mips = [image]
    cur = image.astype(np.float64)
    while cur.shape[0] > 1 or cur.shape[1] > 1:
        h, w = cur.shape[:2]
        if h > 1:
            cur = (cur[0::2] + cur[1::2]) / 2
        if w > 1:
            cur = (cur[:, 0::2] + cur[:, 1::2]) / 2
        mips.append(np.clip(np.floor(cur + 0.5), 0, 255).astype(np.uint8))
    return mips


def remix_hash(image: np.ndarray) -> int:
    return xxhash.xxh3_64_intdigest(bgra(image))


def tag(image: np.ndarray, tag_id: int) -> np.ndarray:
    """Writes a unique tag into the alpha of the two top-left texels (values 128..255), so textures with the same
    color still hash differently."""
    out = image.copy()
    out[0, 0, 3] = 255 - (tag_id % 128)
    out[0, 1 if out.shape[1] > 1 else 0, 3] = 255 - ((tag_id // 128) % 128)
    return out


def dds_bytes(image: np.ndarray) -> bytes:
    h, w = image.shape[:2]
    if w & (w - 1) or h & (h - 1):
        raise ValueError("DDS size must be a power of two")
    mips = mip_chain(image)
    header = struct.pack("<4sIIIIIII44x", b"DDS ", 124,
                         DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT,
                         h, w, w * 4, 0, len(mips))
    header += struct.pack("<IIIIIIII", 32, DDPF_RGB | DDPF_ALPHAPIXELS, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF,
                          0xFF000000)
    header += struct.pack("<IIII4x", DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX, 0, 0, 0)
    return header + b"".join(bgra(m) for m in mips)


def parse_header(data: bytes) -> dict:
    """The fields of a DDS header this writer sets (the self test reads its own files back)."""
    magic, size, flags, h, w, pitch, depth, mips = struct.unpack_from("<4sIIIIIII", data, 0)
    pf_size, pf_flags, fourcc, bits, rm, gm, bm, am = struct.unpack_from("<IIIIIIII", data, 76)
    caps = struct.unpack_from("<I", data, 108)[0]
    return {"magic": magic, "size": size, "flags": flags, "height": h, "width": w, "pitch": pitch, "mips": mips,
            "pf_size": pf_size, "pf_flags": pf_flags, "fourcc": fourcc, "bits": bits,
            "masks": (rm, gm, bm, am), "caps": caps}


def solid(width: int, height: int, rgb_codes, alpha: int = 255) -> np.ndarray:
    img = np.empty((height, width, 4), dtype=np.uint8)
    img[:, :, 0:3] = rgb_codes
    img[:, :, 3] = alpha
    return img
