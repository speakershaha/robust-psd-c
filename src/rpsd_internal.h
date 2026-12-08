#ifndef RPSD_INTERNAL_H
#define RPSD_INTERNAL_H

#include "rpsd.h"
#include <string.h>

#define RPSD_PI 3.141592653589793238462643383279502884

typedef enum { RPSD_EMPTY, RPSD_STREAM, RPSD_FRAME } rpsd_input_mode;

struct rpsd_context {
    size_t n, hop, bins, max_frames;
    double norm, denominator, sample_limit;
    unsigned char *ring, *window, *twiddle_re, *twiddle_im, *re, *im;
    unsigned char *powers, *energies, *scratch;
    uint8_t *mask;
    size_t cursor, until_frame;
    uint64_t next_sample;
    rpsd_input_mode mode;
    int mad_valid;
    rpsd_stats_t stats;
};

typedef struct {
    size_t bytes, arrays_offset, double_count;
    double denominator, sample_limit;
} rpsd_layout;

/* A workspace may be a declared byte array. Copy values through their
 * object representations so no typed access aliases that array. */
static inline double rpsd_load(const unsigned char *cells, size_t index)
{
    double value;
    memcpy(&value, cells + index * sizeof(value), sizeof(value));
    return value;
}

static inline void rpsd_store(unsigned char *cells, size_t index, double value)
{
    memcpy(cells + index * sizeof(value), &value, sizeof(value));
}

static inline void rpsd_load_context(const rpsd_t *handle, rpsd_t *record)
{
    memcpy(record, handle, sizeof(*record));
}

static inline void rpsd_save_context(rpsd_t *handle, const rpsd_t *record)
{
    memcpy(handle, record, sizeof(*record));
}

rpsd_status_t rpsd_layout_for(const rpsd_config_t *cfg, rpsd_layout *layout);
void rpsd_init_context(void *workspace, const rpsd_config_t *cfg, const rpsd_layout *layout,
                       rpsd_t **ctx);
rpsd_status_t rpsd_validate_samples(const double *x, size_t count, double limit);
rpsd_status_t rpsd_validate_read(uint32_t method, const double *psd, size_t bins, size_t needed,
                                  const uint8_t *mask, size_t capacity, size_t frames);
void rpsd_append(rpsd_t *ctx, const double *x, size_t count);
void rpsd_emit_frame(rpsd_t *ctx, const double *frame, size_t start);
double rpsd_hann(size_t n, size_t i);
void rpsd_fft(rpsd_t *ctx);
void rpsd_sort(unsigned char *values, size_t n);
double rpsd_median_sorted(const unsigned char *values, size_t n);
void rpsd_welch(rpsd_t *ctx, rpsd_method_t method, double *out);
void rpsd_detect(rpsd_t *ctx);

#endif
