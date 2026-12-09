#ifndef CM4_GOLDEN_CHECKS_H
#define CM4_GOLDEN_CHECKS_H

#include "rpsd.h"

#include <float.h>
#include <math.h>

#define GOLDEN_CHECK(expr) do { if (!(expr)) return "FAIL: " #expr "\n"; } while (0)

enum { GOLDEN_N = 256, GOLDEN_K = 15 };
static unsigned char golden_workspace[28 * 1024];
static const rpsd_method_t golden_methods[] = {RPSD_MEAN, RPSD_MEDIAN, RPSD_BLIND_MAD_SCHWOCK};

static int golden_near(double actual, double expected)
{
    return fabs(actual - expected) <= 1e-12 * fabs(expected);
}

static rpsd_status_t golden_init(const rpsd_config_t *cfg, rpsd_t **ctx)
{
    size_t bytes;
    rpsd_status_t status = rpsd_workspace_size_bytes(cfg, &bytes);
    if (status != RPSD_OK)
        return status;
    if (bytes > sizeof(golden_workspace))
        return RPSD_ESPACE;
    return rpsd_init(golden_workspace, bytes, cfg, ctx);
}

static void golden_tones(double *frame, size_t n, double second_amplitude)
{
    size_t i;
    for (i = 0; i < n / 2; ++i) {
        const double phase = 6.283185307179586476925286766559 * (double)i / (double)n;
        frame[i] = cos(5.0 * phase) + second_amplitude * cos(13.0 * phase);
        /* Both tones have odd bin indices. Preserve the exact sign flip at N/2. */
        frame[i + n / 2] = -frame[i];
    }
}

static size_t golden_peak(const double *psd, size_t bins)
{
    size_t i, peak = 0;
    for (i = 1; i < bins; ++i)
        if (psd[i] > psd[peak])
            peak = i;
    return peak;
}

static const char *golden_clean(const rpsd_config_t *cfg, double second_amplitude)
{
    double frame[GOLDEN_N], psd[GOLDEN_N / 2 + 1];
    uint8_t mask[GOLDEN_K];
    rpsd_t *ctx;
    rpsd_stats_t stats;
    size_t i, method, written, bins = cfg->nfft / 2 + 1;
    /* For K=15, both median corrections equal the expected eighth order
     * statistic of 15 unit exponentials, sum(1/j) for j=8..15. */
    const double median_bias = 1.0 / 8 + 1.0 / 9 + 1.0 / 10 + 1.0 / 11 +
                               1.0 / 12 + 1.0 / 13 + 1.0 / 14 + 1.0 / 15;

    GOLDEN_CHECK(golden_init(cfg, &ctx) == RPSD_OK);
    golden_tones(frame, cfg->nfft, second_amplitude);
    GOLDEN_CHECK(rpsd_push_samples_at(ctx, 0, 0, frame, cfg->nfft) == RPSD_OK);
    for (i = 0; i < GOLDEN_K - 1; ++i) {
        const double *half = frame + (i % 2) * cfg->hop;
        const uint64_t index = cfg->nfft + (uint64_t)i * cfg->hop;
        GOLDEN_CHECK(rpsd_push_samples_at(ctx, index, 0, half, cfg->hop) == RPSD_OK);
    }
    for (method = 0; method < sizeof(golden_methods) / sizeof(golden_methods[0]); ++method) {
        const double bias = method == 0 ? 1.0 : median_bias;
        /* A periodic Hann has magnitude N/2 at DC and squared norm 3N/8.
         * The one-sided density at the cosine peak is N / (3 fs) = 1/12. */
        const double peak = 1.0 / (12.0 * bias);
        GOLDEN_CHECK(rpsd_get_psd(ctx, golden_methods[method], psd, bins) == RPSD_OK);
        GOLDEN_CHECK(golden_peak(psd, bins) == 5);
        GOLDEN_CHECK(golden_near(psd[5], peak));
        GOLDEN_CHECK(golden_near(psd[4], peak / 4.0));
        GOLDEN_CHECK(golden_near(psd[6], peak / 4.0));
        if (second_amplitude != 0.0) {
            GOLDEN_CHECK(psd[13] > psd[12] && psd[13] > psd[14]);
            GOLDEN_CHECK(golden_near(psd[13], peak / 4.0));
        }
    }
    GOLDEN_CHECK(rpsd_get_mask(ctx, mask, sizeof(mask), &written) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_stats(ctx, &stats) == RPSD_OK);
    GOLDEN_CHECK(written == GOLDEN_K && stats.flagged == 0 && stats.p_hat == 0.0);
    for (i = 0; i < written; ++i)
        GOLDEN_CHECK(mask[i] == 0);
    return NULL;
}

