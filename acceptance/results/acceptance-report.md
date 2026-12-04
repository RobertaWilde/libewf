# libewf 校验和并行/延迟计算 — 验收报告（候选实现）

本报告由 `acceptance/run_acceptance.sh` + `aggregate_report.py` 自动生成。

- 验收门禁: **PASS**（正确性=通过；性能=通过）
- 数据量: 64 MiB, 256 MiB, 1024 MiB；块大小: 1024 KiB；压缩: 关闭
- 检查和工作线程: 并行/延迟模式 8；本机 CPU 核数: 16
- 性能阈值: 256/1024 MiB 下 parallel/deferred 相对 sync 最佳吞吐加速 ≥ 1.15；两档大数据量几何平均加速 ≥ 1.2

## 吞吐与正确性（最佳单次）

| 数据量 | 模式 | 次数 | 最佳耗时(s) | 最佳吞吐(MiB/s) | 中位吞吐(MiB/s) | 内置校验 | 延迟声明 | 线程 |
|---:|:---|---:|---:|---:|---:|:---:|---:|---:|
| 64 | sync（显式关闭延迟） | 5 | 0.365 | 175.4 | 158.1 | OK | 显式关闭 | 0 |
| 64 | parallel（分块并行） | 5 | 0.046 | 1403.0 | 1113.6 | OK | 显式关闭 | 8 |
| 64 | deferred（延迟计算） | 5 | 0.043 | 1499.5 | 1301.9 | OK | 启用 | 8 |
| 256 | sync（显式关闭延迟） | 5 | 0.150 | 1701.5 | 1487.7 | OK | 显式关闭 | 0 |
| 256 | parallel（分块并行） | 5 | 0.120 | 2129.8 | 1894.0 | OK | 显式关闭 | 8 |
| 256 | deferred（延迟计算） | 5 | 0.114 | 2236.8 | 1736.6 | OK | 启用 | 8 |
| 1024 | sync（显式关闭延迟） | 5 | 0.662 | 1547.6 | 1527.0 | OK | 显式关闭 | 0 |
| 1024 | parallel（分块并行） | 5 | 0.536 | 1910.4 | 1252.3 | OK | 显式关闭 | 8 |
| 1024 | deferred（延迟计算） | 5 | 0.466 | 2197.5 | 2150.1 | OK | 启用 | 8 |

## 量化加速比（最佳吞吐 / sync 最佳吞吐）

| 数据量 | parallel / sync | deferred / sync |
|---:|---:|---:|
| 64 MiB | 8.00x | 8.55x |
| 256 MiB | 1.25x | 1.31x |
| 1024 MiB | 1.23x | 1.42x |

256/1024 MiB 几何平均加速比（parallel+deferred）: **1.303x**

## 校验结果正确性

- 所有基准运行内置 chunk 校验和 + 逐字节比对通过: 是
- 三种模式解码 MD5 跨模式一致: 是
- 外部 ewfverify 复核:
  - `baseline-ewfverify-20261110` 1024m-deferred.baseline: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `ewfverify-uid66754` 1024m-deferred.new: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `baseline-ewfverify-20261110` 1024m-parallel.baseline: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `ewfverify-uid66754` 1024m-parallel.new: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `baseline-ewfverify-20261110` 1024m-sync.baseline: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `ewfverify-uid66754` 1024m-sync.new: **SUCCESS**，MD5=cdfca97ddb9533279a415364e12ffa2d，rc=0
  - `baseline-ewfverify-20261110` 256m-deferred.baseline: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `ewfverify-uid66754` 256m-deferred.new: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `baseline-ewfverify-20261110` 256m-parallel.baseline: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `ewfverify-uid66754` 256m-parallel.new: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `baseline-ewfverify-20261110` 256m-sync.baseline: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `ewfverify-uid66754` 256m-sync.new: **SUCCESS**，MD5=c1f68bfc12ada630c90c800c712317e6，rc=0
  - `baseline-ewfverify-20261110` 64m-deferred.baseline: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0
  - `ewfverify-uid66754` 64m-deferred.new: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0
  - `baseline-ewfverify-20261110` 64m-parallel.baseline: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0
  - `ewfverify-uid66754` 64m-parallel.new: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0
  - `baseline-ewfverify-20261110` 64m-sync.baseline: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0
  - `ewfverify-uid66754` 64m-sync.new: **SUCCESS**，MD5=3a9b07b78ade6ca5d585fd538213aa1a，rc=0

## 延迟模式线程扩展性（256 MiB）

| 线程数 | 耗时(s) | 吞吐(MiB/s) | 校验 |
|---:|---:|---:|:---:|
| 1 | 0.127 | 2022.2 | OK |
| 2 | 0.136 | 1885.8 | OK |
| 4 | 0.119 | 2155.9 | OK |
| 8 | 0.133 | 1923.1 | OK |
| 16 | 0.137 | 1864.2 | OK |

## 格式兼容性与设计说明

- 三种模式产出均为标准 EWF/EnCase7（`.E01`）：chunk 布局、Adler-32 种子(1)、
  小端 4 字节校验和位置与同步路径一致；parallel 在写 chunk 前完成校验和并回填同一位置，
  deferred 先写占位校验和、后台计算并在 finalize 阶段原位回填，关闭句柄前全部写入。
- 调用方必须通过 `libewf_handle_set_checksum_mode()` 显式声明策略；库默认仍为 SYNC，
  sync/parallel 即“显式关闭延迟校验”，基准以 declaration=2 记录，deferred 为 declaration=1。
- 复现: `./acceptance/run_acceptance.sh`（可用 `REPEATS=1 SIZES='64 256 1024'` 快速冒烟）。

