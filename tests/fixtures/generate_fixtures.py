#!/usr/bin/env python3
"""Regenerate the synthetic test fixtures (MIT, no personal data).

Run manually from the repository root:  python3 -I tests/fixtures/generate_fixtures.py
Requires Pillow (with ImageCms). CI never runs this; the outputs are committed.
"""

import io
import random
import struct
import sys
from pathlib import Path

from PIL import Image, ImageCms, TiffImagePlugin
from PIL.PngImagePlugin import PngInfo

OUT = Path(__file__).resolve().parent

EXIF_IFD = 0x8769


def rational(num, den):
    return TiffImagePlugin.IFDRational(num, den)


def photo_orient6():
    """64x48 stored (landscape) with EXIF Orientation 6 -> renders 48x64 portrait."""
    img = Image.new("RGB", (64, 48), (40, 90, 160))
    exif = Image.Exif()
    exif[0x010F] = "TC4 Sample"           # Make
    exif[0x0110] = "ImageInfo Cam 1"      # Model
    exif[0x0112] = 6                      # Orientation
    exif[0x011A] = rational(300, 1)       # XResolution
    exif[0x011B] = rational(300, 1)       # YResolution
    exif[0x0128] = 2                      # ResolutionUnit = inch
    ifd = exif.get_ifd(EXIF_IFD)
    ifd[0x829A] = rational(1, 250)        # ExposureTime
    ifd[0x829D] = rational(28, 10)        # FNumber
    ifd[0x8827] = 400                     # ISOSpeedRatings
    ifd[0x9003] = "2024:05:17 14:30:05"   # DateTimeOriginal
    ifd[0x9291] = "25"                    # SubSecTimeOriginal
    ifd[0x9011] = "+02:00"                # OffsetTimeOriginal
    ifd[0x920A] = rational(50, 1)         # FocalLength
    ifd[0xA434] = "TC4 24-70mm F2.8"      # LensModel
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=80, exif=exif.tobytes())
    return buf.getvalue()


def photo_jfif_dpcm():
    """32x32, no EXIF; JFIF APP0 patched to units=2 (dots/cm), density 118 -> ~300 dpi."""
    img = Image.new("RGB", (32, 32), (200, 120, 40))
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=80, dpi=(300, 300))
    data = bytearray(buf.getvalue())
    assert data[0:2] == b"\xff\xd8" and data[2:4] == b"\xff\xe0" and data[6:11] == b"JFIF\x00"
    data[13] = 2                                   # units: dots per cm
    data[14:16] = struct.pack(">H", 118)           # Xdensity
    data[16:18] = struct.pack(">H", 118)           # Ydensity
    return bytes(data)


def srgb_profile_bytes():
    return ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()


def scan_png():
    """1-bit 4032x3024 (12.19 MP), pHYs 300 dpi, iCCP 'sRGB built-in'."""
    img = Image.new("1", (4032, 3024), 0)
    buf = io.BytesIO()
    img.save(buf, "PNG", dpi=(300, 300), icc_profile=srgb_profile_bytes(), optimize=True)
    return buf.getvalue()


def srgb_chunk_png():
    img = Image.new("RGB", (8, 8), (10, 200, 30))
    info = PngInfo()
    info.add(b"sRGB", b"\x00")
    buf = io.BytesIO()
    img.save(buf, "PNG", pnginfo=info)
    return buf.getvalue()


def xmp_custom_ns():
    """16x16 with EXIF Make and an XMP packet using a custom namespace."""
    img = Image.new("RGB", (16, 16), (120, 120, 120))
    exif = Image.Exif()
    exif[0x010F] = "TC4 Sample"
    xmp = (
        b'<?xpacket begin="\xef\xbb\xbf" id="W5M0MpCehiHzreSzNTczkc9d"?>'
        b'<x:xmpmeta xmlns:x="adobe:ns:meta/">'
        b'<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
        b'<rdf:Description rdf:about="" '
        b'xmlns:tc4s="https://example.invalid/tc4sample/1.0/" '
        b'xmlns:dc="http://purl.org/dc/elements/1.1/" tc4s:Note="fixture">'
        b"<dc:creator><rdf:Seq><rdf:li>TC4 Sample</rdf:li></rdf:Seq></dc:creator>"
        b"</rdf:Description></rdf:RDF></x:xmpmeta>"
        b'<?xpacket end="w"?>'
    )
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=80, exif=exif.tobytes(), xmp=xmp)
    data = buf.getvalue()
    assert b"tc4sample" in data, "Pillow did not embed the XMP packet"
    return data


def main():
    photo = photo_orient6()
    garbage = bytes(random.Random(1234).getrandbits(8) for _ in range(512))
    assert garbage[:2] != b"\xff\xd8"
    files = {
        "photo-orient6.jpg": photo,
        "photo-jfif-dpcm.jpg": photo_jfif_dpcm(),
        "scan-4032x3024.png": scan_png(),
        "srgb-chunk.png": srgb_chunk_png(),
        "xmp-custom-ns.jpg": xmp_custom_ns(),
        "truncated.jpg": photo[:24],
        "garbage.jpg": garbage,
        "not-an-image.txt": b"This is a plain text file, not an image.\n",
    }
    for name, data in files.items():
        (OUT / name).write_bytes(data)
        print(f"{name}: {len(data)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
