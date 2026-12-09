#include "rpsd.h"
#include "rpsd_abi.h"

#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MAX_N = 256, MAX_BINS = MAX_N / 2 + 1, MAX_K = 63, GUARD = 16,
    WORKSPACE_CAPACITY = 80 * 1024, CANARY = 0xa5
};

static const char *const categories[] = {
    "nonfinite and signed zero", "numeric boundaries", "zero and DC frames",
    "dropouts and sequence", "ADC clipping and flags", "native validation", "ABI v1 validation"
};

static uint64_t seed = UINT64_C(0x5250534456303230);
static uint64_t rng, iteration, accepted, rejected;
static size_t category;
static union {
    double align;
    unsigned char bytes[WORKSPACE_CAPACITY + 2 * GUARD + 7];
} storage;
static unsigned char snapshot[WORKSPACE_CAPACITY];
static unsigned char *workspace;
static size_t workspace_bytes;

/* Each end of each array has its own guard. Unused output slots stay poisoned. */
static struct {
    unsigned char psd_before[GUARD];
    double psd[MAX_BINS];
    unsigned char psd_after[GUARD], mask_before[GUARD];
    uint8_t mask[MAX_K];
    unsigned char mask_after[GUARD];
    size_t written;
    uint32_t frames;
    double p_hat;
} outputs;
static unsigned char output_snapshot[sizeof(outputs)];

static void fail(const char *file, int line, const char *expr)
{
    fprintf(stderr, "fuzz: FAIL seed=0x%016" PRIx64 " iteration=%" PRIu64
            " category=%s at %s:%d: %s\n", seed, iteration, categories[category], file, line, expr);
    exit(EXIT_FAILURE);
}

#define CHECK(expr) do { if (!(expr)) fail(__FILE__, __LINE__, #expr); } while (0)
#define ACCEPT(call) do { CHECK((call) == RPSD_OK); ++accepted; } while (0)
#define REJECT(call, expected) do { \
    memcpy(snapshot, workspace, workspace_bytes); \
    memcpy(output_snapshot, &outputs, sizeof(outputs)); \
    CHECK((call) == (expected)); \
    CHECK(memcmp(snapshot, workspace, workspace_bytes) == 0); \
    CHECK(memcmp(output_snapshot, &outputs, sizeof(outputs)) == 0); \
    ++rejected; \
} while (0)

static uint64_t random_u64(void)
{
    rng ^= rng >> 12;
    rng ^= rng << 25;
    rng ^= rng >> 27;
    return rng * UINT64_C(2685821657736338717);
}

static void set_bits(double *value, uint64_t bits)
{
    memcpy(value, &bits, sizeof(bits));
}

static void check_canary(const void *address, size_t length)
{
    const unsigned char *bytes = (const unsigned char *)address;
    size_t i;
    for (i = 0; i < length; ++i)
        CHECK(bytes[i] == CANARY);
}

static void push_frames(rpsd_t *ctx, const rpsd_config_t *cfg, const double *samples)
{
    uint32_t i, frames = cfg->max_frames <= 4 || iteration % 257 == 0 ?
                         cfg->max_frames : 1 + (uint32_t)(random_u64() % 4);
    for (i = 0; i < frames; ++i)
        ACCEPT(rpsd_push_frame(ctx, samples, cfg->nfft));
}

static void nonfinite(rpsd_t *ctx, rpsd_config_t cfg, double *samples)
{
    static const uint64_t patterns[] = {
        UINT64_C(0x7ff8000000000001), UINT64_C(0x7ff0000000000001),
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000),
        UINT64_C(0x8000000000000000)
    };
    size_t variant = (size_t)((iteration / 7) % 5);
    const size_t index = (size_t)(random_u64() % cfg.nfft);
    uint64_t bits = patterns[variant];
    size_t bytes = 0;

    if (variant < 2)
        bits |= random_u64() & UINT64_C(0x0007ffffffffffff);
    set_bits(&cfg.fs_hz, bits);
    REJECT(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EINVAL);
    CHECK(bytes == 0);
    set_bits(&samples[index], bits);
    if (variant != 4) {
        REJECT(rpsd_push_frame(ctx, samples, cfg.nfft), RPSD_ENONFINITE);
        samples[index] = 0.0;
    }
    push_frames(ctx, &cfg, samples);
}

