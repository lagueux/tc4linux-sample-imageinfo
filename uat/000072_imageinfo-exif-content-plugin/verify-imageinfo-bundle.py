#!/usr/bin/env python3
"""End-to-end UAT verifier for ImageInfo.tc4lplugin (Test ID 000072).

Verifies bundle layout/permissions/zero-symlinks/zero-stale-seals and speaks
the framed SDK 2 JSON wire protocol directly to Contents/Linux/ImageInfo across
all UAT fixture images. Uses Python standard library only.
"""

import base64
import json
import math
import os
import stat
import struct
import subprocess
import sys
from pathlib import Path

REFERENCE_DATE_UNIX_SECONDS = 978307200.0  # 2001-01-01T00:00:00Z
EXPECTED_PLUGIN_ID = "com.tc4linux.sample.imageinfo"
EXPECTED_FIELDS = [
    "imageinfo.dpi",
    "imageinfo.colorProfile",
    "imageinfo.cameraMake",
    "imageinfo.cameraModel",
    "imageinfo.lens",
    "imageinfo.dateTaken",
    "imageinfo.exposureTime",
    "imageinfo.aperture",
    "imageinfo.iso",
    "imageinfo.focalLength",
    "imageinfo.orientation",
    "imageinfo.megapixels",
]


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    print("RESULT: FAIL")
    sys.exit(1)


def check(cond: bool, msg: str) -> None:
    if not cond:
        fail(msg)


def verify_bundle_layout(bundle: Path) -> Path:
    check(bundle.exists(), f"bundle not found: {bundle}")
    check(not bundle.is_symlink(), f"bundle root must not be a symlink: {bundle}")
    check(bundle.is_dir(), f"bundle root is not a directory: {bundle}")

    found_files = set()
    for root, dirs, files in os.walk(bundle, followlinks=False):
        root_path = Path(root)
        for name in dirs + files:
            entry = root_path / name
            st = os.lstat(entry)
            mode = st.st_mode
            check(not stat.S_ISLNK(mode), f"symlink forbidden in bundle: {entry}")
            check(
                stat.S_ISREG(mode) or stat.S_ISDIR(mode),
                f"special file forbidden in bundle: {entry}",
            )
            if stat.S_ISREG(mode):
                found_files.add(entry.relative_to(bundle).as_posix())

    for forbidden in (
        "Contents/CHECKSUMS",
        "Contents/CHECKSUMS.minisig",
        "Contents/CHECKSUMS.tmp",
    ):
        check(forbidden not in found_files, f"stale or temporary seal file in bundle: {forbidden}")

    expected_files = {"Contents/Resources/manifest.json", "Contents/Linux/ImageInfo"}
    check(
        found_files == expected_files,
        f"unexpected bundle file set: got {sorted(found_files)}, expected {sorted(expected_files)}",
    )

    exe = bundle / "Contents/Linux/ImageInfo"
    exe_mode = stat.S_IMODE(os.lstat(exe).st_mode)
    check(exe_mode == 0o755, f"executable mode must be 0755, got {oct(exe_mode)}")

    manifest_path = bundle / "Contents/Resources/manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    check(manifest.get("id") == EXPECTED_PLUGIN_ID, f"unexpected manifest id: {manifest.get('id')}")
    check(manifest.get("types") == ["content"], f"unexpected manifest types: {manifest.get('types')}")
    check(manifest.get("executable") == "ImageInfo", f"unexpected executable: {manifest.get('executable')}")
    manifest_fields = manifest.get("fields", [])
    check(manifest_fields == EXPECTED_FIELDS, f"manifest fields mismatch: {manifest_fields}")
    check(all(f.startswith("imageinfo.") for f in manifest_fields), "non-imageinfo field in manifest")
    check(not any(f.startswith("img.") for f in manifest_fields), "img.* collision in manifest")
    return exe


