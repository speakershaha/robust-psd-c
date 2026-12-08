"""Compare four C input paths with either the bench package or a SciPy reference."""

import argparse
import ctypes as ct
import json
from pathlib import Path
import sys

import numpy as np
from scipy.fft import rfft, rfftfreq
from scipy.signal import get_window, welch
from scipy.special import digamma


F64 = ct.c_double
U8, U32, U64 = ct.c_uint8, ct.c_uint32, ct.c_uint64
F64P, U8P, VOID = ct.POINTER(F64), ct.POINTER(U8), ct.c_void_p
METHODS = ("mean", "median", "blind_mad")
PATHS = ("batch", "sample_by_sample", "random_blocks", "whole_frames")
DB_LIMIT = 1e-7
MAE_LIMIT = 1e-8
FRACTION_LIMIT = 1e-15
# PSD is quadratic in amplitude. This bound applies exclusively to known
# analytic nulls in the fixtures and accommodates FFT/window roundoff.
NULL_POWER_RATIO = 1e-28
CFG = dict(n=8192, active_samples=256, interference_rms=8)
LENGTHS = (1, 4, 8, 16, 32, 64, 128, 256)
CONDITIONS = (0, *LENGTHS)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


class Stats(ct.Structure):
    _fields_ = [(name, U64) for name in (
        "accepted_samples", "gaps", "missing_samples", "clipped_blocks"
    )] + [(name, U32) for name in (
        "frames", "flagged", "saturated", "n_clean"
    )] + [(name, F64) for name in (
        "p_hat", "p_eff", "q_eff", "bias_factor"
    )]


