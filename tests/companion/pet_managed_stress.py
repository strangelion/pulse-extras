"""Opt-in Windows desktop stress using the real native Companion manager ABI.

Use an independently verified, matching ReleaseSafe DLL/EXE pair. This runs
outside Pulse; it does not modify host settings, inventory, or user files.
Move the physical pointer during the measurement interval for gaze samples.
"""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import time

U32, U64, SIZE, INT, PTR = C.c_uint32, C.c_uint64, C.c_size_t, C.c_int, C.c_void_p
MIB = 1024 * 1024
OK, BUSY = 0, 2
CAPACITY = 1024
FN = C.CFUNCTYPE


class Options(C.Structure):
    _fields_ = [(n, INT) for n in ("smoke", "remember", "reduced", "topmost")] + [("scale", U32)]


class ChildMetrics(C.Structure):
    _fields_ = [(n, U64) for n in ("private_bytes", "working_set", "cpu_100ns", "sampled_ms")] + [
        ("handles", U32), ("pid", U32)]


class Summary(C.Structure):
    _fields_ = [(n, U32) for n in (
        "unknown", "cpu", "local", "shared", "forced", "init_failed", "runtime_failed",
        "rebuild", "input", "broker_active", "broker_available", "rate_samples", "rate_x10", "reserved"
    )] + [(n, U64) for n in ("frames", "dispatches", "sprites", "hits", "uploads")]


class Row(C.Structure):
    _fields_ = [("native_id", U64), ("frames", U64), ("status", U32),
                ("rate_x10", U32), ("failure", U64)]


class Metrics(C.Structure):
    _fields_ = [(n, U64) for n in ("private_bytes", "working_set_bytes", "gpu_reserved_bytes")] + [
        (n, U32) for n in ("flags", "active_slots", "paused_slots", "light_slots")]


class Latency(C.Structure):
    _fields_ = [("samples", U64)] + [(n, U32) for n in ("p50_ms", "p95_ms", "p99_ms", "reserved")]


class Runtime(C.Structure):
    _fields_ = [
        ("version", U32), ("size", U32),
        ("storage_size", FN(SIZE)),
        ("open", FN(INT, PTR, U32, SIZE)),
        ("start", FN(INT, PTR, C.c_wchar_p, C.POINTER(C.c_uint8), C.POINTER(Options),
                     C.c_wchar_p, C.c_wchar_p, C.c_wchar_p, C.POINTER(U64))),
        ("request_stop", FN(INT, PTR, U64)), ("force_stop", FN(INT, PTR, U64)),
        ("reap", FN(INT, PTR, U64, C.POINTER(U32))),
        ("ready", FN(INT, PTR, U64, C.POINTER(INT))),
        ("publish", FN(INT, PTR, U64, U32)),
        ("sample", FN(INT, PTR, U64, C.POINTER(ChildMetrics))),
        ("close", FN(INT, PTR)), ("abandon", FN(INT, PTR)),
    ]


def checked(status, operation):
    if status != OK:
        raise RuntimeError(f"{operation}: native status {status}")


def record(value):
    return {name: getattr(value, name) for name, _ in value._fields_}


def digest(path, expected):
    if len(expected) != 64:
        raise ValueError("Expected a 64-character SHA-256 digest")
    approved = bytes.fromhex(expected)
    with path.open("rb") as stream:
        actual = hashlib.file_digest(stream, "sha256").digest()
    if actual != approved:
        raise ValueError(f"Digest mismatch: {path.name}")
    return approved


def bind(module, name, result, *args):
    fn = getattr(module, name)
    fn.restype, fn.argtypes = result, args
    return fn


