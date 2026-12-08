#include "rpsd_internal.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>

typedef union {
    rpsd_t ctx;
    double sample;
} workspace_alignment;

struct alignment_probe {
    char c;
    workspace_alignment value;
};

#define WORKSPACE_ALIGNMENT offsetof(struct alignment_probe, value)

static int add_size(size_t a, size_t b, size_t *out)
{
    if (b > SIZE_MAX - a)
        return 0;
    *out = a + b;
    return 1;
}

static int multiply_size(size_t a, size_t b, size_t *out)
{
    if (a != 0 && b > SIZE_MAX / a)
        return 0;
    *out = a * b;
    return 1;
}

static int normal_denominator(double fs, double norm, double *out)
{
    double upper, denominator;

    /* Both Hann norms are at least one, so neither division can overflow. */
    if (!isfinite(norm) || norm < 1.0)
        return 0;
    upper = DBL_MAX / norm;
    if (fs < DBL_MIN / norm || fs > upper)
        return 0;
    /* Division can round the upper bound up. Compare the fused residual
     * at equality, without rounding the product to double first. */
    if (fs == upper && fma(fs, norm, -DBL_MAX) > 0.0)
        return 0;
    denominator = fs * norm;
    if (denominator < DBL_MIN)
        return 0;
    *out = denominator;
    return 1;
}

rpsd_status_t rpsd_layout_for(const rpsd_config_t *cfg, rpsd_layout *layout)
{
    size_t n, k, matrix, arrays, bytes;
    double hann_norm;

    if (!cfg || !isfinite(cfg->fs_hz) || cfg->fs_hz <= 0.0)
        return RPSD_EINVAL;
    if (cfg->nfft < 2 || (cfg->nfft & (cfg->nfft - 1)) != 0 ||
        cfg->hop == 0 || cfg->hop > cfg->nfft || cfg->max_frames == 0)
        return RPSD_EGEOMETRY;
    if (CHAR_BIT != 8 || FLT_RADIX != 2 || sizeof(double) != 8 || DBL_MANT_DIG != 53 ||
        DBL_MAX_EXP != 1024 || DBL_MIN_EXP != -1021)
        return RPSD_ERANGE;
#if SIZE_MAX < UINT32_MAX
    if (cfg->nfft > SIZE_MAX || cfg->max_frames > SIZE_MAX)
        return RPSD_EOVERFLOW;
#endif
    n = cfg->nfft;
    k = cfg->max_frames;
    layout->arrays_offset = sizeof(workspace_alignment);
    if (!multiply_size(k, n / 2 + 1, &matrix) ||
        !multiply_size(n, 5, &arrays) ||
        !add_size(arrays, matrix, &arrays) ||
        !add_size(arrays, k, &arrays) ||
        !add_size(arrays, k, &arrays) ||
        !multiply_size(arrays, sizeof(double), &bytes) ||
        !add_size(bytes, layout->arrays_offset, &bytes) ||
        !add_size(bytes, k, &bytes) ||
        !add_size(bytes, WORKSPACE_ALIGNMENT - 1, &layout->bytes))
        return RPSD_EOVERFLOW;

    layout->double_count = arrays;
    /* The Hann squared norm is 1 for N=2 and 3N/8 otherwise. Use it to
     * bound fs in constant time and leave headroom for the measured norm. */
    hann_norm = n == 2 ? 1.0 : 0.375 * (double)n;
    if (!normal_denominator(cfg->fs_hz, hann_norm, &layout->denominator))
        return RPSD_ERANGE;
    /* Bound the sum of absolute tapered samples, both FFT component
     * squares, doubling the interior bins, and the correction by a bias. */
    layout->sample_limit = (sqrt(DBL_MAX * fmin(1.0, layout->denominator)) * 0.125) /
                           (double)n;
    return RPSD_OK;
}

rpsd_status_t rpsd_workspace_size_bytes(const rpsd_config_t *cfg, size_t *bytes)
{
    rpsd_layout layout;
    rpsd_status_t status;

    if (!bytes)
        return RPSD_EINVAL;
    status = rpsd_layout_for(cfg, &layout);
    if (status == RPSD_OK)
        *bytes = layout.bytes;
    return status;
}

static void clear_record(rpsd_t *ctx)
{
    memset(&ctx->stats, 0, sizeof(ctx->stats));
    ctx->cursor = 0;
    ctx->until_frame = ctx->n;
    ctx->next_sample = 0;
    ctx->mode = RPSD_EMPTY;
    ctx->mad_valid = 0;
}

