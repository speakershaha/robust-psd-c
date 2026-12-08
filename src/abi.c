#include "rpsd_abi.h"
#include "rpsd_internal.h"

#include <string.h>

uint32_t rpsd_abi_version(void)
{
    return UINT32_C(1);
}

int32_t rpsd_v1_size(uint32_t n, uint32_t hop, uint32_t kmax, double fs, uint64_t *bytes)
{
    rpsd_config_t cfg = {n, hop, kmax, fs};
    size_t native_size;
    rpsd_status_t status;

    if (!bytes)
        return RPSD_EINVAL;
    status = rpsd_workspace_size_bytes(&cfg, &native_size);
    if (status != RPSD_OK)
        return status;
#if SIZE_MAX > UINT64_MAX
    if (native_size > UINT64_MAX)
        return RPSD_EOVERFLOW;
#endif
    *bytes = (uint64_t)native_size;
    return RPSD_OK;
}

int32_t rpsd_v1_init(void *ws, uint64_t bytes, uint32_t n, uint32_t hop, uint32_t kmax,
                     double fs, void **handle)
{
    rpsd_config_t cfg = {n, hop, kmax, fs};
    rpsd_status_t status;
    rpsd_t *ctx;

    if (!handle)
        return RPSD_EINVAL;
    if (bytes > SIZE_MAX)
        return RPSD_EOVERFLOW;
    status = rpsd_init(ws, (size_t)bytes, &cfg, &ctx);
    if (status == RPSD_OK)
        *handle = ctx;
    return status;
}

int32_t rpsd_v1_push(void *handle, const double *x, uint64_t count, uint64_t first_sample,
                     uint32_t flags)
{
    if (count > SIZE_MAX)
        return RPSD_EOVERFLOW;
    return rpsd_push_samples_at(handle, first_sample, flags, x, (size_t)count);
}

static void read_record(rpsd_t *ctx, uint32_t method, double *psd, uint8_t *mask,
                        uint32_t *frames, double *p_hat)
{
    rpsd_welch(ctx, (rpsd_method_t)method, psd);
    rpsd_detect(ctx);
    if (mask)
        memcpy(mask, ctx->mask, ctx->stats.frames);
    *frames = ctx->stats.frames;
    *p_hat = ctx->stats.p_hat;
}

int32_t rpsd_v1_read(void *handle, uint32_t method, double *psd, uint64_t bins, uint8_t *mask,
                     uint64_t mask_capacity, uint32_t *frames, double *p_hat)
{
    rpsd_t record;
    rpsd_status_t status;

    if (!handle || !frames || !p_hat)
        return RPSD_EINVAL;
    if (bins > SIZE_MAX || mask_capacity > SIZE_MAX)
        return RPSD_EOVERFLOW;
    rpsd_load_context(handle, &record);
    status = rpsd_validate_read(method, psd, (size_t)bins, record.bins, mask,
                                (size_t)mask_capacity, record.stats.frames);
    if (status != RPSD_OK)
        return status;
    read_record(&record, method, psd, mask, frames, p_hat);
    rpsd_save_context(handle, &record);
    return RPSD_OK;
}

int32_t rpsd_v1_reset(void *handle)
{
    return rpsd_reset(handle);
}

int32_t rpsd_v1_batch(void *ws, uint64_t bytes, uint32_t n, uint32_t hop, uint32_t kmax,
                      double fs, const double *x, uint64_t count, uint32_t method,
                      double *psd, uint64_t bins, uint8_t *mask, uint64_t mask_capacity,
                      uint32_t *frames, double *p_hat)
{
    rpsd_config_t cfg = {n, hop, kmax, fs};
    rpsd_layout layout;
    rpsd_t *handle;
    rpsd_t record;
    rpsd_status_t status;
    size_t nframes;

    if (!ws || !x || count == 0 || !frames || !p_hat)
        return RPSD_EINVAL;
    if (bytes > SIZE_MAX || count > SIZE_MAX / sizeof(*x) ||
        bins > SIZE_MAX || mask_capacity > SIZE_MAX)
        return RPSD_EOVERFLOW;
    status = rpsd_layout_for(&cfg, &layout);
    if (status != RPSD_OK)
        return status;
    if (bytes < layout.bytes)
        return RPSD_ESPACE;
    nframes = count < n ? 0 : 1 + (size_t)(count - n) / hop;
    if (nframes > kmax)
        return RPSD_EFULL;
    /* Even a record too short for a frame must pass input validation. */
    status = rpsd_validate_samples(x, (size_t)count, layout.sample_limit);
    if (status != RPSD_OK)
        return status;
    status = rpsd_validate_read(method, psd, (size_t)bins, n / 2 + 1, mask,
                                (size_t)mask_capacity, nframes);
    if (status != RPSD_OK)
        return status;

    rpsd_init_context(ws, &cfg, &layout, &handle);
    rpsd_load_context(handle, &record);
    rpsd_append(&record, x, (size_t)count);
    record.mode = RPSD_STREAM;
    record.next_sample = count;
    record.stats.accepted_samples = count;
    read_record(&record, method, psd, mask, frames, p_hat);
    rpsd_save_context(handle, &record);
    return RPSD_OK;
}
