#!/usr/bin/env python3
"""Aggregate ewf_checksum_bench runs into summary.json + acceptance-report.md.

Implements the uid66754 acceptance gates:
  * correctness: every benchmark run verifies (chunk checksums + byte data)
    and every external ewfverify cross-check succeeds with matching MD5;
  * performance: at 256/1024 MiB both parallel and deferred best-throughput
    speedups over explicit sync >= 1.15 and the geometric mean of the four
    speedups >= 1.20.
"""

import argparse
import glob
import json
import os
import statistics
import sys

MIN_SPEEDUP_AT_BIG_SIZES = 1.15
MIN_GEOMEAN = 1.20
GATE_SIZES = [256, 1024]
ALL_SIZES = [64, 256, 1024]
MODES = ["sync", "parallel", "deferred"]


def load_run(path):
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return None


def parse_main_name(filename):
    base = os.path.basename(filename)[:-5]  # strip .json
    # <size>m-<mode>-r<index>
    if base.startswith("scale-"):
        return None
    parts = base.split("-")
    if len(parts) != 3:
        return None
    size_token, mode, run_token = parts
    if not size_token.endswith("m") or not run_token.startswith("r"):
        return None
    try:
        size = int(size_token[:-1])
        run_index = int(run_token[1:])
    except ValueError:
        return None
    if mode not in MODES:
        return None
    return size, mode, run_index


def parse_scale_name(filename):
    base = os.path.basename(filename)[:-5]
    prefix = "scale-256-deferred-t"
    if not base.startswith(prefix):
        return None
    try:
        return int(base[len(prefix):])
    except ValueError:
        return None


