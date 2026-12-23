"""Compare canonical outputs of a common synthetic RSX replay.

This checks artifacts; it does not boot RPCS3 or implement a GPU readback path.
"""

import argparse
import hashlib
import json
import math
import re
import struct
import sys
from pathlib import Path, PurePosixPath

KINDS = {"color", "depth", "stencil", "guest_memory", "report"}
FORMATS = {
    "u8": ("B", 1), "u16le": ("H", 2), "u32le": ("I", 4), "u64le": ("Q", 8),
    "s8": ("b", 1), "s16le": ("h", 2), "s32le": ("i", 4), "s64le": ("q", 8),
    "f16le": ("e", 2), "f32le": ("f", 4), "f64le": ("d", 8),
}
REQUIRED_TOP = {"schema", "case", "backend", "stream_sha256", "guest_sha256", "profile_sha256", "artifacts"}
NAME = re.compile(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]*\Z")
HASH = re.compile(r"[0-9a-f]{64}\Z")


def unique_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def no_constant(value):
    raise ValueError(f"invalid constant in JSON: {value}")


def load_json(path):
    with path.open(encoding="utf-8") as file:
        return json.load(file, object_pairs_hook=unique_keys, parse_constant=no_constant)


def load_run(path, backend):
    data = load_json(path)
    if (not isinstance(data, dict) or not REQUIRED_TOP.issubset(data)
            or set(data) - REQUIRED_TOP - {"uncaptured", "violations"}
            or type(data["schema"]) is not int or data["schema"] != 1):
        raise ValueError(f"{path}: invalid run keys/schema")
    if data["backend"] != backend or not isinstance(data["case"], str) or not NAME.fullmatch(data["case"]):
        raise ValueError(f"{path}: expected a named {backend} run")
    for label in ("stream_sha256", "guest_sha256", "profile_sha256"):
        if not isinstance(data[label], str) or not HASH.fullmatch(data[label]):
            raise ValueError(f"{path}: invalid {label}")
    if not isinstance(data["artifacts"], dict):
        raise ValueError(f"{path}: no artifacts")
    root = path.resolve().parent
    artifacts = {}
    for name, artifact in data["artifacts"].items():
        if not NAME.fullmatch(name):
            raise ValueError(f"{path}: invalid artifact name: {name!r}")
        artifacts[name] = (root, parse_artifact(name, artifact))
    uncaptured = data.get("uncaptured", {})
    if (not isinstance(uncaptured, dict) or set(uncaptured) & set(artifacts)
            or any(not NAME.fullmatch(n) or not isinstance(reason, str) or not reason.strip()
                   for n, reason in uncaptured.items())):
        raise ValueError(f"{path}: invalid uncaptured artifacts")
    if not artifacts and not uncaptured:
        raise ValueError(f"{path}: no captured or explicitly uncaptured artifacts")
    violations = data.get("violations", {})
    if (not isinstance(violations, dict)
            or any(not NAME.fullmatch(n) or not isinstance(reason, str) or not reason.strip()
                   for n, reason in violations.items())):
        raise ValueError(f"{path}: invalid declared contract violations")
    data["violations"] = violations
    data["uncaptured"] = uncaptured
    data["artifacts"] = artifacts
    return data


def parse_surface(name, surface, shape):
    if not isinstance(surface, dict) or set(surface) != {"format", "extent", "axes", "resolve"}:
        raise ValueError(f"{name}: invalid surface metadata")
    fmt, extent, axes, resolve = (surface[k] for k in ("format", "extent", "axes", "resolve"))
    if (not isinstance(fmt, str) or not NAME.fullmatch(fmt)
            or len(shape) < 2
            or not isinstance(extent, list) or any(type(n) is not int for n in extent)
            or extent != [shape[1], shape[0]]
            or axes not in (["y", "x"], ["y", "x", "channel"], ["y", "x", "sample"],
                            ["y", "x", "sample", "channel"])
            or len(axes) != len(shape)
            or not isinstance(resolve, str)
            or resolve not in {"single_sample", "unresolved", "sample_zero", "average", "min", "max"}
            or (("sample" in axes) != (resolve == "unresolved"))):
        raise ValueError(f"{name}: invalid surface encoding, extent, axes or resolve")


