# robust-psd-c

English | [简体中文](README_CN.md)

[![CI](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml/badge.svg)](https://github.com/speakershaha/robust-psd-c/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE) ![C99](https://img.shields.io/badge/standard-C99-blue.svg) ![Zero heap](https://img.shields.io/badge/core-zero%20heap-green.svg)

`robust-psd-c` v0.1.0 estimates one-sided power spectral density (PSD) from finite records of streamed samples. It is the C99 implementation companion to [robust-psd-bench](https://github.com/speakershaha/robust-psd-bench), which contains the Python research estimators and experimental protocols. The C library adds bounded caller-owned storage, a sample sequence contract, and a fixed-width ABI for Python validation.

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

Measured on x86-64 Windows using GCC 16.2.0 at `N = 256`, `hop = 128`, and `Kmax = 63`. The workspace can be a statically allocated byte array. The output rows apply when the caller requests those outputs. Input, application state, and call-chain stack usage also belong in a device RAM budget.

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

Intel Core Ultra 9 275HX, Windows x86-64, MSYS2 UCRT64 GCC 16.2.0 with `-std=c99 -Wall -Wextra -Werror -pedantic -O2 -ffp-contract=off`. Geometry matches the RAM table at `fs = 1024 Hz`. This run used 120 measured records and 5 warm-up records. The per-frame query rows include queries as the record grows. Record-end queries start with a fresh, uncached record.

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

Q1 used held-out test seeds `30000:30128` (end exclusive), with 128 seeds, 9 conditions, and 1,152 generated records. `L` is the injected burst length in samples, with `L = 0` denoting the clean control. The test compares all three estimators across batch, sample-by-sample, random blocks, and whole frames. The PSDs from the four C paths agreed bit for bit. The band metric is the absolute difference between the C and Python mean absolute dB errors against the reference PSD over 64–448 Hz.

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

## Build and reproduce

```sh
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --config Release --parallel
ctest --test-dir build/cmake -C Release --output-on-failure
```

The CI workflow defines strict GCC, Clang, and MSVC jobs. Linux GCC and Clang also run native tests with ASan and UBSan. The Python comparison uses an unsanitized shared library.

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