def bind(library):
    lib = ct.CDLL(str(library.resolve()))
    signatures = {
        "rpsd_abi_version": (U32, []),
        "rpsd_v1_size": (ct.c_int32, [U32, U32, U32, F64, ct.POINTER(U64)]),
        "rpsd_v1_init": (ct.c_int32, [VOID, U64, U32, U32, U32, F64, ct.POINTER(VOID)]),
        "rpsd_v1_push": (ct.c_int32, [VOID, F64P, U64, U64, U32]),
        "rpsd_v1_read": (ct.c_int32, [VOID, U32, F64P, U64, U8P, U64,
                                    ct.POINTER(U32), F64P]),
        "rpsd_v1_batch": (ct.c_int32, [VOID, U64, U32, U32, U32, F64, F64P, U64,
                                     U32, F64P, U64, U8P, U64, ct.POINTER(U32), F64P]),
        "rpsd_v1_reset": (ct.c_int32, [VOID]),
        "rpsd_push_frame": (ct.c_int, [VOID, F64P, ct.c_size_t]),
        "rpsd_get_stats": (ct.c_int, [VOID, ct.POINTER(Stats)]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(lib, name)
        function.restype = result
        function.argtypes = arguments
    require(lib.rpsd_abi_version() == 1, "unsupported C ABI version")
    return lib


def call(function, *args):
    status = function(*args)
    require(status == 0, f"{function.__name__} returned {status}")


def c_estimates(lib, trace, fs, n, hop):
    k = 1 + (len(trace) - n) // hop
    bins = n // 2 + 1
    length = U64()
    handle = VOID()
    config = (n, hop, k, fs)
    call(lib.rpsd_v1_size, *config, ct.byref(length))
    workspace = ct.create_string_buffer(length.value)
    storage = (workspace, length.value, *config)
    call(lib.rpsd_v1_init, *storage, ct.byref(handle))
    address = trace.ctypes.data

    def pointer(i):
        return ct.cast(address + i * trace.itemsize, F64P)

    for path in PATHS:
        call(lib.rpsd_v1_reset, handle)
        if path == "whole_frames":
            for start in range(0, len(trace) - n + 1, hop):
                call(lib.rpsd_push_frame, handle, pointer(start), n)
        elif path != "batch":
            rng = np.random.default_rng(88731)
            start = 0
            while start < len(trace):
                count = 1 if path == "sample_by_sample" else int(rng.integers(1, 2 * n + 1))
                count = min(count, len(trace) - start)
                call(lib.rpsd_v1_push, handle, pointer(start), count, start, 0)
                start += count

        for method_number, method in enumerate(METHODS, 1):
            psd = np.empty(bins, dtype=np.float64)
            mask = np.empty(k, dtype=np.uint8)
            frames, fraction, stats = U32(), F64(), Stats()
            output = (method_number, psd.ctypes.data_as(F64P), bins, mask.ctypes.data_as(U8P),
                      k, ct.byref(frames), ct.byref(fraction))
            if path == "batch":
                call(lib.rpsd_v1_batch, *storage, pointer(0), len(trace), *output)
            else:
                call(lib.rpsd_v1_read, handle, *output)
            call(lib.rpsd_get_stats, handle, ct.byref(stats))
            yield path, method, psd, mask, frames.value, fraction.value, stats


def standalone_periodograms(trace, fs, *, nperseg, noverlap):
    hop = nperseg - noverlap
    window = get_window("hann", nperseg, fftbins=True)
    framed = np.lib.stride_tricks.sliding_window_view(trace, nperseg)[::hop] * window
    norm = np.dot(window, window)
    powers = np.abs(rfft(framed, axis=1)) ** 2 / (fs * norm)
    powers[:, 1:-1] *= 2
    return rfftfreq(nperseg, 1 / fs), powers, np.sum(framed ** 2, axis=1) / norm


def mad_mask(energies):
    logs = np.log(np.maximum(energies, np.finfo(np.float64).tiny))
    center = np.median(logs)
    scale = (center - np.quantile(logs, 0.25)) / 0.6745
    return logs > center + 2.5 * scale


def standalone_estimates(trace, fs, geometry, powers, mask):
    estimates = [
        welch(trace, fs=fs, window=get_window("hann", geometry["nperseg"], fftbins=True),
              **geometry, detrend=False, average=method)[1]
        for method in METHODS[:2]
    ]
    fraction = np.count_nonzero(mask) / len(mask)
    effective = min(fraction, 0.45)
    clean = max(1, round((1 - effective) * len(mask)))
    q = 0.5 / (1 - effective)
    h = (clean - 1) * q
    r = int(h) + 1
    bias = float(digamma(clean + 1) - digamma(clean - r + 1) + (h % 1) / max(1, clean - r))
    metadata = dict(p_hat=fraction, flagged_windows=int(mask.sum()), total_windows=len(mask),
                    saturated=fraction >= 0.45, p_eff=effective, n_clean=clean,
                    q_eff=q, bias_factor=bias)
    return [*estimates, np.quantile(powers, 0.5, axis=0) / bias], metadata


def standalone_pairs(cfg, seed, lengths):
    generator = np.random.default_rng(seed)
    clean = generator.normal(size=cfg["n"])
    active = cfg["active_samples"]
    payload = generator.normal(size=active)
    payload *= cfg["interference_rms"] / np.sqrt(np.mean(payload ** 2))
    yield 0, clean, np.zeros_like(clean)
    for length in lengths:
        groups = active // length
        width = cfg["n"] // groups
        rng = np.random.default_rng([seed, length, 987])
        starts = np.arange(groups) * width + rng.integers(width - length + 1, size=groups)
        injection = np.zeros_like(clean)
        injection[(starts[:, None] + np.arange(length)).ravel()] = payload
        yield length, clean + injection, injection


def standalone_band_error(freqs, psd, truth, band_hz):
    select = (freqs >= band_hz[0]) & (freqs <= band_hz[1])
    errors = 10 * np.log10(psd[select] / truth)
    return float(np.mean(abs(errors))), float(np.mean(errors))


def reference(mode, repo):
    if mode == "standalone":
        return (standalone_periodograms, standalone_estimates, standalone_pairs,
                standalone_band_error)
    # Keep the adjacent source tree read-only even on its first import.
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(repo.resolve() / "src"))
    import robust_psd
    from robust_psd.estimators.baselines import BlindMadSchwockWelchEstimator
    from robust_psd.estimators.periodogram import compute_periodograms
    from robust_psd.estimators.welch import MeanWelchEstimator, MedianWelchEstimator
    from robust_psd.generators.signals import generate_white_paired_record
    from robust_psd.metrics.spectral import band_error_db

    require(Path(robust_psd.__file__).resolve().is_relative_to(repo.resolve() / "src"),
            f"robust_psd did not load from {repo}")
    estimators = (MeanWelchEstimator(), MedianWelchEstimator(), BlindMadSchwockWelchEstimator())

    def estimates(trace, fs, geometry, _powers, _mask):
        values = [estimator.estimate(trace, fs, **geometry) for estimator in estimators]
        return [value.psd for value in values], values[-1].metadata

    return compute_periodograms, estimates, generate_white_paired_record, band_error_db


def boundary_cases():
    rng = np.random.default_rng(9101)
    for n, parity in ((2, 3), (4, 6), (256, 7), (1024, 8)):
        for count in (parity, parity + 1):
            hop = n // 2
            length = n + (count - 1) * hop
            yield f"random_N{n}_K{count}", rng.normal(size=length), n, hop, None, None

        bins = np.arange(n // 2 + 1)
        length = n + (parity - 1) * (n // 2)
        yield f"zero_N{n}", np.zeros(length), n, n // 2, np.ones(len(bins), bool), (0, parity)
        yield (f"constant_N{n}", np.ones(length), n, n // 2, bins > 1, (0, parity))
        yield (f"nyquist_N{n}", (-1.0) ** np.arange(length), n, n // 2,
               bins < n // 2 - 1, (0, parity))
    yield "one_frame_plus_tail", rng.normal(size=63), 32, 32, None, (0, 1)
    for name, count, flagged, n_clean in (
        ("zero_scale", 7, 2, 5),
        ("exact_cap", 20, 9, 11),
        ("half_even_down", 30, 14, 16),
        ("half_even_up", 130, 64, 72),
    ):
        # A center impulse has flat (nonzero) power and repeated energies.
        trace = np.zeros((count, 4))
        trace[:count - flagged, 2] = 1
        trace[count - flagged:, 2] = 100
        yield name, trace.ravel(), 4, 4, None, (flagged, n_clean)


def new_metrics():
    return dict(comparisons=0, max_abs_db=0.0, max_band_mae_delta_db=0.0,
                max_p_hat_delta=0.0, mask_frames_checked=0, analytic_null_bins_checked=0)


def record_metrics(metrics, db, mae, fraction_delta, mask_count, null_count):
    metrics["comparisons"] += 1
    metrics["max_abs_db"] = max(metrics["max_abs_db"], db)
    metrics["max_band_mae_delta_db"] = max(metrics["max_band_mae_delta_db"], mae)
    metrics["max_p_hat_delta"] = max(metrics["max_p_hat_delta"], fraction_delta)
    metrics["mask_frames_checked"] += mask_count
    metrics["analytic_null_bins_checked"] += null_count


def run_case(lib, ref, label, trace, n, hop, null_mask, expected, summary, band,
             condition=None):
    fs = 1024.0
    trace = np.ascontiguousarray(trace, dtype=np.float64)
    geometry = dict(nperseg=n, noverlap=n - hop)
    periodograms, estimates, _pairs, band_error = ref
    freqs, powers, energies = periodograms(trace, fs, **geometry)
    mask = mad_mask(energies)
    psds, metadata = estimates(trace, fs, geometry, powers, mask)
    require(metadata["flagged_windows"] == mask.sum(), f"{label}: Python mask disagrees")
    if expected is not None:
        require((int(mask.sum()), metadata["n_clean"]) == expected,
                f"{label}: incorrect fixture for flagged/clean counts")
    batch = {}
    for path, method, actual, observed_mask, frames, fraction, stats in c_estimates(
        lib, trace, fs, n, hop
    ):
        case = f"{label}/{path}/{method}"
        truth = psds[METHODS.index(method)]
        require(frames == len(mask) and frames == stats.frames, f"{case}: frame count")
        require(np.array_equal(observed_mask, mask), f"{case}: frame mask differs")
        fraction_delta = abs(fraction - metadata["p_hat"])
        require(fraction_delta <= FRACTION_LIMIT, f"{case}: p_hat differs")
        for key in ("saturated", "n_clean"):
            require(getattr(stats, key) == metadata[key], f"{case}: {key} differs")
        for key in ("p_eff", "q_eff", "bias_factor"):
            require(abs(getattr(stats, key) - metadata[key]) <= 1e-12, f"{case}: {key} differs")
        require(stats.flagged == mask.sum() and stats.p_hat == fraction, f"{case}: stats")
        require(np.all(np.isfinite(actual) & (actual >= 0)), f"{case}: invalid PSD")
        if path == "batch":
            batch[method] = actual.copy()
        else:
            require(np.array_equal(actual.view(np.uint64), batch[method].view(np.uint64)),
                    f"{case}: C paths must match bit for bit")

        if null_mask is not None:
            max_psd = float(truth.max())
            floor = max_psd * NULL_POWER_RATIO if max_psd > 0 else np.finfo(np.float64).tiny
            peak_null = max(float(actual[null_mask].max(initial=0)),
                            float(truth[null_mask].max(initial=0)))
            if max_psd > 0:
                require(peak_null <= floor, f"{case}: excess power in analytic nulls")
                summary["max_null_relative_power"] = max(
                    summary["max_null_relative_power"], peak_null / max_psd
                )
            else:
                require(peak_null == 0, f"{case}: all-zero PSD must be exactly zero")
            actual = np.where(null_mask, floor, actual)
            truth = np.where(null_mask, floor, truth)

        require(np.all((actual > 0) & (truth > 0)), f"{case}: unexpected zero")
        db = float(np.max(np.abs(10 * np.log10(actual / truth))))
        c_mae = band_error(freqs, actual, 2 / fs, band)[0]
        p_mae = band_error(freqs, truth, 2 / fs, band)[0]
        mae = abs(c_mae - p_mae)
        require(db <= DB_LIMIT and mae <= MAE_LIMIT, f"{case}: dB={db:.17g}, MAE={mae:.17g}")
        null_count = 0 if null_mask is None else int(null_mask.sum())
        record_metrics(summary["paths"][path][method], db, mae, fraction_delta,
                       len(mask), null_count)
        if condition is not None:
            record_metrics(condition, db, mae, fraction_delta, len(mask), null_count)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lib", type=Path, required=True)
    parser.add_argument("--bench-repo", type=Path,
                        default=Path(__file__).resolve().parents[3] / "robust-psd-bench")
    parser.add_argument("--mode", choices=["bench", "standalone"],
                        help="default: bench when the adjacent package exists, standalone otherwise")
    parser.add_argument("--seeds", default="10000:10008", help="start:end (end exclusive)")
    parser.add_argument("--json-out", type=Path)
    args = parser.parse_args()
    try:
        start, end = map(int, args.seeds.split(":"))
        if not 0 <= start < end:
            raise ValueError
    except ValueError:
        parser.error("--seeds must be a nonempty, nonnegative start:end range")
    mode = args.mode or (
        "bench" if (args.bench_repo / "src" / "robust_psd").is_dir() else "standalone"
    )
    lib = bind(args.lib)
    ref = reference(mode, args.bench_repo)
    summary = dict(
        mode=mode, seed_start=start, seed_end_exclusive=end, seed_records=0,
        boundary_cases=[], max_null_relative_power=0.0, analytic_null_power_ratio=NULL_POWER_RATIO,
        paths={path: {method: new_metrics() for method in METHODS} for path in PATHS},
        per_condition={
            length: dict(new_metrics(), seed_records=0, mask_mismatches=0)
            for length in CONDITIONS
        },
    )
    for seed in range(start, end):
        records = list(ref[2](CFG, seed, LENGTHS))
        observed = sorted(length for length, _, _ in records)
        require(observed == list(CONDITIONS),
                f"seed {seed}: expected one record per condition {CONDITIONS}, got {observed}")
        for length, trace, _injection in records:
            condition = summary["per_condition"][length]
            run_case(lib, ref, f"seed{seed}_L{length}", trace, 256, 128, None, None,
                     summary, (64.0, 448.0), condition)
            summary["seed_records"] += 1
            condition["seed_records"] += 1
    for label, trace, n, hop, null_mask, expected in boundary_cases():
        run_case(lib, ref, label, trace, n, hop, null_mask, expected, summary, (0.0, 512.0))
        summary["boundary_cases"].append(label)

    metrics = [values for methods in summary["paths"].values() for values in methods.values()]
    summary.update(
        result="pass",
        max_abs_db=max(row["max_abs_db"] for row in metrics),
        max_band_mae_delta_db=max(row["max_band_mae_delta_db"] for row in metrics),
        max_p_hat_delta=max(row["max_p_hat_delta"] for row in metrics),
        mask_mismatches=0,
        mask_frames_checked=sum(row["mask_frames_checked"] for row in metrics),
        comparisons=sum(row["comparisons"] for row in metrics),
    )
    if args.json_out:
        args.json_out.write_text(json.dumps(summary, indent=2, allow_nan=False) + "\n",
                                 encoding="utf-8")
    print(f"golden: PASS ({mode}), {summary['seed_records']} seed records, "
          f"{len(summary['boundary_cases'])} boundaries, {summary['comparisons']} PSD comparisons")
    print(f"max dB={summary['max_abs_db']:.9g}, max band MAE delta="
          f"{summary['max_band_mae_delta_db']:.9g} dB, max p_hat delta="
          f"{summary['max_p_hat_delta']:.9g}, {summary['mask_frames_checked']} mask bits matched")
    print(f"max analytic-null relative power={summary['max_null_relative_power']:.9g}")


if __name__ == "__main__":
    main()