def parse_artifact(name, desc):
    if not NAME.fullmatch(name) or not isinstance(desc, dict):
        raise ValueError(f"{name}: invalid artifact metadata")
    allowed = {"file", "kind", "dtype", "shape", "offset", "abs_tol", "rel_tol", "surface"}
    if not {"file", "kind", "dtype", "shape"}.issubset(desc) or not set(desc).issubset(allowed):
        raise ValueError(f"{name}: invalid artifact fields")
    kind, dtype, shape = desc["kind"], desc["dtype"], desc["shape"]
    if not isinstance(kind, str) or kind not in KINDS or not isinstance(dtype, str) or dtype not in FORMATS:
        raise ValueError(f"{name}: unsupported kind/dtype")
    if not isinstance(shape, list) or not 1 <= len(shape) <= 5 or any(type(n) is not int or n <= 0 for n in shape):
        raise ValueError(f"{name}: expected positive dimensions")
    if kind in {"color", "depth", "stencil"}:
        parse_surface(name, desc.get("surface"), shape)
    elif "surface" in desc:
        raise ValueError(f"{name}: surface metadata is only valid for surface planes")
    if kind in {"guest_memory", "report", "stencil"} and dtype.startswith("f"):
        raise ValueError(f"{name}: {kind} must use an exact integer representation")
    if kind == "guest_memory":
        offset = desc.get("offset")
        if type(offset) is not int or offset < 0 or offset + math.prod(shape) > 2**32 or dtype != "u8" or len(shape) != 1:
            raise ValueError(f"{name}: invalid RSX guest byte range")
    elif "offset" in desc:
        raise ValueError(f"{name}: guest offset is only valid for guest_memory")
    if dtype.startswith("f"):
        for key in ("abs_tol", "rel_tol"):
            val = desc.get(key)
            if type(val) not in (float, int) or not math.isfinite(val) or val < 0:
                raise ValueError(f"{name}: specify finite nonnegative {key} for floats")
    elif "abs_tol" in desc or "rel_tol" in desc:
        raise ValueError(f"{name}: integers are compared exactly")
    filename = desc["file"]
    if not isinstance(filename, str) or ":" in filename or "\\" in filename or not filename:
        raise ValueError(f"{name}: invalid filename")
    rel = PurePosixPath(filename)
    if rel.is_absolute() or ".." in rel.parts or not rel.parts:
        raise ValueError(f"{name}: artifact must be relative to the manifest")
    return desc


def file_for(root, desc, size):
    path = (root / desc["file"]).resolve(strict=True)
    if not path.is_relative_to(root) or not path.is_file():
        raise ValueError(f"artifact outside run directory or not a file: {desc['file']}")
    actual = path.stat().st_size
    if actual != size:
        raise ValueError(f"{desc['file']}: expected {size} bytes, got {actual}")
    return path


def coordinate(index, shape):
    coords = []
    for extent in reversed(shape):
        index, remainder = divmod(index, extent)
        coords.append(remainder)
    return coords[::-1]


def json_number(value):
    return value if not isinstance(value, float) or math.isfinite(value) else str(value)


