"""Prepare or collect the single-sample, pitched RSX surface-clear case."""

import argparse
import hashlib
import io
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

from rsx_parity_fifo_adapter import run_desktop
from rsx_parity_surface import export_surface

PROFILE = b"rsx-pitched-clear-v1\n"
EXTENT = 16
PITCH = 128
LOGICAL_ROW_BYTES = EXTENT * 4
PLANE_BYTES = EXTENT * PITCH
COLOR_OFFSET = 0x10000
ZETA_OFFSET = 0x20000
FIFO_REFERENCE = 0x23571234


def write_new(path, data):
    with path.open("xb") as file:
        file.write(data)


def prepare(root, variant):
    root.mkdir()
    # Depth endpoints have an exact Z24 encoding; color channels and stencil
    # are deliberately different. Both surfaces contain nonzero initial data.
    color, zeta = ((0x5AC932E7, 0x00000069), (0xB7216D43, 0xFFFFFF37))[variant]
    stream = struct.pack("<II", color, zeta)
    guest = bytes((19 + i * 29 + (i // PITCH) * 7) % 256 for i in range(2 * PLANE_BYTES))
    for name, data in (("stream", stream), ("guest", guest), ("profile", PROFILE),
                       ("request.bin", stream + guest)):
        write_new(root / name, data)


def describe(output, raw, expected_stream, guest):
    if len(raw) != 2 * PLANE_BYTES + 8:
        raise ValueError("invalid size for the pitched-clear readback")
    ref, zpass = struct.unpack_from("<II", raw, 2 * PLANE_BYTES)
    argb, zeta = struct.unpack("<II", expected_stream)
    artifacts = {}
    violations = {}
    surfaces = (raw[:PLANE_BYTES], raw[PLANE_BYTES:2 * PLANE_BYTES])
    expected = (argb.to_bytes(4, "big"), zeta.to_bytes(4, "big"))
    names = ("color", "zeta")
    for n, source, want, offset, initial in zip(
            names, surfaces, expected, (COLOR_OFFSET, ZETA_OFFSET),
            (guest[:PLANE_BYTES], guest[PLANE_BYTES:])):
        for y in range(EXTENT):
            i = y * PITCH
            if source[i:i + LOGICAL_ROW_BYTES] != want * EXTENT:
                violations.setdefault(n + "_clear", f"first unexpected logical row: {y}")
            if source[i + LOGICAL_ROW_BYTES:i + PITCH] != initial[i + LOGICAL_ROW_BYTES:i + PITCH]:
                violations.setdefault(n + "_padding", f"first modified guest pitch gap: {y}")
        filename = f"guest-{n}.bin"
        write_new(output / filename, source)
        artifacts[f"guest_{n}"] = {"file": filename, "kind": "guest_memory",
                                  "dtype": "u8", "shape": [PLANE_BYTES], "offset": offset}

    common = {"extent": [EXTENT, EXTENT], "resolve": "single_sample"}
    artifacts["color0"] = export_surface(
        io.BytesIO(surfaces[0]), output, "color0", kind="color", dtype="u8",
        row_pitch=PITCH, surface_format="argb8", axes=["y", "x", "channel"],
        shape=[EXTENT, EXTENT, 4], **common)
    depth = bytearray()
    stencil = bytearray()
    for y in range(EXTENT):
        for word, in struct.iter_unpack(">I", surfaces[1][y * PITCH:y * PITCH + LOGICAL_ROW_BYTES]):
            depth += struct.pack("<I", word >> 8)
            stencil.append(word & 0xff)
    for kind, data, fmt, dtype, row_pitch in (
        ("depth", depth, "z24_unorm_bits", "u32le", EXTENT * 4),
        ("stencil", stencil, "s8_uint", "u8", EXTENT),
    ):
        artifacts[kind] = export_surface(
            io.BytesIO(data), output, kind, kind=kind, dtype=dtype,
            row_pitch=row_pitch, surface_format=fmt, axes=["y", "x"],
            shape=[EXTENT, EXTENT], **common)

    for name, value, want in (("fifo_reference", ref, FIFO_REFERENCE), ("zpass_no_draw", zpass, 0)):
        filename = name + ".bin"
        write_new(output / filename, struct.pack("<I", value))
        artifacts[name] = {"file": filename, "kind": "report", "dtype": "u32le", "shape": [1]}
        if value != want:
            violations[name] = f"expected {want:#x}, got {value:#x}"
    return artifacts, violations


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepare", type=Path, help="Create inputs in a new directory, without replaying")
    parser.add_argument("--variant", type=int, choices=(0, 1), default=0)
    parser.add_argument("--backend", choices=("vulkan", "d3d12"))
    parser.add_argument("--case", choices=("pitched-clear",))
    for name in ("stream", "guest", "profile", "output"):
        parser.add_argument(f"--{name}", type=Path)
    args = parser.parse_args()
    try:
        if args.prepare is not None:
            if any(getattr(args, k) for k in ("backend", "case", "stream", "guest", "profile", "output")):
                parser.error("--prepare cannot be combined with replay options")
            prepare(args.prepare, args.variant)
            return 0
        if not all(getattr(args, k) for k in ("backend", "case", "stream", "guest", "profile", "output")):
            parser.error("replay requires backend, case, stream, guest, profile and output")
        inputs = {key: getattr(args, key).read_bytes() for key in ("stream", "guest", "profile")}
        stream, guest = inputs["stream"], inputs["guest"]
        if len(stream) != 8 or len(guest) != 2 * PLANE_BYTES or inputs["profile"] != PROFILE:
            raise ValueError("invalid pitched-clear stream, guest snapshot or profile")
        manifest = args.output.resolve()
        if manifest.exists():
            raise ValueError("refusing to overwrite the run manifest")
        request = stream + guest
        collected = os.environ.get("RSX_PARITY_UWP_COLLECTED_DIR") if args.backend == "d3d12" else None
        if collected:
            root = Path(collected)
            if not root.is_absolute() or (root / "active.bin").read_bytes() != request:
                raise ValueError("UWP result directory must be absolute and contain this exact request")
            status = (root / "status.txt").read_bytes()
            if status != b"ok\n":
                raise ValueError(f"UWP diagnostic capture failed: {status[:128]!r}")
            raw = (root / "pitched-clear.bin").read_bytes()
        else:
            path = manifest.parent / "pitched-clear-request.bin"
            result = manifest.parent / "pitched-clear-raw.bin"
            write_new(path, request)
            run_desktop(args.backend, ("--rsx-parity-clear", str(path)), result)
            raw = result.read_bytes()
        artifacts, violations = describe(manifest.parent, raw, stream, guest)
        result = {"schema": 1, "case": args.case, "backend": args.backend, "artifacts": artifacts,
                  **{f"{key}_sha256": hashlib.sha256(data).hexdigest() for key, data in inputs.items()}}
        if violations:
            result["violations"] = violations
        write_new(manifest, (json.dumps(result, indent=2) + "\n").encode())
        return 0
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"rsx parity clear adapter: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