static void numeric_boundaries(rpsd_t *ctx, rpsd_config_t cfg, double *samples)
{
    const size_t variant = (size_t)((iteration / 7) % 8);
    const size_t index = (size_t)(random_u64() % cfg.nfft);
    const double limit = (sqrt(DBL_MAX) * 0.125) / (double)cfg.nfft;
    size_t bytes = 0;

    switch (variant) {
    case 0: set_bits(&samples[index], UINT64_C(0x7fefffffffffffff)); break;
    case 1: set_bits(&samples[index], UINT64_C(0xffefffffffffffff)); break;
    case 2: set_bits(&samples[index], UINT64_C(0x0010000000000000)); break; /* DBL_MIN */
    case 3: set_bits(&samples[index], UINT64_C(0x0000000000000001)); break; /* DBL_TRUE_MIN */
    case 4: set_bits(&samples[index], UINT64_C(0x000fffffffffffff)); break; /* Largest subnormal */
    case 5: samples[index] = ldexp(1.0, -600); break;
    case 6: samples[index] = -limit; break;
    default: samples[index] = nextafter(limit, DBL_MAX); break;
    }
    if (variant < 2 || variant == 7) {
        REJECT(rpsd_push_frame(ctx, samples, cfg.nfft), RPSD_ERANGE);
        samples[index] = limit;
    }
    if (variant == 2) {
        set_bits(&cfg.fs_hz, UINT64_C(0x0010000000000000));
        ACCEPT(rpsd_workspace_size_bytes(&cfg, &bytes));
        CHECK(bytes == workspace_bytes);
    } else if (variant == 3 || variant == 4) {
        memcpy(&cfg.fs_hz, &samples[index], sizeof(cfg.fs_hz));
        if (variant == 3 || cfg.nfft == 2)
            REJECT(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_ERANGE);
        else
            ACCEPT(rpsd_workspace_size_bytes(&cfg, &bytes));
    } else if (variant == 0) {
        set_bits(&cfg.fs_hz, UINT64_C(0x7fefffffffffffff));
        if (cfg.nfft == 2)
            ACCEPT(rpsd_workspace_size_bytes(&cfg, &bytes));
        else
            REJECT(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_ERANGE);
    }
    push_frames(ctx, &cfg, samples);
}

static void constant_frames(rpsd_t *ctx, const rpsd_config_t *cfg, double *samples, int zero)
{
    size_t i;
    const double value = zero ? 0.0 : (double)(1 + random_u64() % 4096);
    for (i = 0; i < cfg->nfft; ++i)
        samples[i] = value;
    push_frames(ctx, cfg, samples);
}

