"""Adapt a desktop replay or collected UWP result for the synthetic FIFO case."""

import argparse
import hashlib
import json
import math
import os
import struct
import subprocess
import sys
from pathlib import Path

PROFILE = b"rsx-fifo-reference-v1\n"


def run_desktop(backend, case_args, artifact):
    if not (sys.platform.startswith("linux") or os.name == "nt"):
        raise ValueError("isolated configuration is only supported on desktop Linux/Windows")
    exe_name = os.environ.get(f"RSX_PARITY_{backend.upper()}_EXE")
    if not exe_name or not Path(exe_name).is_absolute():
        raise ValueError(f"set RSX_PARITY_{backend.upper()}_EXE to the absolute diagnostic executable path")
    executable = Path(exe_name).resolve(strict=True)
    if not executable.is_file() or (executable.parent / "portable").exists():
        raise ValueError("the executable must be a file, without an adjacent portable configuration")
    if artifact.exists():
        raise ValueError("refusing to overwrite the FIFO artifact")
    env = dict(os.environ)
    if os.name == "nt":
        # fs::get_config_dir takes the parent portion of this string.
        env["RPCS3_CONFIG_DIR"] = str(Path(env["RPCS3_CONFIG_DIR"]).resolve()) + os.sep
    timeout = float(env.get("RSX_PARITY_CHILD_TIMEOUT", "175"))
    if not math.isfinite(timeout) or timeout <= 0:
        raise ValueError("invalid RPCS3 process timeout")
    subprocess.run([str(executable), "--no-gui", *case_args,
                    "--rsx-parity-output", str(artifact), "--rsx-parity-renderer", backend],
                   check=True, env=env, stdin=subprocess.DEVNULL, timeout=timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=("vulkan", "d3d12"), required=True)
    parser.add_argument("--case", choices=("fifo-reference",), required=True)
    for name in ("stream", "guest", "profile", "output"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    args = parser.parse_args()
    try:
        inputs = {key: getattr(args, key).read_bytes() for key in ("stream", "guest", "profile")}
        if len(inputs["stream"]) != 8 or inputs["guest"] or inputs["profile"] != PROFILE:
            raise ValueError("expected two little-endian u32 references, empty guest memory, and fifo v1 profile")
        first, final = struct.unpack("<II", inputs["stream"])
        if first == final or final == 0xFFFFFFFF:
            raise ValueError("references must differ, and final must not equal the initialized sentinel")
        output = args.output.resolve()
        if output.exists():
            raise ValueError("refusing to overwrite the result manifest")
        artifact = output.parent / "fifo-reference.bin"
        collected = os.environ.get("RSX_PARITY_UWP_COLLECTED_DIR") if args.backend == "d3d12" else None
        if collected:
            root = Path(collected)
            if not root.is_absolute():
                raise ValueError("set RSX_PARITY_UWP_COLLECTED_DIR to an absolute result directory")
            if (root / "active.bin").read_bytes() != inputs["stream"]:
                raise ValueError("collected UWP request does not match the supplied stream")
            status = (root / "status.txt").read_bytes()
            if status != b"ok\n":
                raise ValueError(f"UWP diagnostic failed: {status[:128]!r}")
            raw = (root / "fifo-reference.bin").read_bytes()
            if raw != struct.pack("<I", final):
                raise ValueError("collected UWP result does not match the expected final reference")
            with artifact.open("xb") as file:
                file.write(raw)
        else:
            run_desktop(args.backend, ("--rsx-parity-fifo", f"{first},{final}"), artifact)
        if artifact.read_bytes() != struct.pack("<I", final):
            raise ValueError("RSX FIFO reference did not match the expected final value")
        manifest = {
            "schema": 1, "case": args.case, "backend": args.backend,
            **{f"{key}_sha256": hashlib.sha256(data).hexdigest() for key, data in inputs.items()},
            "artifacts": {"fifo_reference": {"file": artifact.name, "kind": "report",
                                            "dtype": "u32le", "shape": [1]}},
        }
        with output.open("x", encoding="utf-8") as file:
            file.write(json.dumps(manifest, indent=2) + "\n")
        return 0
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"RSX parity FIFO adapter: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
