# robust-psd-c

English | [简体中文](README_CN.md)

[![CI](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml/badge.svg)](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE) ![C99](https://img.shields.io/badge/standard-C99-blue.svg) ![Zero heap](https://img.shields.io/badge/core-zero%20heap-green.svg)

`robust-psd-c` v0.2.0 estimates one-sided power spectral density (PSD) from finite records of streamed samples. It is the C99 implementation companion to [robust-psd-bench](https://github.com/speakershaha/robust-psd-bench), which contains the Python research estimators and experimental protocols. The C library adds bounded caller-owned storage, a sample sequence contract, and a fixed-width ABI for Python validation.

## Data path

```mermaid
flowchart LR
    Input["Sample blocks + first_sample + flags"] --> Ring["Ring buffer and gap guard"]
    Ring --> FFT["Periodic Hann and radix-2 FFT"]
    FFT --> Matrix["One-sided periodogram matrix"]
    FFT --> Energy["Tapered frame energy"]
    Matrix --> Mean["Mean Welch"]
    Matrix --> Median["Bias-corrected median Welch"]
    Matrix --> Blind["Blind MAD-Schwock Welch"]
    Energy --> MAD["Lower-tail MAD and contamination estimate"]
    MAD --> Blind
```

Query the workspace size with `rpsd_workspace_size_bytes`, initialize it with `rpsd_init`, and feed blocks through `rpsd_push_samples_at`. The first sequence number sets the origin. Forward jumps and discontinuity flags restart frame assembly with a full frame of contiguous samples. Duplicate and out-of-order blocks return `RPSD_ESEQUENCE` before state mutation. Clipping flags increment block telemetry. Call `rpsd_get_psd` to select an estimator and `rpsd_get_mask` or `rpsd_get_stats` for diagnostics. `rpsd_reset` starts a fresh record using the same workspace. [Public C API](include/rpsd.h) · [ABI v1](include/rpsd_abi.h)

Blind MAD-Schwock uses the high-energy mask to estimate contamination from tapered log energies. It divides the per-bin median of all complete frames by a finite-sample correction computed from the estimated clean count and quantile.

## RAM and allocation

The v0.1.0 baseline was measured on x86-64 Windows using GCC 16.2.0 at `N = 256`, `hop = 128`, and `Kmax = 63`. The workspace can be a statically allocated byte array. The output rows apply when the caller requests those outputs. Input, application state, and call-chain stack usage also belong in a device RAM budget.

| Region | Bytes |
| --- | ---: |
| Context and metadata | 248 |
| Sample ring | 2,048 |
| Hann coefficients | 2,048 |
| FFT twiddles, real and imaginary | 2,048 |
| FFT working arrays, real and imaginary | 4,096 |
| Periodogram matrix | 65,016 |
| Frame energies | 504 |
| Sorting scratch | 504 |
| Internal mask | 63 |
| Worst-case initial alignment padding | 7 |
| **Workspace total** | **76,582** |
| Core archive `.data` / `.bss` | 0 / 0 |
| Largest single core stack frame, `rpsd_v1_batch` and `rpsd_init_context` | 448 |
| Caller PSD output | 1,032 |
| Caller mask output | 63 |
| Caller stats output | 80 |

`nm -u build/librpsd.a` showed no heap-allocation symbols, including `malloc`, `calloc`, `realloc`, and `free`. The core uses an iterative in-place heapsort on workspace scratch. The HIL harness and benchmark allocate their own host-side buffers. Section sizes come from `size -A` on the static archive. Stack figures come from `-fstack-usage` and describe individual compiled functions.

## Host timing

The v0.1.0 baseline used an Intel Core Ultra 9 275HX, Windows x86-64, and MSYS2 UCRT64 GCC 16.2.0 with `-std=c99 -Wall -Wextra -Werror -pedantic -O2 -ffp-contract=off`. Geometry matches the RAM table at `fs = 1024 Hz`. This run used 120 measured records and 5 warm-up records. The per-frame query rows include queries as the record grows. Record-end queries start with a fresh, uncached record.

| Operation | Measurements | P50 (µs) | P95 (µs) | P99 (µs) |
| --- | ---: | ---: | ---: | ---: |
| Push complete record | 120 | 93.800 | 105.600 | 166.200 |
| Push block yielding one frame | 7,560 | 1.500 | 1.600 | 2.100 |
| Record-end mean query | 120 | 12.900 | 13.900 | 15.700 |
| Per-frame mean query | 7,560 | 4.900 | 12.200 | 16.300 |
| Record-end median query | 120 | 128.400 | 145.700 | 239.400 |
| Per-frame median query | 7,560 | 58.800 | 128.400 | 166.600 |
| Record-end Blind MAD-Schwock query | 120 | 130.500 | 143.100 | 220.800 |
| Per-frame Blind MAD-Schwock query | 7,560 | 58.900 | 129.100 | 170.200 |

The accumulated DC checksum was `14.859298382380956`. These timings measure host execution in this run.

## Python ↔ C99 golden comparison

The v0.1.0 x86-64 Q1 comparison used held-out test seeds `30000:30128` (end exclusive), with 128 seeds, 9 conditions, and 1,152 generated records. `L` is the injected burst length in samples, with `L = 0` denoting the clean control. The test compares all three estimators across batch, sample-by-sample, random blocks, and whole frames. The PSDs from the four C paths agreed bit for bit. The band metric is the absolute difference between the C and Python mean absolute dB errors against the reference PSD over 64–448 Hz.

| Q1 condition L | Max bin error (dB) | Max band MAE difference (dB) | Mask agreement | Max Δp̂ |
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

The Q1 table aggregates 1,536 PSD comparisons and 96,768 mask-bit comparisons per condition. Including 25 boundary fixtures, the GCC bench-mode run passed 14,124 PSD comparisons and 874,656 mask-bit comparisons. Its maximum bin error was `3.42336251e-14 dB` and its maximum band MAE difference was `7.10542736e-15 dB`. For GCC and MSVC 19.52.37029, each standalone run passed 1,056 PSD comparisons and 51,372 mask-bit comparisons. Both measured a maximum bin error of `3.37514613e-14 dB` and zero maximum Δp̂. The bench-mode JSON exposes seed-only aggregates under `per_condition`.

## Software-only HIL

The deterministic sensor harness passed on GCC and MSVC and wrote 287 event rows per run. It drives the stream API and checks protocol behavior, PSD values, and the harness alarm state machine.

| Fault | Observed behavior |
| --- | --- |
| Single-sample spike | Hann's first sample hid the spike. A center spike triggered `ALARM`. The overlap fixture flagged two frames. |
| Equal-energy burst | Lengths 1, 16, 64, and 256 triggered `ALARM`. The short fixture flagged one frame and each longer fixture flagged three. |
| Dropout and discontinuity | Gaps of 1, 128, and 257 samples and an explicit discontinuity forced contiguous refill. Duplicate and out-of-order blocks were rejected. |
| Clipping | Positive, negative, and alternating rails matched baseline energy in the fixture. The clipping flag triggered `ALARM` while MAD flagged zero frames. |

The harness starts in `WARMUP`, enters `ALARM` on a newly flagged frame or clipping metadata, and reaches `TRACKING` after three consecutive clear frames. A gap returns the harness to `WARMUP`. `manifest.json` summarizes geometry and outcomes. `events.csv` records each action, its status, the state transition, frame counts, and telemetry.

## ARM Cortex-M4F cross-compilation & QEMU verification

CI run 48245298361 at `a4d2b8df548c64a212e68763b58225b522540157` used `arm-none-eabi-gcc (15:14.2.rel1-1) 14.2.1 20241119` and `QEMU emulator version 10.2.1 (Debian 1:10.2.1+ds-1ubuntu3.4)`. [CI run](https://github.com/speakershaha/robust-psd-c/actions/runs/48245298361)

The C99 build uses `-mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16 -Os -ffunction-sections -fdata-sections -Wall -Wextra -Werror -pedantic -ffp-contract=off`. The firmware link uses the same target options with `-nostartfiles --specs=nosys.specs -Wl,--gc-sections -Wl,--wrap=__errno -T embedded/mps2_an386.ld`. [CMake toolchain](cmake/arm-none-eabi-cortex-m4.cmake) · [Build configuration](CMakeLists.txt)

`librpsd_static.a` contains the following section sizes in bytes. The Berkeley `text` column sums the code in `.text` and `.text.*` for these archive members.

| Archive member | `text` | `.rodata` | `.isr_vector` | `.ARM.exidx` | `.data` | `.bss` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `rpsd.c.obj` | 1,754 | 0 | 0 | 0 | 0 | 0 |
| `ring.c.obj` | 550 | 0 | 0 | 0 | 0 | 0 |
| `fft_radix2.c.obj` | 518 | 0 | 0 | 0 | 0 | 0 |
| `periodogram.c.obj` | 736 | 0 | 0 | 0 | 0 | 0 |
| `welch.c.obj` | 672 | 0 | 0 | 0 | 0 | 0 |
| `blind_mad.c.obj` | 808 | 0 | 0 | 0 | 0 | 0 |
| `abi.c.obj` | 592 | 0 | 0 | 0 | 0 | 0 |
| **Archive total** | **5,630** | **0** | **0** | **0** | **0** | **0** |

`rpsd_cm4_size_verify.elf` uses `N = 256`, `hop = 128`, `Kmax = 63`, and `fs = 1024 Hz`. It links all three estimators, `rpsd_get_mask`, `rpsd_get_stats`, and `rpsd_reset` without semihosting or stdio. The SysV `size -A` section sizes are in bytes. [Size verification firmware](embedded/cm4_size_verify.c)

| Memory | ELF section | Bytes |
| --- | --- | ---: |
| Flash | `.isr_vector` | 64 |
| Flash | `.text` | 15,440 |
| Flash | `.rodata` | 513 |
| Flash | `.ARM.exidx` | 8 |
| **Flash section total** | **Berkeley `text`** | **16,025** |
| Static SRAM | `.data` | 0 |
| Static SRAM | `.bss` | 79,740 |
| **Static SRAM total** | **`.data` + `.bss`** | **79,740** |

The Berkeley `dec` total is 95,765 B. The `.bss` contains a 76,583 B caller-owned workspace array, a 2,048 B input buffer, a 1,032 B PSD output, a 63 B mask, an 8 B volatile sink, a 4 B bare-metal `errno`, and alignment padding. Stack usage is additional.

The core C API accounts for 5,038 B of archive `text` excluding `abi.c.obj`. The linked `.text` grows to 15,440 B in large part because `fpv4-sp-d16` accelerates single-precision `float` and binary64 `double` requires `__aeabi_d*` software helpers and double-precision `libm` routines (`cos`, `sin`, `sqrt`, `log`, `fma`, `frexp`, `ldexp`, `fmin`, `fmax`). The linked figure also includes firmware and startup code. `arm-none-eabi-nm -u` found zero references to `malloc`, `calloc`, `realloc`, or `free` in the archive.

`rpsd_cm4_qemu_test.elf` passed six checks on `mps2-an386` with native semihosting and exited with code 0. It checked startup `.data` and `.bss`, a clean cosine at `N = 64`, a clean multi-tone at `N = 256`, burst masking and suppression, subnormal underflow, and stream discontinuity, sequence, clipping, and reset. The burst fixture matched all mask bits (`001000010000010` in frame order), `flagged = 3`, `p_hat = 0.2`, and `n_clean = 12`, with more than 100× suppression relative to Mean Welch at the checked bin. The underflow fixture with input `2^-600` produced the exact PSD `2^-178`. Host `test_unit` runs the five shared checks across GCC, Clang, MSVC, and MinGW, with relative tolerance `1e-12` for approximate numerical comparisons. [Shared checks](embedded/cm4_golden_checks.h)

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

## Property & fuzz stress testing

The default seed `0x5250534456303230` exercised 100,000 cases and 1,740,906 API calls in CI run 48245298361, with 1,006,319 accepted and 734,587 rejected calls. Successful queries check that PSD values are finite and non-negative and mask bits are valid. The test checks guard canaries and compares snapshots of the workspace and guarded outputs byte for byte on rejection. [Fuzz test](tests/fuzz/test_fuzz.c) · [CI run](https://github.com/speakershaha/robust-psd-c/actions/runs/48245298361)

| Category | Cases |
| --- | ---: |
| Nonfinite and signed zero | 14,286 |
| Numeric boundaries | 14,286 |
| Zero and DC frames | 14,286 |
| Dropouts and sequence | 14,286 |
| ADC clipping and flags | 14,286 |
| Native validation | 14,285 |
| ABI v1 validation | 14,285 |
| **Total** | **100,000** |

Linux ASan and UBSan (`-fsanitize=address,undefined -fno-sanitize-recover=all`) passed with GCC in 2.10 s and Clang in 1.14 s, with zero crashes or sanitizer findings. The unsanitized Linux GCC and Clang, Windows MSVC, and Windows MinGW jobs also passed `test_fuzz`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRPSD_SANITIZE=ON
cmake --build build --target test_fuzz --parallel
./build/test_fuzz --seed 0x5250534456303230 --iters 100000
```

## Build and reproduce

```sh
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --config Release --parallel
ctest --test-dir build/cmake -C Release --output-on-failure
```

The CI workflow has seven jobs. Linux GCC and Clang each run with sanitizers off and on, including `test_fuzz` under ASan and UBSan. Windows runs MSVC and MinGW, and `arm-cortex-m4` cross-builds the firmware, audits the archive, and runs the QEMU checks. The Python comparison uses an unsanitized shared library. [CI workflow](.github/workflows/ci.yml)

Direct build and artifact generation in an MSYS2 UCRT64 shell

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

Run the Python `ctypes` comparison from PowerShell with the benchmark repository beside this one.

```powershell
$python = '..\robust-psd-bench\.venv\Scripts\python.exe'
& $python -B tests/golden/compare.py --lib build/rpsd.dll --mode bench --seeds 30000:30128 --json-out build/golden-q1-test.json
& $python -B tests/golden/compare.py --lib build/rpsd.dll --mode standalone --seeds 10000:10007 --json-out build/golden-standalone.json
```

Standalone mode can also run with any Python environment that has NumPy and SciPy installed. Pass `--lib build/cmake/Release/rpsd.dll` for the MSVC CMake build or `--lib build/cmake/librpsd.so` for the Linux CMake build.

## Limits

- Binary64 `double` preserves the comparison target and costs more storage than `float` on many MCUs. Measure both numerical error and RAM on the target before changing precision.
- Frame length and FFT length are equal powers of two. The periodic Hann and no-detrend convention are fixed.
- A record holds at most `Kmax` complete frames. The caller sets the record boundary and resets it. The matrix makes RAM scale with `Kmax × (N/2 + 1)`.
- Software fault injection validates the stream contract and harness logic. Real ADC/DMA timing, jitter, and end-to-end latency require hardware measurements.
- At or beyond 50% contamination the median can lose its clean reference, and the correction caps its effective contamination at 0.45. Equal-energy unflagged clipping can escape the MAD detector. Treat the diagnostic mask as a heuristic.
