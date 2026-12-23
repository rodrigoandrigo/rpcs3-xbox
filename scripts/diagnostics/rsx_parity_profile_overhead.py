"""Compare RSX profiler overhead across matched baseline/counters/timed runs."""

import argparse
import json
import math
import sys
from pathlib import Path


def load(path, key):
    result = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(result, dict) or result.get("mode") != key:
        raise ValueError(f"{path}: expected {key} capture")
    if result.get("scope", "rsx_boundary" if key != "off" else None) != "rsx_boundary":
        raise ValueError(f"{path}: expected guest RSX frame-boundary intervals")
    intervals = result.get("intervals")
    stats = result.get("rsx_boundary_delta_us")
    if type(intervals) is not int or intervals <= 0 or not isinstance(stats, dict):
        raise ValueError(f"{path}: invalid interval count or distribution")
    for label in ("median", "p95", "p99"):
        v = stats.get(label)
        if type(v) not in (int, float) or not math.isfinite(v) or v <= 0:
            raise ValueError(f"{path}: invalid {label}")
    if not stats["median"] <= stats["p95"] <= stats["p99"]:
        raise ValueError(f"{path}: non-monotonic quantiles")
    return result


def compare(off, counters, timed):
    if len({off["intervals"], counters["intervals"], timed["intervals"]}) != 1:
        raise ValueError("use equal-sized matched intervals")
    if counters.get("configured_renderer") != timed.get("configured_renderer"):
        raise ValueError("profile runs used different configured renderers")
    if off.get("configured_renderer") != counters.get("configured_renderer"):
        raise ValueError("the off baseline must identify the same configured renderer")
    result = {"intervals_each": off["intervals"], "scope": "rsx_boundary", "deltas": {}}
    for name, left, right in (("counters_vs_off", off, counters), ("timed_vs_off", off, timed),
                              ("timed_vs_counters", counters, timed)):
        result["deltas"][name] = {}
        for q in ("median", "p95", "p99"):
            initial, measured = (r["rsx_boundary_delta_us"][q] for r in (left, right))
            result["deltas"][name][q] = {"delta_us": measured - initial,
                                        "change_percent": (measured / initial - 1) * 100}
    result["notes"] = [
        "The operator must match scene, build, hardware, configuration and measurement scope.",
        "Compare repeated captures, not a single difference; these are apparent overheads.",
        "The baseline comes from an independent source while the profiler is disabled.",
    ]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("off", "counters", "timed", "output"):
        parser.add_argument(f"--{key}", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = compare(*(load(getattr(args, key), key) for key in ("off", "counters", "timed")))
        with args.output.open("x", encoding="utf-8") as file:
            file.write(json.dumps(result, indent=2, allow_nan=False) + "\n")
        return 0
    except (OSError, OverflowError, ValueError) as exc:
        print(f"rsx profile overhead: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
