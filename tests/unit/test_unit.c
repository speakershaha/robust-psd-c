#include "rpsd.h"
#include "rpsd_abi.h"
#include "cm4_golden_checks.h"

#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)
#define STATUS(expr, expected) CHECK((expr) == (expected))

static unsigned char workspace[32768];
static unsigned char snapshot[32768];

static rpsd_t *start(rpsd_config_t cfg)
{
    rpsd_t *ctx = NULL;
    size_t bytes;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_OK);
    CHECK(bytes < sizeof(workspace));
    STATUS(rpsd_init(workspace, bytes, &cfg, &ctx), RPSD_OK);
    return ctx;
}

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-13 * fmax(1.0, fabs(b));
}

static void geometry_and_workspace(void)
{
    rpsd_config_t cfg = {16, 8, 5, 64.0};
    rpsd_t *ctx = NULL;
    double x[16] = {0};
    double psd[9];
    size_t i, off, frame, bytes = 0;
    uint64_t abi_bytes = 0;

    STATUS(rpsd_workspace_size_bytes(NULL, &bytes), RPSD_EINVAL);
    STATUS(rpsd_workspace_size_bytes(&cfg, NULL), RPSD_EINVAL);
    STATUS(rpsd_init(NULL, 0, &cfg, &ctx), RPSD_EINVAL);
    STATUS(rpsd_init(workspace, 0, &cfg, NULL), RPSD_EINVAL);
    cfg.nfft = 1;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    cfg.nfft = 12;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    cfg.nfft = 16;
    cfg.hop = 17;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    cfg.hop = 0;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    cfg.hop = 8;
    cfg.max_frames = 0;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EGEOMETRY);
    cfg.max_frames = 5;
    cfg.fs_hz = INFINITY;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EINVAL);
    cfg.fs_hz = NAN;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EINVAL);
    cfg.fs_hz = -1.0;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EINVAL);
    cfg.fs_hz = DBL_MAX;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_ERANGE);
    cfg.fs_hz = DBL_MIN / 16;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_ERANGE);
    cfg.fs_hz = 64.0;
    cfg.nfft = UINT32_C(1) << 31;
    cfg.max_frames = UINT32_MAX;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_EOVERFLOW);
    CHECK(bytes == 0);

    cfg.nfft = 16;
    cfg.max_frames = 5;
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_OK);
    STATUS(rpsd_v1_size(16, 8, 5, 64.0, &abi_bytes), RPSD_OK);
    CHECK(bytes == abi_bytes && rpsd_abi_version() == 1);
    for (off = 1; off <= 32; ++off) {
        memset(workspace, 0xcd, sizeof(workspace));
        STATUS(rpsd_init(workspace + off, bytes - 1, &cfg, &ctx), RPSD_ESPACE);
        for (i = 0; i < sizeof(workspace); ++i)
            CHECK(workspace[i] == 0xcd);
        STATUS(rpsd_init(workspace + off, bytes, &cfg, &ctx), RPSD_OK);
        for (frame = 0; frame < cfg.max_frames; ++frame)
            STATUS(rpsd_push_frame(ctx, x, 16), RPSD_OK);
        STATUS(rpsd_get_psd(ctx, RPSD_BLIND_MAD_SCHWOCK, psd, 9), RPSD_OK);
        for (i = 0; i < off; ++i)
            CHECK(workspace[i] == 0xcd);
        for (i = off + bytes; i < sizeof(workspace); ++i)
            CHECK(workspace[i] == 0xcd);
    }
}

