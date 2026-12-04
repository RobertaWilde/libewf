# libewf 校验和分块并行 / 延迟计算 — 验收工具

本目录包含 uid66754 任务的验收 harness：

- `ewf_checksum_bench.c`：基于 libewf 公共 API 的吞吐/正确性基准工具。
  以 1024 KiB 块、关闭压缩写入确定性数据源的标准 EnCase7（`.E01`）镜像；
  每次运行后可选（默认验收脚本开启）重新以只读方式打开镜像，由库内 chunk
  校验和校验全部数据并逐字节比对确定性数据源。
- `run_acceptance.sh`：编译 bench、按 64/256/1024 MiB ×
  `sync|parallel|deferred` 三模式重复运行（默认每配置 3 次，取最佳吞吐），
  用树内 `ewfverify` 与（可选）未修改的基线 `ewfverify` 交叉复核最佳镜像，
  并做 256 MiB 延迟模式线程扩展性扫描，最后调用聚合脚本。
- `aggregate_report.py`：汇总 `results/runs/*.json` 与
  `results/external/*.json`，产出 `results/summary.json` 与
  `results/acceptance-report.md`，并执行门禁判定。

## 三种模式与显式声明

| 模式 | API | 校验和计算时机 | 完整性语义 | 报告 declaration |
|---|---|---|---|
| `sync` | `libewf_handle_set_checksum_mode(h, LIBEWF_CHECKSUM_MODE_SYNC, 0)` | 写线程内联 Adler-32（历史行为） | chunk 写入前完成 | 2（显式关闭延迟） |
| `parallel` | `..._PARALLEL, threads` | 工作线程池并发计算，窗口流水线保序；写 chunk 前等待并附加校验和 | 与 sync 产出逐字节同构 | 2（显式关闭延迟） |
| `deferred` | `..._DEFERRED, threads` | 后台线程计算，先写占位校验和，finalize 阶段原位回填 | 关闭句柄成功后校验和才全部保证 | 1（启用延迟） |

`--mode` 是 bench 的必填参数，库默认策略保持 `SYNC`；调用方必须显式声明
策略，“关闭延迟校验”（sync/parallel）同样是显式调用
`libewf_handle_set_checksum_mode()`，结果记入 `declaration` 字段。

## 复现

```bash
cd <repo>
./acceptance/run_acceptance.sh                 # 默认 64/256/1024，每配置 3 次
REPEATS=5 ./acceptance/run_acceptance.sh       # 更稳的最佳值
REPEATS=1 SIZES='64' SKIP_THREAD_SCALE=1 ./acceptance/run_acceptance.sh  # 冒烟

# 可选：用未修改的基线 libewf ewfverify 做格式兼容交叉验证
BASELINE_EWFVERIFY=/path/to/baseline/ewfverify \
BASELINE_LD_LIBRARY_PATH=/path/to/baseline/libdir \
  ./acceptance/run_acceptance.sh
```

产物：

- `acceptance/results/runs/<size>m-<mode>-r<i>.json`：每次运行的计时/吞吐/校验 JSON；
- `acceptance/results/external/<config>.{new,baseline}.json` 与 `.txt`：外部复核；
- `acceptance/results/summary.json`、`acceptance/results/acceptance-report.md`；
- 脚本末尾把报告复制到 `artifacts/acceptance/candidate-acceptance-report.md`
  与 `candidate-summary.json`。

## 门禁

- 正确性：所有运行 `verify=="ok"`、`checksum_errors==0`、`mismatches==0`；
  外部 `ewfverify` 全部 `SUCCESS`；同一数据量三模式解码 MD5 一致。
- 性能：256/1024 MiB 下 `parallel/sync` 与 `deferred/sync` 最佳吞吐加速均 ≥ 1.15；
  四个加速比的几何平均 ≥ 1.20。

镜像工作目录默认 `/dev/shm/libewf-checksum-acceptance`（tmpfs），可用
`WORKDIR` 覆盖；每配置外部复核后即删除该配置的运行镜像以控制占用。
