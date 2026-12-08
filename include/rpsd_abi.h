#ifndef RPSD_ABI_H
#define RPSD_ABI_H

#include "rpsd.h"

#ifdef __cplusplus
extern "C" {
#endif

RPSD_API uint32_t rpsd_abi_version(void);
RPSD_API int32_t rpsd_v1_size(uint32_t n, uint32_t hop, uint32_t kmax, double fs, uint64_t *bytes);
RPSD_API int32_t rpsd_v1_init(void *ws, uint64_t bytes, uint32_t n, uint32_t hop,
                             uint32_t kmax, double fs, void **handle);
RPSD_API int32_t rpsd_v1_push(void *handle, const double *x, uint64_t count,
                             uint64_t first_sample, uint32_t flags);

/* frames and p_hat are mandatory. A NULL mask with zero capacity omits it. */
RPSD_API int32_t rpsd_v1_read(void *handle, uint32_t method, double *psd, uint64_t bins,
                             uint8_t *mask, uint64_t mask_capacity, uint32_t *frames,
                             double *p_hat);
RPSD_API int32_t rpsd_v1_reset(void *handle);
RPSD_API int32_t rpsd_v1_batch(void *ws, uint64_t bytes, uint32_t n, uint32_t hop,
                              uint32_t kmax, double fs, const double *x, uint64_t count,
                              uint32_t method, double *psd, uint64_t bins, uint8_t *mask,
                              uint64_t mask_capacity, uint32_t *frames, double *p_hat);

#ifdef __cplusplus
}
#endif
#endif
