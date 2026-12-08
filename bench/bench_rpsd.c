#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "rpsd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

#define N 256
#define H 128
#define K 63
#define BINS (N / 2 + 1)
#define RUNS 120
#define WARMUP 5
#define SAMPLES (N + (K - 1) * H)

static double monotonic_ns(void)
{
#ifdef _WIN32
    static LARGE_INTEGER origin, frequency;
    LARGE_INTEGER now;
    if (!QueryPerformanceCounter(&now))
        exit(EXIT_FAILURE);
    if (frequency.QuadPart == 0) {
        if (!QueryPerformanceFrequency(&frequency))
            exit(EXIT_FAILURE);
        origin = now;
    }
    return (double)(now.QuadPart - origin.QuadPart) * 1e9 / (double)frequency.QuadPart;
#else
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        exit(EXIT_FAILURE);
    return (double)now.tv_sec * 1e9 + (double)now.tv_nsec;
#endif
}

static void require_ok(rpsd_status_t status)
{
    if (status != RPSD_OK) {
        fprintf(stderr, "rpsd failure: %d\n", (int)status);
        exit(EXIT_FAILURE);
    }
}

static int order_double(const void *a, const void *b)
{
    double va = *(const double *)a;
    double vb = *(const double *)b;
    return (va > vb) - (va < vb);
}

static void report(const char *operation, double *times, size_t count)
{
    qsort(times, count, sizeof(*times), order_double);
    printf("%-28s %6zu %10.3f %10.3f %10.3f\n", operation, count,
           times[(count * 50 + 99) / 100 - 1] / 1000.0,
           times[(count * 95 + 99) / 100 - 1] / 1000.0,
           times[(count * 99 + 99) / 100 - 1] / 1000.0);
}

int main(void)
{
    const rpsd_config_t cfg = {N, H, K, 1024.0};
    const char *const record_names[] = {"record end query mean", "record end query median",
                                        "record end query blind"};
    const char *const frame_names[] = {"per-frame query mean", "per-frame query median",
                                       "per-frame query blind"};
    static double x[SAMPLES], psd[BINS];
    static double push_times[RUNS * K], push_record_times[RUNS];
    static double record_times[3][RUNS], frame_times[3][RUNS * K];
    uint32_t random = UINT32_C(1234567);
    unsigned char *ws;
    rpsd_t *ctx;
    size_t bytes, i, run, method, frame;
    double checksum = 0.0;

    require_ok(rpsd_workspace_size_bytes(&cfg, &bytes));
    ws = malloc(bytes);
    if (!ws)
        return 1;
    require_ok(rpsd_init(ws, bytes, &cfg, &ctx));
    for (i = 0; i < SAMPLES; ++i) {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        x[i] = (double)(random >> 8) / 16777216.0 - 0.5;
        if (i >= 3 * N && i < 3 * N + 32)
            x[i] *= 30.0;
    }
    (void)monotonic_ns();
    for (run = 0; run < RUNS + WARMUP; ++run) {
        double start, elapsed;
        int measure = run >= WARMUP;
        size_t index = measure ? run - WARMUP : 0;

        require_ok(rpsd_reset(ctx));
        start = monotonic_ns();
        require_ok(rpsd_push_samples(ctx, x, SAMPLES));
        elapsed = monotonic_ns() - start;
        if (measure)
            push_record_times[index] = elapsed;
        for (method = 0; method < 3; ++method) {
            /* A fresh record gives each method the same uncached query. */
            require_ok(rpsd_reset(ctx));
            require_ok(rpsd_push_samples(ctx, x, SAMPLES));
            start = monotonic_ns();
            require_ok(rpsd_get_psd(ctx, (rpsd_method_t)(method + 1), psd, BINS));
            elapsed = monotonic_ns() - start;
            checksum += psd[0];
            if (measure)
                record_times[method][index] = elapsed;

            require_ok(rpsd_reset(ctx));
            for (frame = 0; frame < K; ++frame) {
                size_t offset = frame == 0 ? 0 : N + (frame - 1) * H;
                size_t count = frame == 0 ? N : H;
                start = monotonic_ns();
                require_ok(rpsd_push_samples(ctx, x + offset, count));
                elapsed = monotonic_ns() - start;
                if (measure && method == 0)
                    push_times[index * K + frame] = elapsed;
                start = monotonic_ns();
                require_ok(rpsd_get_psd(ctx, (rpsd_method_t)(method + 1), psd, BINS));
                elapsed = monotonic_ns() - start;
                checksum += psd[0];
                if (measure)
                    frame_times[method][index * K + frame] = elapsed;
            }
        }
    }
    printf("N=%u hop=%u frames=%u runs=%u warmup=%u workspace_bytes=%zu psd_output_bytes=%zu\n",
           (unsigned)N, (unsigned)H, (unsigned)K, (unsigned)RUNS, (unsigned)WARMUP,
           bytes, sizeof(psd));
    puts("operation                    samples    p50(us)    p95(us)    p99(us)");
    report("push complete record", push_record_times, RUNS);
    report("push block yielding frame", push_times, RUNS * K);
    for (method = 0; method < 3; ++method) {
        report(record_names[method], record_times[method], RUNS);
        report(frame_names[method], frame_times[method], RUNS * K);
    }
    printf("checksum=%.17g\n", checksum);
    free(ws);
    return isfinite(checksum) && checksum > 0.0 ? 0 : 1;
}
