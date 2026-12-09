#include "rpsd.h"

enum { N = 256, HOP = 128, KMAX = 63, BINS = N / 2 + 1 };

/* Ring, Hann, FFT tables/buffers, periodograms, energy, scratch, and mask.
 * Allow 256 extra bytes for the context and alignment. */
static unsigned char workspace[(5 * N + (BINS + 2) * KMAX) * sizeof(double) + KMAX + 256];
static double input[N];
static double psd[BINS];
static uint8_t mask[KMAX];
static volatile double sink;

int main(void)
{
    const rpsd_config_t cfg = {N, HOP, KMAX, 1024.0};
    const rpsd_method_t methods[] = {RPSD_MEAN, RPSD_MEDIAN, RPSD_BLIND_MAD_SCHWOCK};
    rpsd_t *ctx;
    size_t bytes, written, i;
    rpsd_stats_t stats;

    if (rpsd_workspace_size_bytes(&cfg, &bytes) != RPSD_OK ||
        bytes > sizeof(workspace) ||
        rpsd_init(workspace, bytes, &cfg, &ctx) != RPSD_OK)
        return 1;
    input[N / 2] = 1.0;
    if (rpsd_push_samples_at(ctx, 0, 0, input, N) != RPSD_OK)
        return 1;
    for (i = 0; i < sizeof(methods) / sizeof(methods[0]); ++i) {
        if (rpsd_get_psd(ctx, methods[i], psd, BINS) != RPSD_OK)
            return 1;
        sink = psd[1];
    }
    if (rpsd_get_mask(ctx, mask, KMAX, &written) != RPSD_OK ||
        rpsd_get_stats(ctx, &stats) != RPSD_OK || rpsd_reset(ctx) != RPSD_OK)
        return 1;
    sink = sink + (double)written + (double)mask[0] + stats.bias_factor;
    return 0;
}
