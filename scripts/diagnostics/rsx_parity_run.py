"""Orchestrate two RSX replay adapters with isolated inputs and artifacts.

A host adapter must use RPCS3's common capture/replay path and implement
single-run export. No Vulkan or D3D12 command generation lives here.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from rsx_parity_compare import NAME, compare, load_run

INPUTS = ("stream", "guest", "profile")


def sha256(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def run_backend(executable, backend, case, baseline_dir, workspace, hashes, timeout):
    work = workspace / backend
    work.mkdir()
    inputs = work / "inputs"
    inputs.mkdir()
    artifacts = work / "artifacts"
    artifacts.mkdir()
    config = work / "config"
    config.mkdir()
    env = dict(os.environ)
    env["RPCS3_CONFIG_DIR"] = str(config)
    env["XDG_CONFIG_HOME"] = str(config)
    env["XDG_CACHE_HOME"] = str(work / "cache")
    env["XDG_DATA_HOME"] = str(work / "data")
    env["RSX_PARITY_CHILD_TIMEOUT"] = str(timeout - min(5.0, timeout / 2))
    argv = [str(executable)]
    if executable.suffix.lower() == ".py":
        argv.insert(0, sys.executable)
    argv += ["--backend", backend, "--case", case]
    for key in INPUTS:
        src = baseline_dir / key
        dest = inputs / key
        shutil.copyfile(src, dest)
        argv += [f"--{key}", str(dest)]
    manifest = artifacts / "run.json"
    argv += ["--output", str(manifest)]
    with (work / "adapter.log").open("xb") as log:
        subprocess.run(argv, env=env, cwd=work, check=True, timeout=timeout,
                       stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    if not manifest.is_file() or not manifest.resolve().is_relative_to(artifacts):
        raise ValueError(f"{backend}: adapter did not return a local manifest")
    for key in INPUTS:
        if sha256(inputs / key) != hashes[key]:
            raise ValueError(f"{backend}: adapter changed the {key} input")
    run = load_run(manifest, backend)
    if run["case"] != case or any(run[f"{key}_sha256"] != hashes[key] for key in INPUTS):
        raise ValueError(f"{backend}: manifest does not match the supplied inputs")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", required=True)
    parser.add_argument("--stream", type=Path, required=True)
    parser.add_argument("--guest", type=Path, required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--vulkan-adapter", type=Path, required=True)
    parser.add_argument("--d3d12-adapter", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True, help="New output directory")
    parser.add_argument("--timeout", type=int, default=180, help="Seconds per adapter")
    parser.add_argument("--require", metavar="ARTIFACT", action="append", required=True)
    args = parser.parse_args()
    if not NAME.fullmatch(args.case) or args.timeout <= 0 or any(not NAME.fullmatch(n) for n in args.require):
        parser.error("invalid case name, timeout or artifact name")
    work = args.work.resolve()
    try:
        sources = {key: getattr(args, key).resolve(strict=True) for key in INPUTS}
        adapters = {"vulkan": args.vulkan_adapter.resolve(strict=True),
                    "d3d12": args.d3d12_adapter.resolve(strict=True)}
        if any(not path.is_file() for path in (*sources.values(), *adapters.values())):
            raise ValueError("inputs and adapters must be files")
        work.mkdir()
        with TemporaryDirectory(prefix="rsx-parity-") as temp:
            baseline_dir = Path(temp)
            for key, source in sources.items():
                shutil.copyfile(source, baseline_dir / key)
            hashes = {key: sha256(baseline_dir / key) for key in INPUTS}
            paths = {backend: run_backend(exe, backend, args.case, baseline_dir, work, hashes, args.timeout)
                     for backend, exe in adapters.items()}
        result = compare(paths["vulkan"], paths["d3d12"], 8, set(args.require))
        with (work / "comparison.json").open("x", encoding="utf-8") as file:
            file.write(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False) + "\n")
        return 0 if result["passed"] else 1
    except (OSError, ValueError, OverflowError, subprocess.SubprocessError) as exc:
        print(f"rsx parity: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
