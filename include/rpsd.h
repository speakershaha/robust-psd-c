#ifndef RPSD_H
#define RPSD_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(RPSD_BUILD_SHARED)
#define RPSD_API __declspec(dllexport)
#elif defined(_WIN32) && defined(RPSD_USE_SHARED)
#define RPSD_API __declspec(dllimport)
#elif defined(__GNUC__) && defined(RPSD_BUILD_SHARED)
#define RPSD_API __attribute__((visibility("default")))
#else
#define RPSD_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define RPSD_VERSION_MAJOR 0
#define RPSD_VERSION_MINOR 2
#define RPSD_VERSION_PATCH 0

typedef enum {
    RPSD_OK = 0,
    RPSD_EINVAL = 1,
    RPSD_EGEOMETRY = 2,
    RPSD_ESPACE = 3,
    RPSD_EOVERFLOW = 4,
    RPSD_ENODATA = 5,
    RPSD_EFULL = 6,
    RPSD_ENONFINITE = 7,
    RPSD_ESEQUENCE = 8,
    RPSD_EMODE = 9,
    RPSD_ERANGE = 10
} rpsd_status_t;

typedef enum {
    RPSD_MEAN = 1,
    RPSD_MEDIAN = 2,
    RPSD_BLIND_MAD_SCHWOCK = 3
} rpsd_method_t;

typedef struct rpsd_context rpsd_t;
typedef struct {
    uint32_t nfft, hop, max_frames;
    double fs_hz;
} rpsd_config_t;

#define RPSD_FLAG_DISCONTINUITY UINT32_C(1)
#define RPSD_FLAG_CLIPPED       UINT32_C(2)

typedef struct {
    uint64_t accepted_samples, gaps, missing_samples, clipped_blocks;
    uint32_t frames, flagged, saturated, n_clean;
    double p_hat, p_eff, q_eff, bias_factor;
} rpsd_stats_t;

/* Storage must stay alive for the record. One caller at a time per context.
 * Input and output arrays must be valid and disjoint from the workspace.
 * The returned size includes padding for an arbitrary starting address. */
RPSD_API rpsd_status_t rpsd_workspace_size_bytes(const rpsd_config_t *cfg, size_t *bytes);
RPSD_API rpsd_status_t rpsd_init(void *workspace, size_t bytes, const rpsd_config_t *cfg,
                                rpsd_t **ctx);

/* Blocks must be nonempty. The first explicit index establishes the origin.
 * The exclusive end of the block must be representable as uint64_t.
 * Clipping is counted per accepted flagged block. A jump and a discontinuity
 * flag on the same block count as one gap. Explicit frames count N samples each. */
RPSD_API rpsd_status_t rpsd_push_samples(rpsd_t *ctx, const double *x, size_t count);
RPSD_API rpsd_status_t rpsd_push_samples_at(rpsd_t *ctx, uint64_t first_sample, uint32_t flags,
                                           const double *x, size_t count);
RPSD_API rpsd_status_t rpsd_push_frame(rpsd_t *ctx, const double *frame, size_t count);

/* PSD writes N/2+1 bins. The mask writes one byte per complete frame.
 * Stats are available before the first frame, with zero estimator fields. */
RPSD_API rpsd_status_t rpsd_get_psd(rpsd_t *ctx, rpsd_method_t method, double *out, size_t bins);
RPSD_API rpsd_status_t rpsd_get_mask(rpsd_t *ctx, uint8_t *out, size_t capacity, size_t *written);
RPSD_API rpsd_status_t rpsd_get_stats(rpsd_t *ctx, rpsd_stats_t *out);
RPSD_API rpsd_status_t rpsd_reset(rpsd_t *ctx);

#ifdef __cplusplus
}
#endif
#endif
