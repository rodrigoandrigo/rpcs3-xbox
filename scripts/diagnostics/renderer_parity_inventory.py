"""Record the Vulkan/D3D12 source baseline without launching either renderer."""

import argparse
import hashlib
import json
import re
from pathlib import Path

RSX = Path("rpcs3/Emu/RSX")
SOURCE = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl", ".inc", ".glsl", ".hlsl", ".asm", ".s", ".comp", ".vert", ".frag"}
SYSTEM_CONFIG = ("rpcs3/Emu/system_config.h", "rpcs3/Emu/system_config.cpp",
                 "rpcs3/Emu/system_config_types.h", "rpcs3/Emu/system_config_types.cpp")
CAPABILITY = re.compile(r"\bm_config\.(supports_\w+)\s*=(?!=)\s*([^;]+);")
CONFIG = re.compile(r"\bg_cfg\.video\.([A-Za-z_]\w*(?:\.\w+)*)")
PREDICATE = re.compile(r"CheckFeatureSupport\s*\(\s*(D3D12_FEATURE_\w+)|\b(D3D_FEATURE_LEVEL_\w+)\b")
DECLARED = re.compile(r"\bbool\s+(supports_\w+)\s*;")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def lf(data):
    return data.replace(b"\r\n", b"\n")


def text(path):
    return path.read_bytes().decode("utf-8-sig", errors="replace")


def scope(path):
    if path.startswith(("Core/", "Common/", "NV47/", "Program/", "Overlays/", "GL/")):
        return path.split("/", 1)[0]
    if path.startswith(("RSXFIFO", "RSXThread", "rsx_methods", "gcm_enums")):
        return "núcleo RSX / FIFO"
    if path.startswith("RSXZCULL"):
        return "ZCULL"
    return "interfaces auxiliares RSX"


def filemap(root, directory):
    return {
        p.relative_to(directory).as_posix(): {
            "path": p.relative_to(root).as_posix(), "bytes": len(data), "sha256": digest(data),
            **({"sha256_lf": digest(lf(data))} if p.suffix.lower() in SOURCE else {}),
        }
        for p in sorted(directory.rglob("*"))
        if p.is_file() and not p.is_symlink()
        for data in (p.read_bytes(),)
    }


def matches(root, files, pattern, capture):
    result = {}
    for p in files:
        if p.suffix.lower() not in SOURCE:
            continue
        data = text(p)
        for m in pattern.finditer(data):
            key, value = capture(m)
            row = {"path": p.relative_to(root).as_posix(), "line": data.count("\n", 0, m.start()) + 1}
            if value is not None:
                row["expression"] = " ".join(value.split())
            result.setdefault(key, []).append(row)
    return result


def backend(root, tag):
    directory = root / RSX / tag
    items = filemap(root, directory)
    # FFX is included in the byte inventory, but not used as evidence of RSX behavior.
    files = [root / entry["path"] for name, entry in items.items()
             if not any(part.lower() in {"ffx", "fidelityfx"} for part in Path(name).parts)]
    return {
        "files": items,
        "capability_assignments": matches(root, files, CAPABILITY, lambda m: (m[1], m[2])),
        "video_config_references": matches(root, files, CONFIG, lambda m: (m[1], None)),
        "d3d12_device_gates": matches(root, files, PREDICATE, lambda m: (m[1] or m[2], None)),
        "config_definitions": {p: digest((root / p).read_bytes()) for p in SYSTEM_CONFIG if (root / p).is_file()},
    }


def snapshot(reference, target, plan=None):
    ref_rsx, target_rsx = reference / RSX, target / RSX
    ref, dst = filemap(reference, ref_rsx), filemap(target, target_rsx)
    separate = {"D3D12", "GL", "VK", "Null"}
    scope_only = {"D3D12", "VK"}
    def source_candidate(p):
        return p.split("/", 1)[0] not in scope_only and Path(p).suffix.lower() in SOURCE

    differences = []
    for path in sorted(set(ref) | set(dst)):
        if not source_candidate(path):
            continue
        a, b = ref.get(path), dst.get(path)
        if a and b and a["sha256_lf"] == b["sha256_lf"]:
            continue
        domain = scope(path)
        group = "backend fora do escopo VK/D3D12" if path.split("/", 1)[0] in separate else "núcleo/infraestrutura"
        differences.append(dict(path=(RSX / path).as_posix(), domain=domain, group=group,
                                status="different" if a and b else "reference_only" if a else "target_only",
                                reference=a, target=b))
    declared = {name: sorted(set(DECLARED.findall(text(root / RSX / "Core/RSXRenderBackend.h"))))
                for name, root in (("reference", reference), ("target", target))}
    baseline = {"schema": 1, "vulkan": backend(reference, "VK"), "d3d12": backend(target, "D3D12"),
                "declared_core_capabilities": declared, "other_rsx_differences": differences}
    if plan is not None:
        raw = plan.read_bytes()
        content = raw.decode("utf-8-sig")
        start, sep, annex = content.partition("## Anexo C")
        annex = annex.split("## Anexo D", 1)[0]
        if not sep:
            raise ValueError("Anexo C não encontrado")
        expected = dict(re.findall(r"^- `([^`]+)` — (\w+)\.", annex, re.M))
        observed = {entry["path"]: entry["status"] for entry in differences if entry["status"] != "target_only"}
        baseline["plan_annex_c"] = {
            "sha256": digest(raw), "expected_count": len(expected),
            "actual_count": len(observed),
            "disagreements": {p: {"plan": expected.get(p), "archive": observed.get(p)}
                              for p in sorted(set(expected) | set(observed)) if expected.get(p) != observed.get(p)},
        }
    return baseline


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", required=True, type=Path)
    parser.add_argument("--target", required=True, type=Path)
    parser.add_argument("--plan", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    for root, tag in ((args.reference, "VK"), (args.target, "D3D12")):
        if not (root / RSX / tag).is_dir():
            parser.error(f"árvore RSX {tag} ausente em {root}")
    result = snapshot(args.reference, args.target, args.plan)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
                           encoding="utf-8")
