#include "rpsd_internal.h"

void rpsd_fft(rpsd_t *ctx)
{
    size_t n = ctx->n;
    size_t i, j = 0, half;
    unsigned char *re = ctx->re;
    unsigned char *im = ctx->im;

    for (i = 1; i < n; ++i) {
        size_t bit = n / 2;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            double tmp = rpsd_load(re, i);
            rpsd_store(re, i, rpsd_load(re, j));
            rpsd_store(re, j, tmp);
            tmp = rpsd_load(im, i);
            rpsd_store(im, i, rpsd_load(im, j));
            rpsd_store(im, j, tmp);
        }
    }
    for (half = 1; half < n; half *= 2) {
        size_t stride = n / (2 * half);
        for (i = 0; i < n; i += 2 * half) {
            for (j = 0; j < half; ++j) {
                size_t u = i + j;
                size_t v = u + half;
                double wr = rpsd_load(ctx->twiddle_re, j * stride);
                double wi = rpsd_load(ctx->twiddle_im, j * stride);
                double vr = rpsd_load(re, v);
                double vi = rpsd_load(im, v);
                double ur = rpsd_load(re, u);
                double ui = rpsd_load(im, u);
                double tr = wr * vr - wi * vi;
                double ti = wr * vi + wi * vr;
                rpsd_store(re, v, ur - tr);
                rpsd_store(im, v, ui - ti);
                rpsd_store(re, u, ur + tr);
                rpsd_store(im, u, ui + ti);
            }
        }
    }
}