static void stream_sequence(rpsd_t *ctx, const rpsd_config_t *cfg, const double *samples)
{
    const size_t half = cfg->nfft / 2;
    const uint64_t origin = 1 + random_u64() % 4096;
    const uint64_t missing = 1 + random_u64() % 8192;
    const uint64_t after_gap = origin + half + missing;
    const uint32_t gap_flag = (random_u64() & 1) ? RPSD_FLAG_DISCONTINUITY : 0;
    rpsd_stats_t stats;

    ACCEPT(rpsd_push_samples_at(ctx, origin, 0, samples, half));
    REJECT(rpsd_push_samples_at(ctx, origin, 0, samples, half), RPSD_ESEQUENCE);
    REJECT(rpsd_push_samples_at(ctx, origin - 1, 0, samples, 1), RPSD_ESEQUENCE);
    ACCEPT(rpsd_push_samples_at(ctx, after_gap, gap_flag, samples, cfg->nfft));
    ACCEPT(rpsd_push_samples_at(ctx, after_gap + cfg->nfft, RPSD_FLAG_DISCONTINUITY, samples, 1));
    ACCEPT(rpsd_get_stats(ctx, &stats));
    CHECK(stats.accepted_samples == half + cfg->nfft + 1 && stats.frames == 1 &&
          stats.gaps == 2 && stats.missing_samples == missing);
    REJECT(rpsd_push_samples_at(ctx, UINT64_MAX, 0, samples, 1), RPSD_EOVERFLOW);
    ACCEPT(rpsd_reset(ctx));
    ACCEPT(rpsd_push_samples_at(ctx, UINT64_MAX - cfg->nfft, 0, samples, cfg->nfft));
    REJECT(rpsd_push_samples(ctx, samples, 1), RPSD_EOVERFLOW);
    REJECT(rpsd_push_samples_at(ctx, 0, 0, samples, 1), RPSD_ESEQUENCE);
    ACCEPT(rpsd_get_stats(ctx, &stats));
    CHECK(stats.accepted_samples == cfg->nfft && stats.frames == 1 && stats.gaps == 0);
}

static void adc_clipping(rpsd_t *ctx, const rpsd_config_t *cfg, double *samples)
{
    const uint64_t origin = random_u64() % 1024;
    const size_t half = cfg->nfft / 2;
    size_t i;
    rpsd_stats_t stats;

    for (i = 0; i < cfg->nfft; ++i)
        samples[i] = (random_u64() & 1) == 0 ? -32768.0 : 32767.0;
    ACCEPT(rpsd_push_samples_at(ctx, origin, RPSD_FLAG_CLIPPED, samples, half));
    REJECT(rpsd_push_samples_at(ctx, origin + half, UINT32_C(4) << (random_u64() % 30),
                                samples + half, half), RPSD_EINVAL);
    ACCEPT(rpsd_push_samples_at(ctx, origin + half, RPSD_FLAG_CLIPPED, samples + half, half));
    ACCEPT(rpsd_get_stats(ctx, &stats));
    CHECK(stats.clipped_blocks == 2 && stats.accepted_samples == cfg->nfft && stats.frames == 1);
}