def compare_artifact(name, lhs, rhs, limit):
    root_a, a = lhs
    root_b, b = rhs
    if {k: v for k, v in a.items() if k != "file"} != {k: v for k, v in b.items() if k != "file"}:
        return {"name": name, "status": "incompatible_metadata"}
    code, width = FORMATS[a["dtype"]]
    shape = a["shape"]
    count = math.prod(shape)
    size = width * count
    path_a, path_b = file_for(root_a, a, size), file_for(root_b, b, size)
    is_float = a["dtype"].startswith("f")
    samples = []
    different = nonfinite = 0
    max_abs_delta = 0.0
    hashes = [hashlib.sha256(), hashlib.sha256()]
    with path_a.open("rb") as fa, path_b.open("rb") as fb:
        for first in range(0, count, 8192):
            block_bytes = min(8192, count - first) * width
            ba, bb = fa.read(block_bytes), fb.read(block_bytes)
            if len(ba) != block_bytes or len(bb) != block_bytes:
                raise ValueError(f"{name}: artifact changed while reading")
            hashes[0].update(ba)
            hashes[1].update(bb)
            if not is_float and ba == bb:
                continue
            for j, ((x,), (y,)) in enumerate(zip(struct.iter_unpack("<" + code, ba),
                                                   struct.iter_unpack("<" + code, bb))):
                if is_float and not (math.isfinite(x) and math.isfinite(y)):
                    # Non-finite output must be triaged even if both sides match.
                    nonfinite += 1
                    equal = False
                elif is_float:
                    delta = abs(x - y)
                    max_abs_delta = max(max_abs_delta, delta)
                    # Scale the delta instead of expanding the relative tolerance,
                    # which could overflow for finite values near the f64 limit.
                    scale = max(abs(x), abs(y))
                    relative = abs(x / scale - y / scale) if scale else 0.0
                    equal = delta <= a["abs_tol"] or (a["rel_tol"] > 0 and relative <= a["rel_tol"])
                else:
                    equal = x == y
                if not equal:
                    different += 1
                    if len(samples) < limit:
                        samples.append({"index": coordinate(first + j, shape),
                                        "vulkan": json_number(x), "d3d12": json_number(y)})
        if fa.read(1) or fb.read(1):
            raise ValueError(f"{name}: artifact grew while reading")
    return {
        "name": name, "kind": a["kind"], "status": "different" if different else "equal",
        "count": count, "different": different, "nonfinite": nonfinite, "examples": samples,
        "vulkan_sha256": hashes[0].hexdigest(), "d3d12_sha256": hashes[1].hexdigest(),
        **({"max_abs_delta": json_number(max_abs_delta)} if is_float else {}),
    }


def compare(vulkan_path, d3d12_path, limit, required):
    a, b = load_run(vulkan_path, "vulkan"), load_run(d3d12_path, "d3d12")
    for key in ("case", "stream_sha256", "guest_sha256", "profile_sha256"):
        if a[key] != b[key]:
            raise ValueError(f"incompatible runs: {key} differs")
    names_a, names_b = set(a["artifacts"]), set(b["artifacts"])
    shared = names_a & names_b
    entries = [compare_artifact(name, a["artifacts"][name], b["artifacts"][name], limit)
               for name in sorted(shared)]
    missing = required - shared
    passed = (names_a == names_b and not missing and not a["uncaptured"] and not b["uncaptured"]
              and not a["violations"] and not b["violations"]
              and all(r["status"] == "equal" for r in entries))
    return {"schema": 1, "case": a["case"], "passed": passed,
            "input": {k: a[k] for k in ("stream_sha256", "guest_sha256", "profile_sha256")},
            "missing_vulkan": sorted(names_b - names_a), "missing_d3d12": sorted(names_a - names_b),
            "missing_required": sorted(missing), "uncaptured_vulkan": a["uncaptured"],
            "uncaptured_d3d12": b["uncaptured"], "violations_vulkan": a["violations"],
            "violations_d3d12": b["violations"], "artifacts": entries}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vulkan", required=True, type=Path, help="Vulkan run manifest")
    parser.add_argument("--d3d12", required=True, type=Path, help="D3D12 run manifest")
    parser.add_argument("--output", required=True, type=Path, help="New JSON result file")
    parser.add_argument("--examples", default=8, type=int)
    parser.add_argument("--require", metavar="ARTIFACT", action="append", default=[])
    args = parser.parse_args()
    if not 0 <= args.examples <= 100 or any(not NAME.fullmatch(n) for n in args.require):
        parser.error("invalid --examples or --require")
    try:
        result = compare(args.vulkan, args.d3d12, args.examples, set(args.require))
        with args.output.open("x", encoding="utf-8") as output:
            output.write(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False) + "\n")
    except (ValueError, OverflowError, OSError) as exc:
        print(f"rsx parity: {exc}", file=sys.stderr)
        return 2
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