static void lifecycle_and_atomicity(void)
{
    rpsd_config_t cfg = {4, 2, 2, 8.0};
    rpsd_t *ctx = start(cfg);
    rpsd_stats_t stats;
    double x[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    double psd[3] = {-1, -1, -1};
    uint8_t mask[3] = {2, 2, 2};
    size_t written = 999, bytes;
    uint32_t frames = 999;
    double fraction = -1.0;

    STATUS(rpsd_push_samples(NULL, x, 1), RPSD_EINVAL);
    STATUS(rpsd_push_samples(ctx, NULL, 1), RPSD_EINVAL);
    STATUS(rpsd_push_frame(ctx, x, 0), RPSD_EINVAL);
    STATUS(rpsd_push_frame(ctx, x, 1), RPSD_EGEOMETRY);
    STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 3), RPSD_ENODATA);
    STATUS(rpsd_get_mask(ctx, mask, 3, &written), RPSD_ENODATA);
    STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
    CHECK(stats.frames == 0 && stats.p_hat == 0.0);
    STATUS(rpsd_push_samples_at(ctx, 10, 0, x, 2), RPSD_OK);
    STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_OK);
    memcpy(snapshot, workspace, bytes);
    STATUS(rpsd_push_frame(ctx, x, 4), RPSD_EMODE);
    STATUS(rpsd_push_samples_at(ctx, 11, 0, x, 2), RPSD_ESEQUENCE);
    STATUS(rpsd_push_samples_at(ctx, 12, 4, x, 2), RPSD_EINVAL);
    STATUS(rpsd_push_samples_at(ctx, UINT64_MAX, 0, x, 1), RPSD_EOVERFLOW);
    STATUS(rpsd_push_samples(ctx, x, SIZE_MAX), RPSD_EOVERFLOW);
    STATUS(rpsd_push_samples(ctx, x, 6), RPSD_EFULL);
    x[4] = NAN;
    STATUS(rpsd_push_samples_at(ctx, 100, RPSD_FLAG_CLIPPED, x, 5), RPSD_ENONFINITE);
    x[4] = INFINITY;
    STATUS(rpsd_push_samples(ctx, x + 4, 1), RPSD_ENONFINITE);
    x[4] = DBL_MAX;
    STATUS(rpsd_push_samples(ctx, x + 4, 1), RPSD_ERANGE);
    STATUS(rpsd_v1_batch(workspace, bytes, 4, 2, 2, 8, x, 5, 1, psd, 3,
                         mask, 3, &frames, &fraction), RPSD_ERANGE);
    x[4] = 5;
    STATUS(rpsd_v1_batch(workspace, bytes, 4, 2, 2, 8, x, 6, 1, psd, 3,
                         mask, 1, &frames, &fraction), RPSD_ESPACE);
    CHECK(memcmp(snapshot, workspace, bytes) == 0);
    CHECK(frames == 999 && fraction == -1.0 && written == 999 &&
          psd[0] == -1.0 && mask[0] == 2);

    STATUS(rpsd_push_samples(ctx, x + 2, 2), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, (rpsd_method_t)0, psd, 3), RPSD_EINVAL);
    STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 2), RPSD_ESPACE);
    STATUS(rpsd_get_mask(ctx, mask, 0, &written), RPSD_ESPACE);
    STATUS(rpsd_v1_read(ctx, UINT32_MAX, psd, 3, mask, 3, &frames, &fraction), RPSD_EINVAL);
    STATUS(rpsd_v1_read(ctx, 1, psd, 3, NULL, 3, &frames, &fraction), RPSD_EINVAL);
    CHECK(frames == 999 && fraction == -1.0 && written == 999 &&
          psd[0] == -1.0 && mask[0] == 2);
    STATUS(rpsd_v1_read(ctx, RPSD_MEAN, psd, 3, NULL, 0, &frames, &fraction), RPSD_OK);
    CHECK(frames == 1 && fraction == 0.0);
    STATUS(rpsd_push_samples_at(ctx, 16, RPSD_FLAG_DISCONTINUITY | RPSD_FLAG_CLIPPED,
                                x, 3), RPSD_OK);
    STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
    CHECK(stats.frames == 1 && stats.gaps == 1 && stats.missing_samples == 2);
    STATUS(rpsd_push_samples(ctx, x + 3, 1), RPSD_OK);
    STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
    CHECK(stats.frames == 2 && stats.accepted_samples == 8 && stats.clipped_blocks == 1);
    STATUS(rpsd_get_mask(ctx, mask, 3, &written), RPSD_OK);
    CHECK(written == 2 && mask[0] == 0 && mask[1] == 0 && mask[2] == 2);
    STATUS(rpsd_push_samples(ctx, x, 2), RPSD_EFULL);
    STATUS(rpsd_v1_reset(ctx), RPSD_OK);
    STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
    CHECK(stats.gaps == 0 && stats.missing_samples == 0 && stats.accepted_samples == 0 &&
          stats.frames == 0 && stats.clipped_blocks == 0);
    STATUS(rpsd_push_frame(ctx, x, 4), RPSD_OK);
    STATUS(rpsd_push_samples(ctx, x, 1), RPSD_EMODE);
    STATUS(rpsd_push_frame(ctx, x, 4), RPSD_OK);
    STATUS(rpsd_push_frame(ctx, x, 4), RPSD_EFULL);
    STATUS(rpsd_reset(NULL), RPSD_EINVAL);
