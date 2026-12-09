# robust-psd-c

[English](README.md) | 简体中文

[![CI](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml/badge.svg)](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml) [![许可证 MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE) ![C99](https://img.shields.io/badge/standard-C99-blue.svg) ![核心零堆分配](https://img.shields.io/badge/core-zero%20heap-green.svg)

`robust-psd-c` v0.2.0 从流式样本组成的有限记录中估计单边功率谱密度（PSD）。配套研究仓库提供 Python 估计器和实验流程。本项目将这些算法移植到 C99，增加了大小有界的调用方工作区、采样序号约定，以及供 Python 验证使用的定宽 ABI。[robust-psd-bench](https://github.com/speakershaha/robust-psd-bench)

## 数据流

```mermaid
flowchart LR
    Input["样本块 + first_sample + 标志"] --> Ring["环形缓冲与断流保护"]
    Ring --> FFT["周期 Hann 窗与基 2 FFT"]
    FFT --> Matrix["单边周期图矩阵"]
    FFT --> Energy["加窗帧能量"]
    Matrix --> Mean["均值 Welch"]
    Matrix --> Median["偏差校正中位数 Welch"]
    Matrix --> Blind["Blind MAD-Schwock Welch"]
    Energy --> MAD["下尾 MAD 与污染比例估计"]
    MAD --> Blind
```

先调用 `rpsd_workspace_size_bytes` 查询工作区大小，再用 `rpsd_init` 初始化，通过 `rpsd_push_samples_at` 送入样本块。首块序号建立起点。序号向前跳变或收到断流标志后，必须重新积满一帧连续样本。重复包和倒序包在改变状态前返回 `RPSD_ESEQUENCE`。削顶标志会累加块级遥测计数。通过 `rpsd_get_psd` 选择估计器，使用 `rpsd_get_mask` 或 `rpsd_get_stats` 读取诊断信息。调用 `rpsd_reset` 可以复用工作区开始新记录。[公开 C API](include/rpsd.h) · [ABI v1](include/rpsd_abi.h)

Blind MAD-Schwock 在加窗能量的对数上识别高能帧，以标记比例估计污染程度。它在每个频点取全部完整帧的中位数，再除以由估计干净帧数和分位点决定的有限样本校正因子。

## RAM 与内存分配

v0.1.0 基线在 x86-64 Windows 上使用 GCC 16.2.0 实测，配置为 `N = 256`、`hop = 128`、`Kmax = 63`。工作区可以是静态字节数组。输出行是调用方请求相应结果时所需的空间。估算设备 RAM 时还要计入输入缓冲、应用状态及整条调用链的栈占用。

| 区域 | 字节 |
| --- | ---: |
| 上下文及元数据 | 248 |
| 样本环形缓冲 | 2,048 |
| Hann 系数 | 2,048 |
| FFT 旋转因子，实部和虚部 | 2,048 |
| FFT 工作数组，实部和虚部 | 4,096 |
| 周期图矩阵 | 65,016 |
| 帧能量 | 504 |
| 排序暂存区 | 504 |
| 内部掩码 | 63 |
| 最坏情况下的起始对齐余量 | 7 |
| **工作区合计** | **76,582** |
| 核心静态库 `.data` / `.bss` | 0 / 0 |
| 核心最大单函数栈帧，`rpsd_v1_batch` 和 `rpsd_init_context` | 448 |
| 调用方 PSD 输出 | 1,032 |
| 调用方掩码输出 | 63 |
| 调用方统计输出 | 80 |

`nm -u build/librpsd.a` 未发现 `malloc`、`calloc`、`realloc` 或 `free` 等堆分配符号。核心在工作区暂存数组上进行迭代式原位堆排序。HIL 和性能测试程序在主机侧自行分配缓冲区。节大小取自静态库的 `size -A` 输出，栈数据取自 `-fstack-usage`，后者报告单个编译函数的栈帧。

## 主机计时

v0.1.0 基线的环境为 Intel Core Ultra 9 275HX、Windows x86-64、MSYS2 UCRT64 GCC 16.2.0，编译选项为 `-std=c99 -Wall -Wextra -Werror -pedantic -O2 -ffp-contract=off`。帧配置与 RAM 表一致，`fs = 1024 Hz`。本次运行计量 120 条记录，预热 5 条。逐帧查询覆盖记录从短到长的全过程。记录末查询从新建且未缓存查询结果的记录开始。

| 操作 | 测量次数 | P50 (µs) | P95 (µs) | P99 (µs) |
| --- | ---: | ---: | ---: | ---: |
| 送入完整记录 | 120 | 93.800 | 105.600 | 166.200 |
| 送入产生一帧的样本块 | 7,560 | 1.500 | 1.600 | 2.100 |
| 记录末查询均值 | 120 | 12.900 | 13.900 | 15.700 |
| 逐帧查询均值 | 7,560 | 4.900 | 12.200 | 16.300 |
| 记录末查询中位数 | 120 | 128.400 | 145.700 | 239.400 |
| 逐帧查询中位数 | 7,560 | 58.800 | 128.400 | 166.600 |
| 记录末查询 Blind MAD-Schwock | 120 | 130.500 | 143.100 | 220.800 |
| 逐帧查询 Blind MAD-Schwock | 7,560 | 58.900 | 129.100 | 170.200 |

累加直流分量所得校验和为 `14.859298382380956`。以上耗时反映本次主机运行。

## Python ↔ C99 黄金比对

v0.1.0 的 x86-64 Q1 比对使用保留的测试种子 `30000:30128`（右端不含），覆盖 128 个种子、9 个工况和 1,152 条生成记录。`L` 为注入突发的样本长度，`L = 0` 为干净对照。三种估计器都经过批处理、逐样本、随机分块和整帧四条路径比对，四条 C 路径输出的 PSD 逐位一致。频带指标先计算 C 和 Python 各自对参考 PSD 在 64–448 Hz 内的 dB 平均绝对误差，再取两者差值的绝对值。

| Q1 工况 L | 最大频点误差 (dB) | 最大频带 MAE 差值 (dB) | 掩码一致率 | 最大 Δp̂ |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 1.63935669e-14 | 3.33066907e-15 | 100% | 0 |
| 1 | 1.49470757e-14 | 5.32907052e-15 | 100% | 0 |
| 4 | 1.68757307e-14 | 5.32907052e-15 | 100% | 0 |
| 8 | 1.73578944e-14 | 5.32907052e-15 | 100% | 0 |
| 16 | 3.27871339e-14 | 2.44249065e-15 | 100% | 0 |
| 32 | 2.70011691e-14 | 1.99840144e-15 | 100% | 0 |
| 64 | 3.32692976e-14 | 2.55351296e-15 | 100% | 0 |
| 128 | 3.42336251e-14 | 2.99760217e-15 | 100% | 0 |
| 256 | 2.50725141e-14 | 2.55351296e-15 | 100% | 0 |

Q1 每个工况汇总 1,536 次 PSD 比较和 96,768 次掩码位比较。计入 25 个边界样例后，GCC 的 bench 模式通过 14,124 次 PSD 比较和 874,656 次掩码位比较。全量最大频点误差为 `3.42336251e-14 dB`，最大频带 MAE 差值为 `7.10542736e-15 dB`。GCC 和 MSVC 19.52.37029 的 standalone 运行各自通过 1,056 次 PSD 比较和 51,372 次掩码位比较，最大频点误差均为 `3.37514613e-14 dB`，最大 Δp̂ 均为零。bench 模式 JSON 的 `per_condition` 提供按工况汇总的种子记录统计。

## 无硬件 HIL

确定性的传感器测试台在 GCC 和 MSVC 下均通过，每次写出 287 行事件。测试台调用流式 API，检查协议行为、PSD 数值和测试台告警状态机。

| 故障 | 观测结果 |
| --- | --- |
| 单样本毛刺 | Hann 窗首点会掩盖毛刺，窗中心的毛刺触发 `ALARM`，有重叠的样例标记了两帧。 |
| 等能量突发 | 长度 1、16、64 和 256 的突发均触发 `ALARM`。最短样例标记一帧，其余各标记三帧。 |
| 掉样与断流 | 缺失 1、128 和 257 个样本以及显式断流均要求重新积满连续帧。重复包和倒序包被拒绝。 |
| ADC 削顶 | 正轨、负轨、交替触轨样例与基准能量相同。削顶标志触发 `ALARM`，MAD 标记帧数为零。 |

测试台从 `WARMUP` 开始，新标记帧或削顶元数据触发 `ALARM`，连续三帧通过检查后进入 `TRACKING`。断流使测试台回到 `WARMUP`。`manifest.json` 记录配置与测试结果，`events.csv` 记录每次操作、返回状态、状态迁移、帧数及遥测数据。

## ARM Cortex-M4F 交叉编译与 QEMU 实跑验证

CI 第 48245298361 次运行对应提交 `a4d2b8df548c64a212e68763b58225b522540157`，使用 `arm-none-eabi-gcc (15:14.2.rel1-1) 14.2.1 20241119` 和 `QEMU emulator version 10.2.1 (Debian 1:10.2.1+ds-1ubuntu3.4)`。[CI 运行记录](https://github.com/speakershaha/robust-psd-c/actions/runs/48245298361)

C99 编译选项为 `-mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16 -Os -ffunction-sections -fdata-sections -Wall -Wextra -Werror -pedantic -ffp-contract=off`。固件沿用相同目标选项，链接时使用 `-nostartfiles --specs=nosys.specs -Wl,--gc-sections -Wl,--wrap=__errno -T embedded/mps2_an386.ld`。[CMake 工具链](cmake/arm-none-eabi-cortex-m4.cmake) · [构建配置](CMakeLists.txt)

`librpsd_static.a` 各目标文件的节大小如下，单位为字节。Berkeley 格式的 `text` 列统计这些目标文件中 `.text` 和 `.text.*` 的代码字节数。

| 静态库成员 | `text` | `.rodata` | `.isr_vector` | `.ARM.exidx` | `.data` | `.bss` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `rpsd.c.obj` | 1,754 | 0 | 0 | 0 | 0 | 0 |
| `ring.c.obj` | 550 | 0 | 0 | 0 | 0 | 0 |
| `fft_radix2.c.obj` | 518 | 0 | 0 | 0 | 0 | 0 |
| `periodogram.c.obj` | 736 | 0 | 0 | 0 | 0 | 0 |
| `welch.c.obj` | 672 | 0 | 0 | 0 | 0 | 0 |
| `blind_mad.c.obj` | 808 | 0 | 0 | 0 | 0 | 0 |
| `abi.c.obj` | 592 | 0 | 0 | 0 | 0 | 0 |
| **静态库合计** | **5,630** | **0** | **0** | **0** | **0** | **0** |

`rpsd_cm4_size_verify.elf` 的配置为 `N = 256`、`hop = 128`、`Kmax = 63`、`fs = 1024 Hz`，链接了三种估计器以及 `rpsd_get_mask`、`rpsd_get_stats` 和 `rpsd_reset`，无半主机或 stdio 依赖。下表取自 SysV 格式的 `size -A`，单位为字节。[体积验证固件](embedded/cm4_size_verify.c)

| 存储区域 | ELF 节 | 字节 |
| --- | --- | ---: |
| Flash | `.isr_vector` | 64 |
| Flash | `.text` | 15,440 |
| Flash | `.rodata` | 513 |
| Flash | `.ARM.exidx` | 8 |
| **Flash 各节合计** | **Berkeley `text`** | **16,025** |
| 静态 SRAM | `.data` | 0 |
| 静态 SRAM | `.bss` | 79,740 |
| **静态 SRAM 合计** | **`.data` + `.bss`** | **79,740** |

Berkeley 格式的 `dec` 合计为 95,765 B。`.bss` 包含调用方的 76,583 B 静态工作区数组、2,048 B 输入缓冲、1,032 B PSD 输出、63 B 掩码、8 B `volatile` 结果变量、4 B 裸机 `errno` 及对齐填充。栈占用另计。

静态库去掉 `abi.c.obj` 后，核心 C API 的 `text` 为 5,038 B。链接后的 `.text` 为 15,440 B，主要原因是 `fpv4-sp-d16` 只加速单精度 `float`，binary64 `double` 需要 `__aeabi_d*` 软浮点辅助函数及双精度 `libm` 例程（`cos`、`sin`、`sqrt`、`log`、`fma`、`frexp`、`ldexp`、`fmin`、`fmax`）。固件和启动代码也计入链接后的体积。`arm-none-eabi-nm -u` 确认静态库对 `malloc`、`calloc`、`realloc`、`free` 的符号引用为零。

`rpsd_cm4_qemu_test.elf` 在 `mps2-an386` 上用原生半主机运行，六项检查全部通过，退出码为 0。检查包括启动时初始化 `.data` 和 `.bss`、`N = 64` 的干净余弦、`N = 256` 的干净多频信号、突发掩码与抑制、次正规数下溢回归，以及流式断流、序号、削顶和重置。突发样例的掩码逐位一致（按帧序为 `001000010000010`），`flagged = 3`、`p_hat = 0.2`、`n_clean = 12`，所测频点相对均值 Welch 的突发抑制超过 100 倍。下溢样例输入 `2^-600`，得到精确 PSD `2^-178`。主机 `test_unit` 在 GCC、Clang、MSVC 和 MinGW 上复用其中五项检查，近似数值比对的相对容差为 `1e-12`。[共享检查](embedded/cm4_golden_checks.h)

```sh
arm-none-eabi-gcc --version
qemu-system-arm --version
cmake -S . -B build/cortex-m4 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi-cortex-m4.cmake \
  -DRPSD_BUILD_EMBEDDED_VERIFY=ON -DRPSD_BUILD_SHARED=OFF \
  -DRPSD_BUILD_BENCH=OFF -DBUILD_TESTING=OFF
cmake --build build/cortex-m4 --parallel
arm-none-eabi-nm -u build/cortex-m4/librpsd_static.a
arm-none-eabi-size --format=berkeley build/cortex-m4/librpsd_static.a
arm-none-eabi-size -A build/cortex-m4/librpsd_static.a
arm-none-eabi-size --format=berkeley build/cortex-m4/rpsd_cm4_size_verify.elf
arm-none-eabi-size -A build/cortex-m4/rpsd_cm4_size_verify.elf
timeout 30 qemu-system-arm -M mps2-an386 -cpu cortex-m4 -nographic \
  -semihosting-config enable=on,target=native -kernel build/cortex-m4/rpsd_cm4_qemu_test.elf
```

## 100k 属性与模糊压力测试

CI 第 48245298361 次运行使用默认种子 `0x5250534456303230`，执行 100,000 个用例及 1,740,906 次 API 调用，其中 1,006,319 次被接受、734,587 次被拒绝。查询成功时验证 PSD 有限且非负、掩码位有效。测试还检查缓冲区边界哨兵，在拒绝时逐字节比对工作区和带哨兵的输出缓冲快照。[模糊测试](tests/fuzz/test_fuzz.c) · [CI 运行记录](https://github.com/speakershaha/robust-psd-c/actions/runs/48245298361)

| 类别 | 用例数 |
| --- | ---: |
| 非有限值与带符号零 | 14,286 |
| 数值边界 | 14,286 |
| 全零帧和直流帧 | 14,286 |
| 掉样与序号 | 14,286 |
| ADC 削顶与标志 | 14,286 |
| 原生 API 校验 | 14,285 |
| ABI v1 校验 | 14,285 |
| **合计** | **100,000** |

Linux 启用 ASan 和 UBSan（`-fsanitize=address,undefined -fno-sanitize-recover=all`）时，GCC 用时 2.10 s，Clang 用时 1.14 s，均通过，未报告崩溃或 sanitizer 错误。无插桩的 Linux GCC、Clang 和 Windows MSVC、MinGW 任务也通过了 `test_fuzz`。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRPSD_SANITIZE=ON
cmake --build build --target test_fuzz --parallel
./build/test_fuzz --seed 0x5250534456303230 --iters 100000
```

## 构建与复现

```sh
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --config Release --parallel
ctest --test-dir build/cmake -C Release --output-on-failure
```

CI 工作流共七个任务。Linux 的 GCC 和 Clang 分别运行无插桩和启用 ASan、UBSan 的原生测试，其中包括 `test_fuzz`。Windows 运行 MSVC 和 MinGW，`arm-cortex-m4` 交叉编译固件、审计静态库并运行 QEMU 检查。Python 比对使用无 sanitizer 插桩的共享库。[CI 工作流](.github/workflows/ci.yml)

在 MSYS2 UCRT64 shell 中直接构建并生成报告

```bash
set -e
mkdir -p build
cflags=(-std=c99 -Wall -Wextra -Werror -pedantic -O2 -ffp-contract=off -Iinclude)
objects=()
for source in src/*.c; do
    object="build/$(basename "$source" .c).o"
    gcc "${cflags[@]}" -fstack-usage -c "$source" -o "$object"
    objects+=("$object")
done
ar rcs build/librpsd.a "${objects[@]}"
gcc "${cflags[@]}" -DRPSD_BUILD_SHARED -shared src/*.c -lm -o build/rpsd.dll
gcc "${cflags[@]}" tests/unit/test_unit.c build/librpsd.a -lm -o build/test_unit.exe
gcc "${cflags[@]}" tests/hil/test_hil.c build/librpsd.a -lm -o build/test_hil.exe
gcc "${cflags[@]}" bench/bench_rpsd.c build/librpsd.a -lm -o build/bench_rpsd.exe
nm -u build/librpsd.a
size -A build/librpsd.a
sort -k2,2nr build/*.su | head
./build/test_unit.exe
./build/test_hil.exe --out-dir build/hil
set -o pipefail
./build/bench_rpsd.exe | tee build/benchmark.txt
```

将研究仓库放在同级目录，从 PowerShell 运行 Python `ctypes` 比对。

```powershell
$python = '..\robust-psd-bench\.venv\Scripts\python.exe'
& $python -B tests/golden/compare.py --lib build/rpsd.dll --mode bench --seeds 30000:30128 --json-out build/golden-q1-test.json
& $python -B tests/golden/compare.py --lib build/rpsd.dll --mode standalone --seeds 10000:10007 --json-out build/golden-standalone.json
```

Standalone 模式也可以使用任何装有 NumPy 和 SciPy 的 Python 环境。用 MSVC 和 CMake 构建时传入 `--lib build/cmake/Release/rpsd.dll`，Linux 上用 CMake 构建时传入 `--lib build/cmake/librpsd.so`。

## 已知局限

- Binary64 `double` 保留了数值比对目标，在不少 MCU 上比 `float` 占用更多存储。修改精度前应在目标设备上测量误差和 RAM。
- 帧长与 FFT 长度相等并且均为 2 的幂。固定使用周期 Hann 窗，不做去趋势处理。
- 一条记录最多保存 `Kmax` 帧。调用方定义记录边界并执行重置。矩阵 RAM 随 `Kmax × (N/2 + 1)` 增长。
- 软件故障注入覆盖流式协议和测试台状态机。真实 ADC/DMA 时序、抖动和端到端延迟需要硬件实测。
- 污染达到或超过 50% 时，中位数可能失去干净参照，校正使用的有效污染比例封顶为 0.45。等能量且无标志的削顶可能漏过 MAD 检测，应把诊断掩码视为启发式结果。