static const char *golden_bursts(void)
{
    const rpsd_config_t cfg = {64, 32, GOLDEN_K, 256.0};
    const uint8_t expected_mask[GOLDEN_K] = {0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0};
    double cosine[64], frame[64], psd[33];
    uint8_t mask[GOLDEN_K];
    rpsd_stats_t stats;
    rpsd_t *ctx;
    size_t i, j, written;
    double mean;
    /* Kclean=12, q=5/8 gives order 7 + 7/8. */
    const double bias = 1.0 / 12 + 1.0 / 11 + 1.0 / 10 + 1.0 / 9 +
                        1.0 / 8 + 1.0 / 7 + 1.0 / 6 + 0.875 / 5;

    GOLDEN_CHECK(golden_init(&cfg, &ctx) == RPSD_OK);
    golden_tones(cosine, 64, 0.0);
    for (i = 0; i < GOLDEN_K; ++i) {
        for (j = 0; j < 64; ++j)
            frame[j] = cosine[j] * (expected_mask[i] ? 64.0 : 1.0);
        GOLDEN_CHECK(rpsd_push_frame(ctx, frame, 64) == RPSD_OK);
    }
    GOLDEN_CHECK(rpsd_get_psd(ctx, RPSD_MEAN, psd, 33) == RPSD_OK);
    mean = psd[5];
    GOLDEN_CHECK(golden_near(mean, (12.0 + 3.0 * 64.0 * 64.0) / (15.0 * 12.0)));
    GOLDEN_CHECK(rpsd_get_psd(ctx, RPSD_BLIND_MAD_SCHWOCK, psd, 33) == RPSD_OK);
    GOLDEN_CHECK(golden_peak(psd, 33) == 5);
    GOLDEN_CHECK(golden_near(psd[5], 1.0 / (12.0 * bias)));
    GOLDEN_CHECK(psd[5] < mean / 100.0);
    GOLDEN_CHECK(rpsd_get_mask(ctx, mask, sizeof(mask), &written) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_stats(ctx, &stats) == RPSD_OK);
    GOLDEN_CHECK(written == GOLDEN_K && stats.frames == GOLDEN_K);
    GOLDEN_CHECK(stats.flagged == 3 && stats.p_hat == 0.2 && stats.n_clean == 12);
    GOLDEN_CHECK(stats.p_eff == 0.2 && stats.q_eff == 0.625 && stats.saturated == 0);
    GOLDEN_CHECK(golden_near(stats.bias_factor, bias));
    for (i = 0; i < written; ++i)
        GOLDEN_CHECK(mask[i] == expected_mask[i]);
    return NULL;
}

static const char *golden_underflow(void)
{
    const rpsd_config_t cfg = {2, 1, 1, DBL_MIN};
    const double frame[] = {0.0, ldexp(1.0, -600)};
    const double expected = ldexp(1.0, -178);
    double psd[2];
    rpsd_t *ctx;
    size_t method;

    GOLDEN_CHECK(golden_init(&cfg, &ctx) == RPSD_OK);
    GOLDEN_CHECK(rpsd_push_frame(ctx, frame, 2) == RPSD_OK);
    for (method = 0; method < sizeof(golden_methods) / sizeof(golden_methods[0]); ++method) {
        GOLDEN_CHECK(rpsd_get_psd(ctx, golden_methods[method], psd, 2) == RPSD_OK);
        GOLDEN_CHECK(psd[0] == expected && psd[1] == expected);
    }
    return NULL;
}

static const char *golden_stream(void)
{
    const rpsd_config_t cfg = {4, 2, 2, 8.0};
    const double frame[] = {1.0, 1.0, 1.0, 1.0};
    double psd[3];
    rpsd_stats_t stats;
    rpsd_t *ctx;

    GOLDEN_CHECK(golden_init(&cfg, &ctx) == RPSD_OK);
    GOLDEN_CHECK(rpsd_push_samples_at(ctx, 10, 0, frame, 3) == RPSD_OK);
    GOLDEN_CHECK(rpsd_push_samples_at(ctx, 12, RPSD_FLAG_CLIPPED, frame, 2) == RPSD_ESEQUENCE);
    GOLDEN_CHECK(rpsd_push_samples_at(ctx, 21, RPSD_FLAG_DISCONTINUITY | RPSD_FLAG_CLIPPED,
                                     frame, 2) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_psd(ctx, RPSD_MEAN, psd, 3) == RPSD_ENODATA);
    GOLDEN_CHECK(rpsd_push_samples_at(ctx, 23, 0, frame + 2, 2) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_stats(ctx, &stats) == RPSD_OK);
    GOLDEN_CHECK(stats.accepted_samples == 7 && stats.frames == 1 && stats.gaps == 1);
    GOLDEN_CHECK(stats.missing_samples == 8 && stats.clipped_blocks == 1);
    GOLDEN_CHECK(rpsd_reset(ctx) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_stats(ctx, &stats) == RPSD_OK);
    GOLDEN_CHECK(stats.accepted_samples == 0 && stats.frames == 0 && stats.gaps == 0 &&
                 stats.missing_samples == 0 && stats.clipped_blocks == 0);
    GOLDEN_CHECK(rpsd_push_frame(ctx, frame, 4) == RPSD_OK);
    GOLDEN_CHECK(rpsd_get_psd(ctx, RPSD_MEAN, psd, 3) == RPSD_OK);
    GOLDEN_CHECK(golden_near(psd[0], 1.0 / 3) && golden_near(psd[1], 1.0 / 6));
    GOLDEN_CHECK(psd[2] >= 0.0 && psd[2] <= 1e-30);
    return NULL;
}

static const char *cm4_golden_checks(void (*write)(const char *))
{
    const rpsd_config_t small = {64, 32, GOLDEN_K, 256.0};
    const rpsd_config_t large = {256, 128, GOLDEN_K, 1024.0};
    const char *failure = golden_clean(&small, 0.0);
    if (failure)
        return failure;
    write("PASS: clean cosine N=64\n");
    failure = golden_clean(&large, 0.5);
    if (failure)
        return failure;
    write("PASS: clean multi-tone N=256\n");
    failure = golden_bursts();
    if (failure)
        return failure;
    write("PASS: burst mask and suppression\n");
    failure = golden_underflow();
    if (failure)
        return failure;
    write("PASS: subnormal underflow regression\n");
    failure = golden_stream();
    if (failure)
        return failure;
    write("PASS: stream discontinuity, sequence, clipping and reset\n");
    return NULL;
}

#undef GOLDEN_CHECK
#endif