#if SIZE_MAX < UINT64_MAX
    STATUS(rpsd_v1_push(ctx, x, UINT64_MAX, 0, 0), RPSD_EOVERFLOW);
    STATUS(rpsd_v1_read(ctx, 1, psd, UINT64_MAX, NULL, 0, &frames, &fraction), RPSD_EOVERFLOW);
#endif
}

static void spectra_and_bias(void)
{
    rpsd_config_t cfg = {4, 4, 130, 8.0};
    rpsd_t *ctx = start(cfg);
    const double dc[4] = {1, 1, 1, 1};
    const double nyquist[4] = {1, -1, 1, -1};
    const double impulse[4] = {1000, 0, 2, 0};
    double psd[3], frame[4];
    uint8_t mask[130];
    rpsd_stats_t stats;
    size_t i, j, written;

    STATUS(rpsd_push_frame(ctx, dc, 4), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 3), RPSD_OK);
    CHECK(near(psd[0], 1.0 / 3) && near(psd[1], 1.0 / 6) && near(psd[2], 0));
    STATUS(rpsd_push_frame(ctx, nyquist, 4), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEDIAN, psd, 3), RPSD_OK);
    CHECK(near(psd[0], 1.0 / 6) && near(psd[1], 1.0 / 6) && near(psd[2], 1.0 / 6));
    STATUS(rpsd_push_frame(ctx, impulse, 4), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEDIAN, psd, 3), RPSD_OK);
    CHECK(near(psd[0], 0.4) && near(psd[1], 0.2) && near(psd[2], 0.4));
    STATUS(rpsd_get_psd(ctx, RPSD_BLIND_MAD_SCHWOCK, psd, 3), RPSD_OK);
    CHECK(near(psd[0], 4.0 / 15) && near(psd[1], 2.0 / 15) && near(psd[2], 4.0 / 15));

    /* At the cap and on both sides of a round-to-even half integer. */
    for (j = 0; j < 3; ++j) {
        size_t count = j == 0 ? 20 : (j == 1 ? 30 : 130);
        size_t contaminated = j == 0 ? 9 : count / 2 - 1;
        size_t expected_clean = j == 0 ? 11 : (j == 1 ? 16 : 72);

        /* At the cap, K=30 gives 16.5 and K=130 gives 71.5. */
        STATUS(rpsd_reset(ctx), RPSD_OK);
        for (i = 0; i < count; ++i) {
            double value = i < count - contaminated ? 1.0 : 100.0;
            frame[0] = frame[1] = frame[2] = frame[3] = value;
            STATUS(rpsd_push_frame(ctx, frame, 4), RPSD_OK);
        }
        STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
        STATUS(rpsd_get_mask(ctx, mask, sizeof(mask), &written), RPSD_OK);
        CHECK(written == count && stats.flagged == contaminated &&
              stats.n_clean == expected_clean && stats.saturated == 1);
        for (i = 0; i < count; ++i)
            CHECK(mask[i] == (uint8_t)(i >= count - contaminated));
    }

    cfg.nfft = 2;
    cfg.hop = 1;
    ctx = start(cfg);
    STATUS(rpsd_push_frame(ctx, impulse, 2), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 2), RPSD_OK);
    CHECK(psd[0] == 0 && psd[1] == 0);
}