static void native_validation(rpsd_t *ctx, rpsd_config_t cfg, const double *samples)
{
    const size_t n = cfg.nfft;
    rpsd_t *handle = ctx;
    size_t bytes = 0;

    REJECT(rpsd_init(workspace, workspace_bytes - 1, &cfg, &handle), RPSD_ESPACE);
    CHECK(handle == ctx);
    REJECT(rpsd_init(NULL, workspace_bytes, &cfg, &handle), RPSD_EINVAL);
    REJECT(rpsd_init(workspace, workspace_bytes, NULL, &handle), RPSD_EINVAL);
    REJECT(rpsd_init(workspace, workspace_bytes, &cfg, NULL), RPSD_EINVAL);
    REJECT(rpsd_workspace_size_bytes(&cfg, NULL), RPSD_EINVAL);
    switch ((iteration / 7) % 5) {
    case 0: cfg.nfft = 1; break;
    case 1: cfg.nfft |= 1; break;
    case 2: cfg.hop = 0; break;
    case 3: cfg.hop = cfg.nfft + 1; break;
    default: cfg.max_frames = 0; break;
    }
    REJECT(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    REJECT(rpsd_init(workspace, workspace_bytes, &cfg, &handle), RPSD_EGEOMETRY);
    CHECK(bytes == 0 && handle == ctx);
    REJECT(rpsd_push_samples(NULL, samples, n), RPSD_EINVAL);
    REJECT(rpsd_push_samples(ctx, NULL, n), RPSD_EINVAL);
    REJECT(rpsd_push_samples(ctx, samples, 0), RPSD_EINVAL);
    REJECT(rpsd_push_samples(ctx, samples, SIZE_MAX), RPSD_EOVERFLOW);
    REJECT(rpsd_push_frame(ctx, samples, n - 1), RPSD_EGEOMETRY);
    REJECT(rpsd_get_psd(ctx, RPSD_MEAN, outputs.psd, n / 2 + 1), RPSD_ENODATA);
    ACCEPT(rpsd_push_samples(ctx, samples, n));
    REJECT(rpsd_push_frame(ctx, samples, n), RPSD_EMODE);
    REJECT(rpsd_get_psd(ctx, (rpsd_method_t)4, outputs.psd, n / 2 + 1), RPSD_EINVAL);
    REJECT(rpsd_get_psd(ctx, RPSD_MEAN, NULL, n / 2 + 1), RPSD_EINVAL);
    REJECT(rpsd_get_psd(ctx, RPSD_MEAN, outputs.psd, n / 2), RPSD_ESPACE);
    REJECT(rpsd_get_mask(ctx, outputs.mask, 0, &outputs.written), RPSD_ESPACE);
    REJECT(rpsd_get_mask(ctx, outputs.mask, 1, NULL), RPSD_EINVAL);
    REJECT(rpsd_get_stats(ctx, NULL), RPSD_EINVAL);
    REJECT(rpsd_reset(NULL), RPSD_EINVAL);
}

static void abi_validation(rpsd_t *ctx, const rpsd_config_t *cfg, const double *samples)
{
    const uint32_t n = cfg->nfft, hop = cfg->hop, k = cfg->max_frames;
    const double fs = cfg->fs_hz;
    const uint64_t bins = n / 2 + 1;
    uint64_t bytes = 0;
    void *handle = NULL;

    CHECK(rpsd_abi_version() == 1);
    REJECT(rpsd_v1_size(n, hop, k, fs, NULL), RPSD_EINVAL);
    REJECT(rpsd_v1_size(UINT32_C(1) << 31, hop, UINT32_MAX, fs, &bytes), RPSD_EOVERFLOW);
    CHECK(bytes == 0);
    ACCEPT(rpsd_v1_size(n, hop, k, fs, &bytes));
    CHECK(bytes == workspace_bytes);
    REJECT(rpsd_v1_init(workspace, bytes - 1, n, hop, k, fs, &handle), RPSD_ESPACE);
    REJECT(rpsd_v1_init(workspace, bytes, n, hop, k, fs, NULL), RPSD_EINVAL);
    CHECK(handle == NULL);
    REJECT(rpsd_v1_push(ctx, samples, UINT64_MAX, 0, 0), RPSD_EOVERFLOW);
    REJECT(rpsd_v1_push(ctx, samples, n, UINT64_MAX - n + 1, 0), RPSD_EOVERFLOW);
    REJECT(rpsd_v1_push(NULL, samples, n, 0, 0), RPSD_EINVAL);
    ACCEPT(rpsd_v1_push(ctx, samples, n, 0, 0));
    REJECT(rpsd_v1_read(ctx, UINT32_MAX, outputs.psd, bins, NULL, 0,
                        &outputs.frames, &outputs.p_hat), RPSD_EINVAL);
    REJECT(rpsd_v1_read(ctx, RPSD_MEAN, outputs.psd, bins, NULL, 1,
                        &outputs.frames, &outputs.p_hat), RPSD_EINVAL);
    REJECT(rpsd_v1_read(ctx, RPSD_MEAN, outputs.psd, bins, NULL, 0,
                        NULL, &outputs.p_hat), RPSD_EINVAL);
    REJECT(rpsd_v1_read(ctx, RPSD_MEAN, outputs.psd, bins - 1, outputs.mask, k,
                        &outputs.frames, &outputs.p_hat), RPSD_ESPACE);
    REJECT(rpsd_v1_batch(workspace, bytes, n, hop, k, fs, samples, UINT64_MAX,
                         RPSD_MEAN, outputs.psd, bins, outputs.mask, k,
                         &outputs.frames, &outputs.p_hat), RPSD_EOVERFLOW);
    REJECT(rpsd_v1_batch(workspace, bytes, n, hop, k, fs, samples, n,
                         RPSD_MEAN, outputs.psd, bins, outputs.mask, 0,
                         &outputs.frames, &outputs.p_hat), RPSD_ESPACE);
    REJECT(rpsd_v1_batch(workspace, bytes, n, hop, k, fs, NULL, n,
                         RPSD_MEAN, outputs.psd, bins, outputs.mask, k,
                         &outputs.frames, &outputs.p_hat), RPSD_EINVAL);
    REJECT(rpsd_v1_reset(NULL), RPSD_EINVAL);
#if SIZE_MAX < UINT64_MAX
    REJECT(rpsd_v1_init(workspace, UINT64_MAX, n, hop, k, fs, &handle), RPSD_EOVERFLOW);
    REJECT(rpsd_v1_read(ctx, RPSD_MEAN, outputs.psd, UINT64_MAX, outputs.mask, k,
                        &outputs.frames, &outputs.p_hat), RPSD_EOVERFLOW);
    REJECT(rpsd_v1_read(ctx, RPSD_MEAN, outputs.psd, bins, outputs.mask, UINT64_MAX,
                        &outputs.frames, &outputs.p_hat), RPSD_EOVERFLOW);
#endif
}

static void check_outputs(rpsd_t *ctx, size_t bins, uint32_t max_frames, int zero)
{
    static const rpsd_method_t methods[] = {RPSD_MEAN, RPSD_MEDIAN, RPSD_BLIND_MAD_SCHWOCK};
    rpsd_stats_t stats;
    size_t i, method, flagged = 0;

    REJECT(rpsd_get_psd(ctx, RPSD_BLIND_MAD_SCHWOCK, outputs.psd, bins - 1), RPSD_ESPACE);
    for (method = 0; method < sizeof(methods) / sizeof(methods[0]); ++method) {
        ACCEPT(rpsd_get_psd(ctx, methods[method], outputs.psd, bins));
        for (i = 0; i < bins; ++i) {
            CHECK(isfinite(outputs.psd[i]) && outputs.psd[i] >= 0.0);
            CHECK(!zero || outputs.psd[i] == 0.0);
        }
        check_canary(outputs.psd_before, GUARD);
        check_canary(outputs.psd + bins, (MAX_BINS - bins) * sizeof(outputs.psd[0]));
        check_canary(outputs.psd_after, GUARD);
    }
    ACCEPT(rpsd_get_stats(ctx, &stats));
    CHECK(stats.frames > 0 && stats.frames <= max_frames);
    CHECK(stats.p_hat >= 0.0 && stats.p_hat <= 1.0);
    CHECK(stats.p_eff >= 0.0 && stats.p_eff <= 0.45);
    CHECK(isfinite(stats.bias_factor) && stats.bias_factor > 0.0);
    CHECK(stats.n_clean > 0 && stats.n_clean <= stats.frames);
    ACCEPT(rpsd_get_mask(ctx, outputs.mask, stats.frames, &outputs.written));
    CHECK(outputs.written == stats.frames);
    for (i = 0; i < outputs.written; ++i) {
        CHECK(outputs.mask[i] == 0 || outputs.mask[i] == 1);
        flagged += outputs.mask[i];
    }
    CHECK(flagged == stats.flagged && stats.p_hat == (double)flagged / (double)stats.frames);
    check_canary(outputs.mask_before, GUARD);
    check_canary(outputs.mask + stats.frames, MAX_K - stats.frames);
    check_canary(outputs.mask_after, GUARD);
}

static void run_iteration(void)
{
    static const uint32_t shifts[] = {1, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8};
    const uint32_t n = UINT32_C(1) << shifts[random_u64() % (sizeof(shifts) / sizeof(shifts[0]))];
    const uint32_t hop = 1 + (uint32_t)(random_u64() % n);
    const uint32_t k = iteration % 257 == 0 ? MAX_K : 1 + (uint32_t)(random_u64() % 16);
    const rpsd_config_t cfg = {n, hop, k, (double)(1 + random_u64() % 8192)};
    const size_t offset = GUARD + (size_t)((iteration / 7) % 7) + 1;
    const int zero = category == 2 && ((iteration / 7) & 1) == 0;
    rpsd_t *ctx;
    double samples[MAX_N];
    size_t i;

    for (i = 0; i < n; ++i)
        samples[i] = (double)((int)(random_u64() % 511) - 255) / 64.0;
    ACCEPT(rpsd_workspace_size_bytes(&cfg, &workspace_bytes));
    CHECK(workspace_bytes <= WORKSPACE_CAPACITY);
    workspace = storage.bytes + offset;
    memset(storage.bytes, CANARY, offset + workspace_bytes + GUARD);
    memset(&outputs, CANARY, sizeof(outputs));
    ACCEPT(rpsd_init(workspace, workspace_bytes, &cfg, &ctx));
    switch (category) {
    case 0: nonfinite(ctx, cfg, samples); break;
    case 1: numeric_boundaries(ctx, cfg, samples); break;
    case 2: constant_frames(ctx, &cfg, samples, zero); break;
    case 3: stream_sequence(ctx, &cfg, samples); break;
    case 4: adc_clipping(ctx, &cfg, samples); break;
    case 5: native_validation(ctx, cfg, samples); break;
    default: abi_validation(ctx, &cfg, samples); break;
    }
    check_outputs(ctx, n / 2 + 1, k, zero);
    check_canary(storage.bytes, offset);
    check_canary(workspace + workspace_bytes, GUARD);
}

static int parse_u64(const char *arg, uint64_t *value)
{
    unsigned long long parsed;
    char *end;
    if (*arg < '0' || *arg > '9')
        return 0;
    errno = 0;
    parsed = strtoull(arg, &end, 0);
    if (errno != 0 || *end != '\0')
        return 0;
#if ULLONG_MAX > UINT64_MAX
    if (parsed > UINT64_MAX)
        return 0;
#endif
    *value = (uint64_t)parsed;
    return 1;
}

int main(int argc, char **argv)
{
    uint64_t iterations = UINT64_C(100000);
    uint64_t counts[sizeof(categories) / sizeof(categories[0])] = {0};
    size_t i;
    int arg;

    for (arg = 1; arg + 1 < argc; arg += 2) {
        if (strcmp(argv[arg], "--seed") == 0 && parse_u64(argv[arg + 1], &seed))
            continue;
        if (strcmp(argv[arg], "--iters") == 0 && parse_u64(argv[arg + 1], &iterations) &&
            iterations > 0)
            continue;
        break;
    }
    if (arg != argc) {
        fprintf(stderr, "usage: %s [--seed UINT64] [--iters POSITIVE_UINT64]\n", argv[0]);
        return EXIT_FAILURE;
    }
    CHECK(sizeof(double) == sizeof(uint64_t) && FLT_RADIX == 2 && DBL_MANT_DIG == 53 &&
          DBL_MAX_EXP == 1024 && DBL_MIN_EXP == -1021);
    rng = seed == 0 ? UINT64_C(0x9e3779b97f4a7c15) : seed;
    for (iteration = 0; iteration < iterations; ++iteration) {
        category = (size_t)(iteration % (sizeof(categories) / sizeof(categories[0])));
        run_iteration();
        ++counts[category];
    }
    printf("fuzz: seed=0x%016" PRIx64 "  iterations=%" PRIu64 "\n", seed, iterations);
    printf("%-26s %10s\n", "Category", "Cases");
    for (i = 0; i < sizeof(categories) / sizeof(categories[0]); ++i)
        printf("%-26s %10" PRIu64 "\n", categories[i], counts[i]);
    printf("API calls: accepted=%" PRIu64 " rejected=%" PRIu64 "\n", accepted, rejected);
    puts("fuzz: PASS");
    return EXIT_SUCCESS;
}
