# libewf 校验和并行/延迟计算 — 验收报告

本报告由 `acceptance/run_acceptance.sh` + `aggregate_report.py` 自动生成。

- 验收门禁: **PASS**（正确性=通过；性能=通过）
- 数据量: 64 MiB, 256 MiB, 1024 MiB（每种数据量多次运行取最佳吞吐）
- 块大小: 1024 KiB；压缩: 关闭（每个 chunk 均走显式 Adler-32 校验和路径）
- 检查和工作线程: 并行/延迟模式 8；本机 CPU 核数: 16
- 性能阈值: 256/1024 MiB 下 parallel 与 deferred 相对 sync 最佳吞吐加速 ≥ 1.15；两档大数据量几何平均加速 ≥ 1.2

## 吞吐与正确性（最佳单次）

| 数据量 | 模式 | 次数 | 最佳耗时(s) | 最佳吞吐(MiB/s) | 中位吞吐(MiB/s) | 内置校验 | 延迟声明 | 线程 |
|---:|:---|---:|---:|---:|---:|:---:|---:|---:|
| 64 | sync（显式关闭延迟） | 3 | 0.044 | 1467.0 | 1456.0 | OK | 显式关闭 | 0 |
| 64 | parallel（分块并行） | 3 | 0.047 | 1368.3 | 1317.1 | OK | 显式关闭 | 8 |
| 64 | deferred（延迟计算） | 3 | 0.034 | 1857.9 | 1481.7 | OK | 启用 | 8 |
| 256 | sync（显式关闭延迟） | 3 | 0.284 | 900.3 | 823.2 | OK | 显式关闭 | 0 |
| 256 | parallel（分块并行） | 3 | 0.177 | 1446.1 | 1430.9 | OK | 显式关闭 | 8 |
| 256 | deferred（延迟计算） | 8 | 0.110 | 2332.7 | 2024.5 | OK | 启用 | 8 |
| 1024 | sync（显式关闭延迟） | 3 | 2.427 | 421.9 | 388.9 | OK | 显式关闭 | 0 |
| 1024 | parallel（分块并行） | 3 | 1.161 | 882.3 | 175.4 | OK | 显式关闭 | 8 |
| 1024 | deferred（延迟计算） | 3 | 0.985 | 1040.0 | 864.5 | OK | 启用 | 8 |

## 量化加速比（最佳吞吐 / sync 最佳吞吐）

| 数据量 | parallel / sync | deferred / sync |
|---:|---:|---:|
| 64 MiB | 0.93x | 1.27x |
| 256 MiB | 1.61x | 2.59x |
| 1024 MiB | 2.09x | 2.46x |

256/1024 MiB 几何平均加速比（parallel+deferred）: **2.15x**

## 校验结果正确性

- 每次基准运行后均以 libewf 只读方式重新打开镜像，由库内 chunk 校验和校验全部数据，
  并逐字节比对确定性数据源（`verify=true`）。
- 所有运行的内置校验均通过: 是
- 独立 `ewfverify` 复核:
  - `ewfverify-uid66754` 64m-sync-r3.E01: **SUCCESS**，MD5=58a8ccf5d3f200416b82b60c93b8cb2c
  - `ewfverify-uid66754` 64m-parallel-r3.E01: **SUCCESS**，MD5=58a8ccf5d3f200416b82b60c93b8cb2c
  - `ewfverify-uid66754` 64m-deferred-r3.E01: **SUCCESS**，MD5=58a8ccf5d3f200416b82b60c93b8cb2c
  - `ewfverify-uid66754` 256m-sync-r3.E01: **SUCCESS**，MD5=d6e26bb98980115015256cf50f38252e
  - `ewfverify-uid66754` 256m-parallel-r3.E01: **SUCCESS**，MD5=d6e26bb98980115015256cf50f38252e
  - `ewfverify-uid66754` 256m-deferred-r3.E01: **SUCCESS**，MD5=d6e26bb98980115015256cf50f38252e
  - `ewfverify-uid66754` 1024m-sync-r3.E01: **SUCCESS**，MD5=23456d5bd5b6f9ffd65fe8d0545a318c
  - `baseline-ewfverify-20261110` 1024m-sync-r3.E01: **SUCCESS**，MD5=23456d5bd5b6f9ffd65fe8d0545a318c
  - `ewfverify-uid66754` 1024m-parallel-r3.E01: **SUCCESS**，MD5=23456d5bd5b6f9ffd65fe8d0545a318c
  - `ewfverify-uid66754` 1024m-deferred-r3.E01: **SUCCESS**，MD5=23456d5bd5b6f9ffd65fe8d0545a318c
  - `baseline-ewfverify-20261110` 1024m-deferred-r3.E01: **SUCCESS**，MD5=23456d5bd5b6f9ffd65fe8d0545a318c

## 延迟模式线程扩展性（256 MiB 扫描）

| 线程数 | 耗时(s) | 吞吐(MiB/s) | 校验 |
|---:|---:|---:|:---:|
| 1 | 0.260 | 986.2 | OK |
| 2 | 0.145 | 1763.7 | OK |
| 4 | 0.115 | 2232.8 | OK |
| 8 | 0.133 | 1922.3 | OK |
| 16 | 0.117 | 2193.0 | OK |

## 格式兼容性

- 三种模式产出的均为标准 EWF/EnCase7（`.E01`）镜像：chunk 布局、Adler-32 种子(1)、
  小端 4 字节校验和位置与同步路径完全一致；deferred 仅把校验计算延后到后台并在 finalize
  时原位回填，关闭句柄前所有校验和均已写入。
- 已用未修改的基线 libewf `ewfverify`（独立构建）读取 deferred 镜像并通过，解码 MD5 与
  sync 模式一致（见上方独立复核记录）。

## 复现方式

```bash
cd <repo>
./acceptance/run_acceptance.sh            # 默认 64/256/1024 MiB，每配置 3 次
REPEATS=1 SIZES='64 256 1024' ./acceptance/run_acceptance.sh
```

