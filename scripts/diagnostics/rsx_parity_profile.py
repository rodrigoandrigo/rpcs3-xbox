"""Summarize optional RSX frame-boundary telemetry without running RPCS3."""

import argparse
import csv
import json
import math
import re
import statistics
import sys
from pathlib import Path

BASE = ("frame_seq", "rsx_boundary_us", "context_id", "forced", "configured_renderer",
        "rsx_draw_clauses", "legacy_submit_requests", "legacy_setup_us", "legacy_vertex_us",
        "legacy_texture_us", "legacy_draw_us", "legacy_flip_us", "vertex_cache_requests",
        "vertex_cache_misses", "program_lookups", "program_lookups_elided", "mode")
KINDS = ("vk_submit_call", "vk_fence_wait_path", "d3d12_segments_submit",
         "d3d12_queue_wait_event", "d3d12_frame_wait_event",
         "d3d12_vertex_stage_bytes",
         "d3d12_vertex_copy_bytes",
         "d3d12_tex_upload_row_span_bytes",
         "d3d12_surface_writeback_bytes",
         "vk_surface_dma_span_bytes",
         "vk_graphics_pipeline_link",
         "vk_compute_pipeline_link",
         "d3d12_graphics_pso_create",
         "d3d12_single_pso_hit",
         "d3d12_pipeline_library_hit",
         "d3d12_present_tail_gpu_duration_ns",
         "d3d12_present_tail_gpu_unavailable",
         "vk_present_tail_gpu_duration_ns",
         "vk_present_tail_gpu_unavailable",
         "d3d12_texture_cache_clean",
         "d3d12_texture_cache_dirty",
         "d3d12_texture_cache_new",
         "vk_frame_texture_calls",
         "vk_frame_texture_misses",
         "d3d12_draw_path",
         "d3d12_texture_bank_path",
         "d3d12_texture_upload_path",
         "d3d12_vertex_upload_path",
         "d3d12_coherence_path",
         "d3d12_list_close_path",
         "d3d12_surface_download_path",
         "d3d12_depth_pack_path",
         "vk_uwp_present_fence_submit",
         "d3d12_readback_direct_submit",
         "d3d12_readback_wait_event",
         "d3d12_uwp_publish_submit",
         "d3d12_gpu_host_present_submit",
         "d3d12_sync_upload_submit",
         "d3d12_readback_cpu_payload_bytes",
)
TOTALS = tuple(f"{kind}_{unit}_total" for kind in KINDS for unit in ("calls", "units", "cpu_ns"))
GAUGES = ("d3d12_guest_texture_cache_bytes",
          "d3d12_current_slot_refs_bytes",
          "vk_bound_texture_cache_bytes",
          "vk_bound_surface_cache_bytes",)
HEADER = BASE + TOTALS + GAUGES
UINT = re.compile(r"[0-9]{1,20}\Z")


def integer(value, line, key):
    if not UINT.fullmatch(value) or int(value) >= 2**64:
        raise ValueError(f"line {line}: invalid {key}")
    return int(value)


def load(path):
    with path.open(encoding="ascii", newline="") as file:
        rows = csv.reader(file, strict=True)
        if next(rows, []) != list(HEADER):
            raise ValueError("unknown RSX frame profile header")
        previous = None
        for line, row in enumerate(rows, 2):
            if len(row) != len(HEADER):
                raise ValueError(f"line {line}: incomplete/extra columns")
            data = {key: (value if key == "mode" else None if key in GAUGES and not value
                          else integer(value, line, key)) for key, value in zip(HEADER, row)}
            if data["mode"] not in {"timed", "counters"} or data["forced"] not in {0, 1}:
                raise ValueError(f"line {line}: invalid mode or forced flag")
            if data["mode"] == "counters" and any(data[key] for key in TOTALS if "_cpu_ns_" in key):
                raise ValueError(f"line {line}: timing data in counters-only trace")
            if previous:
                if data["frame_seq"] != previous["frame_seq"] + 1 or data["rsx_boundary_us"] < previous["rsx_boundary_us"]:
                    raise ValueError(f"line {line}: frame sequence or clock moved unexpectedly")
                if any(data[key] < previous[key] for key in TOTALS) or data["mode"] != previous["mode"]:
                    raise ValueError(f"line {line}: inconsistent cumulative metrics")
            previous = data
            yield data


def percentile(sorted_values, q):
    return sorted_values[math.ceil(q * len(sorted_values)) - 1]


D3D12_AUX_SUBMITS = ("d3d12_readback_direct_submit", "d3d12_uwp_publish_submit",
                      "d3d12_gpu_host_present_submit", "d3d12_sync_upload_submit")