class WireClient:
    def __init__(self, exe: Path) -> None:
        self.proc = subprocess.Popen(
            [str(exe)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self._next_id = 1

    def _read_exact(self, n: int) -> bytes:
        assert self.proc.stdout is not None
        buf = bytearray()
        while len(buf) < n:
            chunk = self.proc.stdout.read(n - len(buf))
            if not chunk:
                fail(f"unexpected EOF on plugin stdout (wanted {n} bytes, got {len(buf)})")
            buf.extend(chunk)
        return bytes(buf)

    def call(self, method: str, payload_obj=None):
        assert self.proc.stdin is not None
        req_id = self._next_id
        self._next_id += 1
        if payload_obj is None:
            payload_b64 = ""
        else:
            raw = json.dumps(payload_obj, separators=(",", ":")).encode("utf-8")
            payload_b64 = base64.b64encode(raw).decode("ascii")
        envelope = json.dumps(
            {"id": req_id, "method": method, "payload": payload_b64},
            separators=(",", ":"),
        ).encode("utf-8")
        frame = struct.pack(">I", len(envelope)) + envelope
        self.proc.stdin.write(frame)
        self.proc.stdin.flush()

        header = self._read_exact(4)
        (length,) = struct.unpack(">I", header)
        check(0 < length <= (64 << 20), f"invalid response frame length: {length}")
        body = self._read_exact(length)
        resp = json.loads(body.decode("utf-8"))
        check(resp.get("id") == req_id, f"response id mismatch: {resp.get('id')} != {req_id}")
        check("error" not in resp, f"unexpected wire error for {method}: {resp.get('error')}")
        check(resp.get("isFinal", True) is True, f"expected final response for {method}")
        if "payload" not in resp:
            return None
        decoded = base64.b64decode(resp["payload"].encode("ascii"))
        if not decoded:
            return None
        return json.loads(decoded.decode("utf-8"))

    def value(self, field: str, path: Path):
        return self.call("content.value", {"field": field, "path": str(path.resolve())})

    def close(self) -> None:
        assert self.proc.stdin is not None
        self.proc.stdin.close()
        rc = self.proc.wait(timeout=5)
        check(rc == 0, f"plugin process exited with code {rc}")


def approx(actual: float, expected: float, tol: float = 1e-3) -> bool:
    return math.isfinite(actual) and abs(actual - expected) <= tol


def main() -> int:
    default_bundle = Path.home() / "Developer/tc4/tc4linux-plugins-uat/ImageInfo.tc4lplugin"
    bundle = Path(sys.argv[1]) if len(sys.argv) > 1 else default_bundle
    images_dir = Path(__file__).resolve().parent / "images"

    exe = verify_bundle_layout(bundle)
    print(f"OK: bundle layout verified at {bundle}")

    client = WireClient(exe)
    try:
        # 1. hello handshake
        hello = client.call(
            "hello",
            {
                "hostVersion": "1.0.0",
                "minimumSDKVersion": 2,
                "sdkVersion": 2,
                "services": 3,
            },
        )
        check(hello is not None, "hello returned empty payload")
        check(hello.get("id") == EXPECTED_PLUGIN_ID, f"hello id mismatch: {hello}")
        check(hello.get("sdkVersion") == 2, f"hello sdkVersion mismatch: {hello}")
        print("OK: SDK 2 hello handshake succeeded")

        # 2. content.fields namespace collision check
        fields_resp = client.call("content.fields")
        check(fields_resp is not None and "fields" in fields_resp, "missing fields payload")
        wire_ids = [f["id"] for f in fields_resp["fields"]]
        check(len(wire_ids) == 12, f"expected 12 fields, got {len(wire_ids)}")
        check(len(set(wire_ids)) == 12, f"duplicate field IDs: {wire_ids}")
        check(wire_ids == EXPECTED_FIELDS, f"field IDs mismatch: {wire_ids}")
        check(all(fid.startswith("imageinfo.") for fid in wire_ids), "non-imageinfo field returned")
        check(not any(fid.startswith("img.") for fid in wire_ids), "img.* collision returned")
        print("OK: content.fields returned 12 imageinfo.* fields and 0 img.* IDs")

        # 3. exif-full.jpg: all 12 fields populated
        exif_full = images_dir / "exif-full.jpg"
        v = client.value("imageinfo.dpi", exif_full)
        check(v == {"kind": "number", "number": 300}, f"exif-full dpi: {v}")
        v = client.value("imageinfo.colorProfile", exif_full)
        check(v == {"kind": "text", "text": "sRGB built-in"}, f"exif-full colorProfile: {v}")
        v = client.value("imageinfo.cameraMake", exif_full)
        check(v == {"kind": "text", "text": "TC4 UAT Camera"}, f"exif-full cameraMake: {v}")
        v = client.value("imageinfo.cameraModel", exif_full)
        check(v == {"kind": "text", "text": "Model X1"}, f"exif-full cameraModel: {v}")
        v = client.value("imageinfo.lens", exif_full)
        check(v == {"kind": "text", "text": "UAT 35mm F1.8"}, f"exif-full lens: {v}")
        v = client.value("imageinfo.dateTaken", exif_full)
        check(v is not None and v.get("kind") == "date", f"exif-full dateTaken: {v}")
        unix_ts = v["date"] + REFERENCE_DATE_UNIX_SECONDS
        check(approx(unix_ts, 1715949005.0, 1e-3), f"exif-full dateTaken unix={unix_ts}")
        v = client.value("imageinfo.exposureTime", exif_full)
        check(
            v is not None and v.get("kind") == "decimal" and approx(v["decimal"], 0.004, 1e-6) and v.get("display") == "1/250 s",
            f"exif-full exposureTime: {v}",
        )
        v = client.value("imageinfo.aperture", exif_full)
        check(
            v is not None and v.get("kind") == "decimal" and approx(v["decimal"], 2.8, 1e-3) and v.get("display") == "f/2.8",
            f"exif-full aperture: {v}",
        )
        v = client.value("imageinfo.iso", exif_full)
        check(v == {"kind": "number", "number": 400}, f"exif-full iso: {v}")
        v = client.value("imageinfo.focalLength", exif_full)
        check(
            v is not None and v.get("kind") == "decimal" and approx(v["decimal"], 35.0, 1e-3) and v.get("display") == "35 mm",
            f"exif-full focalLength: {v}",
        )
        v = client.value("imageinfo.orientation", exif_full)
        check(v == {"kind": "text", "text": "Landscape"}, f"exif-full orientation: {v}")
        v = client.value("imageinfo.megapixels", exif_full)
        check(
            v is not None and v.get("kind") == "decimal" and approx(v["decimal"], 0.003072, 1e-6) and v.get("display") == "0.0 MP",
            f"exif-full megapixels: {v}",
        )
        print("OK: exif-full.jpg verified across all 12 fields")

        # 4. portrait-rot90.jpg: Orientation=6 flips 64x48 sensor to Portrait
        rot90 = images_dir / "portrait-rot90.jpg"
        v = client.value("imageinfo.orientation", rot90)
        check(v == {"kind": "text", "text": "Portrait"}, f"portrait-rot90 orientation: {v}")
        print("OK: portrait-rot90.jpg verified (EXIF Orientation=6 -> Portrait)")

        # 5. pre1970-date.jpg: negative Unix timestamp
        pre1970 = images_dir / "pre1970-date.jpg"
        v = client.value("imageinfo.dateTaken", pre1970)
        check(v is not None and v.get("kind") == "date", f"pre1970 dateTaken: {v}")
        pre1970_unix = v["date"] + REFERENCE_DATE_UNIX_SECONDS
        check(pre1970_unix < 0.0 and approx(pre1970_unix, -140441104.0, 1e-3), f"pre1970 unix={pre1970_unix}")
        v = client.value("imageinfo.orientation", pre1970)
        check(v == {"kind": "text", "text": "Square"}, f"pre1970 orientation: {v}")
        print("OK: pre1970-date.jpg verified (negative Unix timestamp -140441104.0)")

        # 6. png-dpi-icc.png: pHYs 300 DPI, ICC profile, 12.2 MP numeric decimal
        png_img = images_dir / "png-dpi-icc.png"
        v = client.value("imageinfo.dpi", png_img)
        check(v == {"kind": "number", "number": 300}, f"png-dpi-icc dpi: {v}")
        v = client.value("imageinfo.colorProfile", png_img)
        check(v == {"kind": "text", "text": "sRGB built-in"}, f"png-dpi-icc colorProfile: {v}")
        v = client.value("imageinfo.orientation", png_img)
        check(v == {"kind": "text", "text": "Landscape"}, f"png-dpi-icc orientation: {v}")
        v = client.value("imageinfo.megapixels", png_img)
        check(
            v is not None and v.get("kind") == "decimal" and approx(v["decimal"], 12.192768, 1e-5) and v.get("display") == "12.2 MP",
            f"png-dpi-icc megapixels: {v}",
        )
        for exif_only in ("imageinfo.cameraMake", "imageinfo.iso", "imageinfo.dateTaken"):
            check(client.value(exif_only, png_img) is None, f"png-dpi-icc {exif_only} should be blank")
        print("OK: png-dpi-icc.png verified (DPI 300, ICC sRGB built-in, 12.2 MP)")

        # 7. xmp-custom.jpg: custom XMP namespace parses cleanly
        xmp_img = images_dir / "xmp-custom.jpg"
        v = client.value("imageinfo.cameraMake", xmp_img)
        check(v == {"kind": "text", "text": "TC4 UAT Camera"}, f"xmp-custom cameraMake: {v}")
        v = client.value("imageinfo.orientation", xmp_img)
        check(v == {"kind": "text", "text": "Square"}, f"xmp-custom orientation: {v}")
        print("OK: xmp-custom.jpg verified")

        # 8. Hostile / non-image files return blank (never wire error)
        for bad_name in ("corrupt.jpg", "not-an-image.txt"):
            bad_path = images_dir / bad_name
            for fid in EXPECTED_FIELDS:
                val = client.value(fid, bad_path)
                check(val is None, f"{bad_name} {fid} should be blank, got {val}")
        print("OK: corrupt.jpg and not-an-image.txt returned blank across all 12 fields")

        # 9. Unknown / built-in img.* field IDs return blank (never wire error)
        for unknown_id in ("img.width", "img.dpi", "imageinfo.bogus"):
            val = client.value(unknown_id, exif_full)
            check(val is None, f"unknown field {unknown_id} should be blank, got {val}")
        print("OK: unknown and img.* field IDs returned blank without error")
    finally:
        client.close()

    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
