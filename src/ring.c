#include "rpsd_internal.h"

void rpsd_append(rpsd_t *ctx, const double *x, size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i) {
        rpsd_store(ctx->ring, ctx->cursor, x[i]);
        ctx->cursor = (ctx->cursor + 1) & (ctx->n - 1);
        --ctx->until_frame;
        if (ctx->until_frame == 0) {
            rpsd_emit_frame(ctx, NULL, ctx->cursor);
            ctx->until_frame = ctx->hop;
        }
    }
}

static rpsd_status_t push(rpsd_t *handle, rpsd_t *ctx, uint64_t first_sample, uint32_t flags,
                          const double *x, size_t count)
{
    uint64_t missing = 0;
    int gap, clipped;
    size_t until;
    rpsd_status_t status;

    if (!x || count == 0 || (flags & ~(RPSD_FLAG_DISCONTINUITY | RPSD_FLAG_CLIPPED)))
        return RPSD_EINVAL;
    if (ctx->mode == RPSD_FRAME)
        return RPSD_EMODE;
    if (ctx->mode == RPSD_STREAM) {
        if (first_sample < ctx->next_sample)
            return RPSD_ESEQUENCE;
        missing = first_sample - ctx->next_sample;
    }
    gap = missing != 0 || (flags & RPSD_FLAG_DISCONTINUITY) != 0;
    clipped = (flags & RPSD_FLAG_CLIPPED) != 0;
    if (count > UINT64_MAX - first_sample ||
        count > UINT64_MAX - ctx->stats.accepted_samples ||
        count > SIZE_MAX / sizeof(*x) ||
        missing > UINT64_MAX - ctx->stats.missing_samples ||
        (gap && ctx->stats.gaps == UINT64_MAX) ||
        (clipped && ctx->stats.clipped_blocks == UINT64_MAX))
        return RPSD_EOVERFLOW;

    until = gap ? ctx->n : ctx->until_frame;
    if (count >= until && (count - until) / ctx->hop >= ctx->max_frames - ctx->stats.frames)
        return RPSD_EFULL;
    status = rpsd_validate_samples(x, count, ctx->sample_limit);
    if (status != RPSD_OK)
        return status;

    if (gap) {
        ctx->cursor = 0;
        ctx->until_frame = ctx->n;
        ++ctx->stats.gaps;
        ctx->stats.missing_samples += missing;
    }
    if (clipped)
        ++ctx->stats.clipped_blocks;
    rpsd_append(ctx, x, count);
    ctx->next_sample = first_sample + (uint64_t)count;
    ctx->stats.accepted_samples += (uint64_t)count;
    ctx->mode = RPSD_STREAM;
    rpsd_save_context(handle, ctx);
    return RPSD_OK;
}

rpsd_status_t rpsd_push_samples_at(rpsd_t *handle, uint64_t first_sample, uint32_t flags,
                                  const double *x, size_t count)
{
    rpsd_t record;
    if (!handle)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    return push(handle, &record, first_sample, flags, x, count);
}

rpsd_status_t rpsd_push_samples(rpsd_t *handle, const double *x, size_t count)
{
    rpsd_t record;
    if (!handle)
        return RPSD_EINVAL;
    rpsd_load_context(handle, &record);
    return push(handle, &record, record.next_sample, 0, x, count);
}