def reconcile(totals):
    # Counts are from instrumented host API call sites. They count calls,
    # not successful GPU completions, and exclude presentation APIs.
    def calls(metric):
        return totals[metric + "_calls_total"]

    def units(metric):
        return totals[metric + "_units_total"]

    vk_commands = calls("vk_submit_call")
    vk_empty = calls("vk_uwp_present_fence_submit")
    d3d_segments = calls("d3d12_segments_submit")
    d3d_list_count = units("d3d12_segments_submit")
    aux = {metric: calls(metric) for metric in D3D12_AUX_SUBMITS}
    asynchronous = []
    if units("vk_submit_call") != vk_commands or units("vk_uwp_present_fence_submit") != 0:
        asynchronous.append("Vulkan submit counts/buffer units do not balance in this observation window")
    if d3d_list_count < d3d_segments or any(units(metric) != n for metric, n in aux.items()):
        asynchronous.append("D3D12 submit counts/list units do not balance in this observation window")
    return {
        "vulkan": {"command_submit_calls": vk_commands, "empty_fence_submit_calls": vk_empty,
                   "instrumented_queue_submit_calls": vk_commands + vk_empty,
                   "command_buffers": units("vk_submit_call")},
        "d3d12": {"segment_submit_calls": d3d_segments, "segment_command_lists": d3d_list_count,
                  "auxiliary_submit_calls": aux, "instrumented_execute_calls": d3d_segments + sum(aux.values()),
                  "instrumented_command_lists": d3d_list_count + sum(units(m) for m in aux)},
        "window_consistency_notes": asynchronous,
        "interpretation": "An imbalance is an observation to investigate; totals are sampled independently.",
    }


def summarize(rows):
    if len(rows) < 2:
        raise ValueError("need at least two boundaries in the selected interval")
    if len({r["context_id"] for r in rows}) != 1 or len({r["configured_renderer"] for r in rows}) != 1:
        raise ValueError("select one uninterrupted context and configured renderer")
    if any(r["forced"] for r in rows):
        raise ValueError("select an interval without forced flips")
    intervals = sorted(right["rsx_boundary_us"] - left["rsx_boundary_us"]
                       for left, right in zip(rows, rows[1:]))
    if intervals[0] <= 0:
        raise ValueError("selected interval contains equal adjacent boundary timestamps")
    first, last = rows[0], rows[-1]
    live = {}
    for key in GAUGES:
        samples = [r[key] for r in rows if r[key] is not None]
        live[key] = {"peak_observed": max(samples), "last_observed": samples[-1]} if samples else None
    legacy_violations = {
        "vertex_misses_exceed_requests": [r["frame_seq"] for r in rows
            if r["vertex_cache_misses"] > r["vertex_cache_requests"]],
        "program_elisions_exceed_lookups": [r["frame_seq"] for r in rows
            if r["program_lookups_elided"] > r["program_lookups"]],
    }
    totals = {key: last[key] - first[key] for key in TOTALS}
    gpu_tail = {}
    for prefix in ("vk_present_tail_gpu", "d3d12_present_tail_gpu"):
        key = prefix + "_duration_ns"
        completed = totals[key + "_calls_total"]
        gpu_tail[prefix] = {
            "samples": completed,
            "mean_ns": totals[key + "_units_total"] / completed if completed else None,
            "unavailable_events": totals[prefix + "_unavailable_calls_total"],
        }
    return {
        "mode": first["mode"], "configured_renderer": first["configured_renderer"],
        "context_id": first["context_id"], "first_boundary": first["frame_seq"],
        "last_boundary": last["frame_seq"], "intervals": len(intervals),
        "rsx_boundary_delta_us": {
            "median": statistics.median(intervals), "p95": percentile(intervals, .95),
            "p99": percentile(intervals, .99),
        },
        "rsx_draw_clauses": sum(row["rsx_draw_clauses"] for row in rows[1:]),
        "process_wide_counter_deltas": totals, "gpu_present_tail": gpu_tail,
        "submit_reconciliation": reconcile(totals),
        "live_gauges": live, "legacy_invariant_violations": legacy_violations,
        "notes": [
            "These are guest RSX-frame boundary intervals, not displayed FPS.",
            "CPU wait and API times are not GPU timestamps; different threads may overlap.",
            "Metrics are only for instrumented paths. Other submissions and waits may not be included.",
            "Cumulative per-field snapshots are not transactional across worker threads.",
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--begin-frame", type=int, required=True)
    parser.add_argument("--end-frame", type=int, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.begin_frame < args.end_frame:
        parser.error("expected valid first/last frame numbers")
    try:
        rows = [r for r in load(args.trace) if args.begin_frame <= r["frame_seq"] <= args.end_frame]
        if not rows or rows[0]["frame_seq"] != args.begin_frame or rows[-1]["frame_seq"] != args.end_frame:
            raise ValueError("interval lies outside the observed frame boundaries")
        result = summarize(rows)
        with args.output.open("x", encoding="utf-8") as file:
            file.write(json.dumps(result, indent=2, allow_nan=False) + "\n")
        return 0
    except (csv.Error, OSError, ValueError) as exc:
        print(f"rsx profile: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