static void numeric_range_and_sequence_limit(void)
{
    rpsd_config_t cfg = {2, 1, 2, 1.0};
    rpsd_t *ctx = start(cfg);
    rpsd_stats_t stats;
    double value = sqrt(DBL_MAX) / 32.0;
    double x[2] = {value, value};
    double powers[2];

    STATUS(rpsd_push_frame(ctx, x, 2), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_BLIND_MAD_SCHWOCK, powers, 2), RPSD_OK);
    CHECK(isfinite(powers[0]) && powers[0] == value * value && powers[1] == powers[0]);
    STATUS(rpsd_reset(ctx), RPSD_OK);
    STATUS(rpsd_push_samples_at(ctx, UINT64_MAX - 2, 0, x, 2), RPSD_OK);
    STATUS(rpsd_push_samples(ctx, x, 1), RPSD_EOVERFLOW);
    STATUS(rpsd_get_stats(ctx, &stats), RPSD_OK);
    CHECK(stats.accepted_samples == 2 && stats.frames == 1 && stats.gaps == 0);

    cfg.fs_hz = DBL_MIN;
    ctx = start(cfg);
    STATUS(rpsd_push_frame(ctx, x, 2), RPSD_ERANGE);
    x[0] = x[1] = 0.0625;
    STATUS(rpsd_push_frame(ctx, x, 2), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEDIAN, powers, 2), RPSD_OK);
    CHECK(isfinite(powers[0]) && powers[0] == x[1] * x[1] / DBL_MIN &&
          powers[1] == powers[0]);
}

static void floating_point_boundaries(void)
{
    rpsd_config_t cfg = {2, 1, 1, DBL_MIN};
    rpsd_t *ctx = start(cfg);
    const double tiny[2] = {0.0, ldexp(1.0, -600)};
    const double expected = ldexp(1.0, -178);
    double psd[3];
    static unsigned char large_workspace[48 * 1024];
    const uint32_t lengths[] = {4, 1024};
    size_t bytes, i;

    STATUS(rpsd_push_frame(ctx, tiny, 2), RPSD_OK);
    STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 2), RPSD_OK);
    CHECK(psd[0] > 0.0 && fabs(psd[0] / expected - 1.0) <= 1e-12);

    /* The interior bin needs its one-sided factor before final rounding. */
    cfg.nfft = 4;
    cfg.hop = 4;
    cfg.fs_hz = 1.0;
    {
        const double frame[4] = {0.0, 0.0, ldexp(1.0, -537), 0.0};
        ctx = start(cfg);
        STATUS(rpsd_push_frame(ctx, frame, 4), RPSD_OK);
        STATUS(rpsd_get_psd(ctx, RPSD_MEAN, psd, 3), RPSD_OK);
        CHECK(psd[1] == ldexp(1.0, -1074));
    }

    for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        double upper;
        cfg.nfft = lengths[i];
        upper = DBL_MAX / (3.0 * cfg.nfft / 8.0);
        cfg.fs_hz = nextafter(upper, 0.0);
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_OK);
        CHECK(fetestexcept(FE_OVERFLOW) == 0);
        CHECK(bytes <= sizeof(large_workspace));
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        STATUS(rpsd_init(large_workspace, bytes, &cfg, &ctx), RPSD_OK);
        CHECK(fetestexcept(FE_OVERFLOW) == 0);

        /* This quotient rounds up for a power-of-two N >= 4. */
        cfg.fs_hz = upper;
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        STATUS(rpsd_workspace_size_bytes(&cfg, &bytes), RPSD_ERANGE);
        CHECK(fetestexcept(FE_OVERFLOW) == 0);
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        STATUS(rpsd_init(large_workspace, bytes, &cfg, &ctx), RPSD_ERANGE);
        CHECK(fetestexcept(FE_OVERFLOW) == 0);
    }
}

static void print_golden_message(const char *message)
{
    fputs(message, stdout);
}

int main(void)
{
    const char *failure;
    geometry_and_workspace();
    lifecycle_and_atomicity();
    spectra_and_bias();
    numeric_range_and_sequence_limit();
    floating_point_boundaries();
    failure = cm4_golden_checks(print_golden_message);
    if (failure) {
        fputs(failure, stderr);
        return EXIT_FAILURE;
    }
    puts("unit: PASS (geometry, workspace, lifecycle, atomicity, spectra, MAD bias, float limits)");
    return 0;
}