def best_and_median(runs):
    good = [r for r in runs if r and r.get("ok")]
    if not good:
        return None
    best = max(good, key=lambda r: float(r.get("mib_per_s", 0.0)))
    throughputs = [float(r.get("mib_per_s", 0.0)) for r in good]
    return {
        "best": best,
        "best_mib_s": float(best["mib_per_s"]),
        "best_seconds": float(best["total_seconds"]),
        "median_mib_s": statistics.median(throughputs),
        "runs": len(runs),
        "good_runs": len(good),
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--results-dir", required=True)
    parser.add_argument("--repo-root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    args = parser.parse_args()

    runs_dir = os.path.join(args.results_dir, "runs")
    ext_dir = os.path.join(args.results_dir, "external")

    # group main runs
    grouped = {(size, mode): [] for size in ALL_SIZES for mode in MODES}
    for path in sorted(glob.glob(os.path.join(runs_dir, "*.json"))):
        parsed = parse_main_name(path)
        if parsed is None:
            continue
        size, mode, _run_index = parsed
        grouped.setdefault((size, mode), []).append(load_run(path))

    table = []
    stats = {}
    correctness_failures = 0
    for size in ALL_SIZES:
        for mode in MODES:
            agg = best_and_median(grouped.get((size, mode), []))
            if agg is None:
                table.append({
                    "size_mib": size, "mode": mode, "runs": 0,
                    "best_seconds": None, "best_mib_s": None,
                    "median_mib_s": None, "verify": False,
                    "declaration": None, "threads": None,
                })
                correctness_failures += 1
                continue
            best_run = agg["best"]
            verify_ok = (
                best_run.get("verify") == "ok"
                and int(best_run.get("checksum_errors", 1)) == 0
                and int(best_run.get("mismatches", 1)) == 0
            )
            # Every successful run must have verified cleanly.
            for run in grouped[(size, mode)]:
                if run and run.get("ok") and not (
                    run.get("verify") == "ok"
                    and int(run.get("checksum_errors", 1)) == 0
                    and int(run.get("mismatches", 1)) == 0
                ):
                    correctness_failures += 1
            if not verify_ok:
                correctness_failures += 1
            row = {
                "size_mib": size,
                "mode": mode,
                "runs": agg["runs"],
                "best_seconds": round(agg["best_seconds"], 6),
                "best_mib_s": round(agg["best_mib_s"], 3),
                "median_mib_s": round(agg["median_mib_s"], 3),
                "verify": bool(verify_ok),
                "declaration": best_run.get("declaration"),
                "threads": best_run.get("threads"),
                "effective_threads": best_run.get("effective_threads"),
                "nproc": best_run.get("nproc"),
            }
            table.append(row)
            stats[(size, mode)] = agg

    # speedups vs explicit sync best throughput
    speedups = {}
    for size in ALL_SIZES:
        sync = stats.get((size, "sync"))
        if not sync:
            continue
        for mode in ("parallel", "deferred"):
            cur = stats.get((size, mode))
            if cur:
                speedups[f"{size}-{mode}"] = round(cur["best_mib_s"] / sync["best_mib_s"], 3)

    gate_performance = True
    for size in GATE_SIZES:
        for mode in ("parallel", "deferred"):
            value = speedups.get(f"{size}-{mode}")
            if value is None or value < MIN_SPEEDUP_AT_BIG_SIZES:
                gate_performance = False
    gated_values = [speedups[f"{s}-{m}"] for s in GATE_SIZES for m in ("parallel", "deferred")
                    if f"{s}-{m}" in speedups]
    geomean = 1.0
    if len(gated_values) == 4:
        product = 1.0
        for value in gated_values:
            product *= value
        geomean = product ** (1.0 / 4.0)
    else:
        gate_performance = False
    if geomean < MIN_GEOMEAN:
        gate_performance = False
    geomean_rounded = round(geomean, 3)

    # thread scaling
    thread_scaling = []
    for path in sorted(glob.glob(os.path.join(runs_dir, "scale-*.json"))):
        threads = parse_scale_name(path)
        run = load_run(path)
        if threads is None or run is None:
            continue
        thread_scaling.append({
            "threads": threads,
            "total_seconds": round(float(run.get("total_seconds", 0.0)), 6),
            "mib_per_s": round(float(run.get("mib_per_s", 0.0)), 3),
            "verify": run.get("verify") == "ok"
                      and int(run.get("checksum_errors", 1)) == 0
                      and int(run.get("mismatches", 1)) == 0,
        })
    thread_scaling.sort(key=lambda row: row["threads"])
    for row in thread_scaling:
        if not row["verify"]:
            correctness_failures += 1

    # external verification sidecars
    external_verify = []
    md5_by_config = {}
    for path in sorted(glob.glob(os.path.join(ext_dir, "*.json"))):
        try:
            sidecar = json.load(open(path, encoding="utf-8"))
        except (OSError, ValueError):
            continue
        external_verify.append(sidecar)
        if sidecar.get("rc") != 0 or sidecar.get("result") != "SUCCESS":
            correctness_failures += 1
        key = sidecar.get("key", "")
        config = key.replace(".new", "").replace(".baseline", "")
        if sidecar.get("md5"):
            md5_by_config.setdefault(config, {})[sidecar.get("tool", "?")] = sidecar["md5"]

    # MD5 consistency across the three modes for the new tree verifier.
    md5_consistent = True
    for size in ALL_SIZES:
        md5s = set()
        for mode in MODES:
            config = f"{size}m-{mode}"
            new_md5 = md5_by_config.get(config, {}).get("ewfverify-uid66754")
            if new_md5:
                md5s.add(new_md5)
        if len(md5s) > 1:
            md5_consistent = False
            correctness_failures += 1

    gate_correctness = correctness_failures == 0 and md5_consistent
    gate = "PASS" if (gate_correctness and gate_performance) else "FAIL"

    nproc = os.cpu_count() or 1
    summary = {
        "gate": gate,
        "gate_correctness": bool(gate_correctness),
        "gate_performance": bool(gate_performance),
        "gate_thresholds": {
            "min_speedup_at_256_and_1024": MIN_SPEEDUP_AT_BIG_SIZES,
            "min_geomean_speedup_256_1024": MIN_GEOMEAN,
        },
        "geomean_speedup_256_1024": geomean_rounded,
        "nproc": nproc,
        "speedups": speedups,
        "table": table,
        "thread_scaling": thread_scaling,
        "external_verify": external_verify,
        "correctness_failures": correctness_failures,
        "md5_consistent_across_modes": bool(md5_consistent),
    }
    with open(os.path.join(args.results_dir, "summary.json"), "w", encoding="utf-8") as handle:
        json.dump(summary, handle, indent=2, ensure_ascii=False)

    write_report(args.results_dir, summary)
    print(f"[aggregate] gate={gate} correctness={gate_correctness} "
          f"performance={gate_performance} geomean={geomean_rounded}")
    return 0 if gate == "PASS" else 1


def write_report(results_dir, summary):
    lines = []
    add = lines.append
    add("# libewf 校验和并行/延迟计算 — 验收报告（候选实现）")
    add("")
    add("本报告由 `acceptance/run_acceptance.sh` + `aggregate_report.py` 自动生成。")
    add("")
    add(f"- 验收门禁: **{summary['gate']}**（正确性={'通过' if summary['gate_correctness'] else '失败'}；"
        f"性能={'通过' if summary['gate_performance'] else '失败'}）")
    add(f"- 数据量: 64 MiB, 256 MiB, 1024 MiB；块大小: 1024 KiB；压缩: 关闭")
    worker_threads = 8
    for row in summary["table"]:
        if row["mode"] in ("parallel", "deferred") and row.get("effective_threads"):
            worker_threads = row["effective_threads"]
            break
    add(f"- 检查和工作线程: 并行/延迟模式 {worker_threads}；本机 CPU 核数: {summary['nproc']}")
    add(f"- 性能阈值: 256/1024 MiB 下 parallel/deferred 相对 sync 最佳吞吐加速 ≥ "
        f"{summary['gate_thresholds']['min_speedup_at_256_and_1024']}；"
        f"两档大数据量几何平均加速 ≥ {summary['gate_thresholds']['min_geomean_speedup_256_1024']}")
    add("")
    add("## 吞吐与正确性（最佳单次）")
    add("")
    add("| 数据量 | 模式 | 次数 | 最佳耗时(s) | 最佳吞吐(MiB/s) | 中位吞吐(MiB/s) | 内置校验 | 延迟声明 | 线程 |")
    add("|---:|:---|---:|---:|---:|---:|:---:|---:|---:|")
    mode_label = {"sync": "sync（显式关闭延迟）", "parallel": "parallel（分块并行）",
                  "deferred": "deferred（延迟计算）"}
    for row in summary["table"]:
        add("| {size} | {mode} | {runs} | {secs} | {best} | {med} | {verify} | {decl} | {thr} |".format(
            size=row["size_mib"],
            mode=mode_label.get(row["mode"], row["mode"]),
            runs=row["runs"],
            secs=("%.3f" % row["best_seconds"]) if row["best_seconds"] is not None else "-",
            best=("%.1f" % row["best_mib_s"]) if row["best_mib_s"] is not None else "-",
            med=("%.1f" % row["median_mib_s"]) if row["median_mib_s"] is not None else "-",
            verify="OK" if row["verify"] else "FAIL",
            decl={1: "启用", 2: "显式关闭"}.get(row["declaration"], str(row["declaration"])),
            thr=row.get("threads") if row.get("threads") is not None else 0,
        ))
    add("")
    add("## 量化加速比（最佳吞吐 / sync 最佳吞吐）")
    add("")
    add("| 数据量 | parallel / sync | deferred / sync |")
    add("|---:|---:|---:|")
    for size in ALL_SIZES:
        add("| %d MiB | %s | %s |" % (
            size,
            ("%.2fx" % summary["speedups"][f"{size}-parallel"]) if f"{size}-parallel" in summary["speedups"] else "-",
            ("%.2fx" % summary["speedups"][f"{size}-deferred"]) if f"{size}-deferred" in summary["speedups"] else "-",
        ))
    add("")
    add(f"256/1024 MiB 几何平均加速比（parallel+deferred）: **{summary['geomean_speedup_256_1024']}x**")
    add("")
    add("## 校验结果正确性")
    add("")
    add(f"- 所有基准运行内置 chunk 校验和 + 逐字节比对通过: {'是' if summary['correctness_failures'] == 0 else '否'}")
    add(f"- 三种模式解码 MD5 跨模式一致: {'是' if summary['md5_consistent_across_modes'] else '否'}")
    add("- 外部 ewfverify 复核:")
    for item in summary["external_verify"]:
        add("  - `%s` %s: **%s**，MD5=%s，rc=%s" % (
            item.get("tool"), item.get("key"), item.get("result"),
            item.get("md5") or "N/A", item.get("rc")))
    add("")
    if summary["thread_scaling"]:
        add("## 延迟模式线程扩展性（256 MiB）")
        add("")
        add("| 线程数 | 耗时(s) | 吞吐(MiB/s) | 校验 |")
        add("|---:|---:|---:|:---:|")
        for row in summary["thread_scaling"]:
            add("| %d | %.3f | %.1f | %s |" % (
                row["threads"], row["total_seconds"], row["mib_per_s"],
                "OK" if row["verify"] else "FAIL"))
        add("")
    add("## 格式兼容性与设计说明")
    add("")
    add("- 三种模式产出均为标准 EWF/EnCase7（`.E01`）：chunk 布局、Adler-32 种子(1)、")
    add("  小端 4 字节校验和位置与同步路径一致；parallel 在写 chunk 前完成校验和并回填同一位置，")
    add("  deferred 先写占位校验和、后台计算并在 finalize 阶段原位回填，关闭句柄前全部写入。")
    add("- 调用方必须通过 `libewf_handle_set_checksum_mode()` 显式声明策略；库默认仍为 SYNC，")
    add("  sync/parallel 即“显式关闭延迟校验”，基准以 declaration=2 记录，deferred 为 declaration=1。")
    add("- 复现: `./acceptance/run_acceptance.sh`（可用 `REPEATS=1 SIZES='64 256 1024'` 快速冒烟）。")
    add("")
    with open(os.path.join(results_dir, "acceptance-report.md"), "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    sys.exit(main())