def run(a):
    if os.name != "nt" or C.sizeof(PTR) != 8:
        raise RuntimeError("Requires 64-bit Windows and an interactive desktop")
    if [C.sizeof(t) for t in (Options, ChildMetrics, Summary, Row, Metrics, Latency)] != [20, 40, 96, 32, 40, 24]:
        raise RuntimeError("Unexpected native diagnostic ABI sizes")
    dll, exe = a.dll.resolve(strict=True), a.exe.resolve(strict=True)
    digest(dll, a.dll_sha256)
    approved = (C.c_uint8 * 32).from_buffer_copy(digest(exe, a.exe_sha256))
    # Trusted, explicitly selected build directory; safe DLL search flags.
    module = C.CDLL(str(dll), winmode=0x1100)
    query = bind(module, "pulse_companion_runtime_query", INT, U32, U32, C.POINTER(Runtime))
    rt = Runtime()
    if not query(2, C.sizeof(rt), C.byref(rt)) or rt.version != 2 or rt.size != C.sizeof(rt):
        raise RuntimeError("Runtime ABI v2 query failed")
    size = rt.storage_size()
    if not 0 < size <= 1024 * 1024:
        raise RuntimeError("Unexpected runtime storage size")
    storage = (U64 * ((size + 7) // 8))()
    group = C.cast(storage, PTR)
    adaptive = bind(module, "pulse_companion_adaptive_admission_v1", INT, PTR, SIZE)
    cursor = bind(module, "pulse_companion_cursor_pump_v1", INT, PTR, SIZE, C.POINTER(U32))
    render = bind(module, "pulse_companion_render_summary_v2", INT, PTR, SIZE,
                  C.POINTER(Summary), SIZE, C.POINTER(Row), SIZE, SIZE)
    metrics = bind(module, "pulse_companion_render_metrics_v1", INT, PTR, SIZE, C.POINTER(Metrics), SIZE)
    latency = bind(module, "pulse_companion_gaze_latency_v1", INT, PTR, SIZE, C.POINTER(Latency), SIZE)
    usage = bind(module, "pulse_companion_admission_usage_v1", INT, PTR, SIZE, C.POINTER(U64))
    opts = Options(0, 0, 0, 1, a.scale)
    rows = (Row * CAPACITY)()
    active = set()
    result = dict(requested=a.count, seconds=a.seconds, scale=a.scale, budget_mib=a.budget_mib,
                  executable_sha256=a.exe_sha256.lower(), runtime_sha256=a.dll_sha256.lower(),
                  mode="native-manager-outside-pulse", ready=0, graceful=0, forced=0,
                  abandoned=0, failures=[], samples=[], ready_ms=[])
    output = a.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    opened = False

    def pump():
        delay = U32()
        checked(cursor(group, size, C.byref(delay)), "cursor pump")
        return max(0.001, min(0.1, delay.value / 1000))

    def snapshot():
        s, m, l, used = Summary(), Metrics(), Latency(), U64()
        checked(render(group, size, C.byref(s), C.sizeof(s), rows, C.sizeof(Row), CAPACITY), "render summary")
        checked(metrics(group, size, C.byref(m), C.sizeof(m)), "broker metrics")
        checked(latency(group, size, C.byref(l), C.sizeof(l)), "gaze latency")
        checked(usage(group, size, C.byref(used)), "admission usage")
        totals = dict(private_bytes=0, working_set=0, cpu_100ns=0, handles=0)
        for native_id in active:
            child = ChildMetrics()
            checked(rt.sample(group, native_id, C.byref(child)), f"sample {native_id}")
            for key in totals:
                totals[key] += getattr(child, key)
        return dict(render=record(s), broker=record(m), gaze=record(l),
                    children=totals, admission_bytes=used.value)

    try:
        checked(rt.open(group, a.count, a.budget_mib * MIB), "open")
        opened = True
        checked(adaptive(group, size), "adaptive admission")
        ramp_deadline = time.monotonic() + 300
        for _ in range(a.count):
            start = time.monotonic()
            if start >= ramp_deadline:
                raise RuntimeError("Ramp-up deadline exceeded")
            native_id = U64()
            status = rt.start(group, str(exe), approved, C.byref(opts), None, None, None, C.byref(native_id))
            # Even on a launch error, a nonzero ID may own a live child.
            if native_id.value:
                active.add(native_id.value)
            checked(status, "start")
            if not native_id.value:
                raise RuntimeError("Missing native instance ID")
            deadline = min(ramp_deadline, start + 15)
            while True:
                ready = INT()
                checked(rt.ready(group, native_id.value, C.byref(ready)), "ready")
                if ready.value:
                    break
                if time.monotonic() >= deadline:
                    raise RuntimeError(f"First frame timed out: {native_id.value}")
                time.sleep(min(0.02, pump()))
            result["ready"] += 1
            result["ready_ms"].append(round((time.monotonic() - start) * 1000))
        print(f"Ready {result['ready']}/{a.count}; move the physical pointer to collect gaze samples.", flush=True)
        begin = time.monotonic()
        next_sample = begin
        while True:
            delay = pump()
            now = time.monotonic()
            if now >= next_sample:
                sample = snapshot()
                sample["seconds"] = round(now - begin, 3)
                result["samples"].append(sample)
                print(json.dumps(sample, ensure_ascii=False), flush=True)
                next_sample = now + 1
            if now - begin >= a.seconds:
                break
            time.sleep(min(delay, max(0.001, next_sample - now)))
        if any(row["render"]["shared"] != a.count for row in result["samples"]):
            result["failures"].append("Not all instances used shared Vulkan throughout measurement")
        if not result["samples"] or not result["samples"][-1]["gaze"]["samples"]:
            result["failures"].append("No completed gaze samples; repeat with physical pointer motion")
    except (Exception, KeyboardInterrupt) as exc:
        result["failures"].append(str(exc) or type(exc).__name__)
    finally:
        if opened:
            for native_id in tuple(active):
                status = rt.request_stop(group, native_id)
                if status != OK:
                    result["failures"].append(f"stop {native_id}: {status}")
            for phase in ("graceful", "forced"):
                if phase == "forced":
                    for native_id in tuple(active):
                        result["forced"] += 1
                        status = rt.force_stop(group, native_id)
                        if status != OK:
                            result["failures"].append(f"force stop {native_id}: {status}")
                deadline = time.monotonic() + 10
                while active and time.monotonic() < deadline:
                    for native_id in tuple(active):
                        code = U32()
                        status = rt.reap(group, native_id, C.byref(code))
                        if status == BUSY:
                            continue
                        if status != OK:
                            result["failures"].append(f"reap {native_id}: {status}")
                            continue
                        active.remove(native_id)
                        if phase == "graceful" and code.value == 0:
                            result["graceful"] += 1
                        else:
                            result["failures"].append(f"{phase} exit {native_id}: {code.value}")
                    if active:
                        time.sleep(0.05)
                if not active:
                    break
            if active:
                result["abandoned"] = len(active)
                result["failures"].append("Exit unconfirmed; terminal job-close fallback")
                status = rt.abandon(group)
            else:
                status = rt.close(group)
            if status != OK:
                result["failures"].append(f"runtime cleanup: {status}")
        result["passed"] = (not result["failures"] and result["ready"] == a.count
                            and result["graceful"] == a.count and len(result["samples"]) >= 2
                            and result["forced"] == 0 and result["abandoned"] == 0)
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
        print(f"Report: {output / 'summary.json'}", flush=True)
    return 0 if result["passed"] else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dll", type=Path, required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--dll-sha256", required=True)
    parser.add_argument("--exe-sha256", required=True)
    parser.add_argument("--count", type=int, choices=(42, 64, 100, 128), required=True)
    parser.add_argument("--seconds", type=int, choices=range(5, 181), default=30)
    parser.add_argument("--scale", type=int, choices=range(50, 201), default=100)
    parser.add_argument("--budget-mib", type=int, choices=range(128, 32769), default=4096)
    parser.add_argument("--output", type=Path, required=True)
    raise SystemExit(run(parser.parse_args()))


if __name__ == "__main__":
    main()