void rpsd_init_context(void *workspace, const rpsd_config_t *cfg, const rpsd_layout *layout,
                       rpsd_t **out)
{
    size_t remainder = (size_t)((uintptr_t)workspace % WORKSPACE_ALIGNMENT);
    size_t offset = (WORKSPACE_ALIGNMENT - remainder) % WORKSPACE_ALIGNMENT;
    unsigned char *base = (unsigned char *)workspace + offset;
    rpsd_t record = {0};
    rpsd_t *ctx = &record;
    rpsd_t *handle = (rpsd_t *)(void *)base;
    size_t n = cfg->nfft;
    size_t i;
    double norm = 0.0;

    ctx->n = n;
    ctx->hop = cfg->hop;
    ctx->bins = n / 2 + 1;
    ctx->max_frames = cfg->max_frames;
    ctx->ring = base + layout->arrays_offset;
    ctx->window = ctx->ring + n * sizeof(double);
    ctx->twiddle_re = ctx->window + n * sizeof(double);
    ctx->twiddle_im = ctx->twiddle_re + (n / 2) * sizeof(double);
    ctx->re = ctx->twiddle_im + (n / 2) * sizeof(double);
    ctx->im = ctx->re + n * sizeof(double);
    ctx->powers = ctx->im + n * sizeof(double);
    ctx->energies = ctx->powers + ctx->max_frames * ctx->bins * sizeof(double);
    ctx->scratch = ctx->energies + ctx->max_frames * sizeof(double);
    ctx->mask = base + layout->arrays_offset + layout->double_count * sizeof(double);
    for (i = 0; i < n; ++i) {
        double w = rpsd_hann(n, i);
        rpsd_store(ctx->window, i, w);
        norm += w * w;
    }
    for (i = 0; i < n / 2; ++i) {
        double angle = -2.0 * RPSD_PI * (double)i / (double)n;
        rpsd_store(ctx->twiddle_re, i, i != 0 && i == n / 4 ? 0.0 : cos(angle));
        rpsd_store(ctx->twiddle_im, i, sin(angle));
    }
    ctx->norm = norm;
    /* At the bound, use the analytical norm if rounding of the window
     * sum would put the measured denominator outside the normal range. */
    ctx->denominator = layout->denominator;
    (void)normal_denominator(cfg->fs_hz, norm, &ctx->denominator);
    ctx->sample_limit = layout->sample_limit;
    clear_record(ctx);
    rpsd_save_context(handle, ctx);
    *out = handle;
}

rpsd_status_t rpsd_init(void *workspace, size_t bytes, const rpsd_config_t *cfg, rpsd_t **ctx)
{
    rpsd_layout layout;
    rpsd_status_t status;

    if (!workspace || !ctx)
        return RPSD_EINVAL;
    status = rpsd_layout_for(cfg, &layout);
    if (status != RPSD_OK)
        return status;
    if (bytes < layout.bytes)
        return RPSD_ESPACE;
    rpsd_init_context(workspace, cfg, &layout, ctx);
    return RPSD_OK;
}

rpsd_status_t rpsd_reset(rpsd_t *handle)
{
    rpsd_t record;
    if (!handle)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    clear_record(&record);
    rpsd_save_context(handle, &record);
    return RPSD_OK;
}

rpsd_status_t rpsd_validate_samples(const double *x, size_t count, double limit)
{
    size_t i;

    if (!x || count == 0)
        return RPSD_EINVAL;
    if (count > SIZE_MAX / sizeof(*x))
        return RPSD_EOVERFLOW;
    for (i = 0; i < count; ++i) {
        if (!isfinite(x[i]))
            return RPSD_ENONFINITE;
        if (fabs(x[i]) > limit)
            return RPSD_ERANGE;
    }
    return RPSD_OK;
}

rpsd_status_t rpsd_push_frame(rpsd_t *handle, const double *frame, size_t count)
{
    rpsd_t record;
    rpsd_t *ctx = &record;
    rpsd_status_t status;

    if (!handle || !frame || count == 0)
        return RPSD_EINVAL;
    rpsd_load_context(handle, ctx);
    if (count != ctx->n)
        return RPSD_EGEOMETRY;
    if (ctx->mode == RPSD_STREAM)
        return RPSD_EMODE;
    if (ctx->stats.frames == ctx->max_frames)
        return RPSD_EFULL;
    if (ctx->n > UINT64_MAX - ctx->stats.accepted_samples)
        return RPSD_EOVERFLOW;
    status = rpsd_validate_samples(frame, count, ctx->sample_limit);
    if (status != RPSD_OK)
        return status;

    rpsd_emit_frame(ctx, frame, 0);
    ctx->stats.accepted_samples += (uint64_t)count;
    ctx->mode = RPSD_FRAME;
    rpsd_save_context(handle, ctx);
    return RPSD_OK;
}

rpsd_status_t rpsd_validate_read(uint32_t method, const double *psd, size_t bins, size_t needed,
                                  const uint8_t *mask, size_t capacity, size_t frames)
{
    if (!psd || method < RPSD_MEAN || method > RPSD_BLIND_MAD_SCHWOCK ||
        (!mask && capacity != 0))
        return RPSD_EINVAL;
    if (frames == 0)
        return RPSD_ENODATA;
    if (bins < needed || (mask && capacity < frames))
        return RPSD_ESPACE;
    return RPSD_OK;
}

rpsd_status_t rpsd_get_psd(rpsd_t *handle, rpsd_method_t method, double *out, size_t bins)
{
    rpsd_t record;
    rpsd_status_t status;

    if (!handle)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    status = rpsd_validate_read((uint32_t)method, out, bins, record.bins, NULL, 0,
                                record.stats.frames);
    if (status != RPSD_OK)
        return status;
    rpsd_welch(&record, method, out);
    if (method == RPSD_BLIND_MAD_SCHWOCK)
        rpsd_save_context(handle, &record);
    return RPSD_OK;
}

rpsd_status_t rpsd_get_mask(rpsd_t *handle, uint8_t *out, size_t capacity, size_t *written)
{
    rpsd_t record;
    if (!handle || !out || !written)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    if (record.stats.frames == 0)
        return RPSD_ENODATA;
    if (capacity < record.stats.frames)
        return RPSD_ESPACE;
    rpsd_detect(&record);
    rpsd_save_context(handle, &record);
    memcpy(out, record.mask, record.stats.frames);
    *written = record.stats.frames;
    return RPSD_OK;
}

rpsd_status_t rpsd_get_stats(rpsd_t *handle, rpsd_stats_t *out)
{
    rpsd_t record;
    if (!handle || !out)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    if (record.stats.frames > 0 && !record.mad_valid) {
        rpsd_detect(&record);
        rpsd_save_context(handle, &record);
    }
    *out = record.stats;
    return RPSD_OK;
}
