#include "rpsd_internal.h"

#include <float.h>
#include <math.h>

double rpsd_hann(size_t n, size_t i)
{
    /* Evaluate one half and reflect it to preserve exact symmetry. */
    size_t index = i <= n / 2 ? i : n - i;
    return 0.5 * (1.0 - cos(2.0 * RPSD_PI * (double)index / (double)n));
}

static double power_density(double real, double imaginary, double denominator, double scale)
{
    double largest = fabs(real) < fabs(imaginary) ? fabs(imaginary) : fabs(real);
    double fraction;
    int exponent, denominator_exponent;

    if (largest == 0.0 || largest >= sqrt(DBL_MIN))
        return scale * (real * real + imaginary * imaginary) / denominator;

    /* Square normalized components and apply the net exponent only after
     * division and the one-sided correction. */
    (void)frexp(largest, &exponent);
    real = ldexp(real, -exponent);
    imaginary = ldexp(imaginary, -exponent);
    fraction = frexp(denominator, &denominator_exponent);
    return ldexp(scale * (real * real + imaginary * imaginary) / fraction,
                 2 * exponent - denominator_exponent);
}

void rpsd_emit_frame(rpsd_t *ctx, const double *frame, size_t start)
{
    size_t i;
    double energy = 0.0;
    unsigned char *out = ctx->powers + (size_t)ctx->stats.frames * ctx->bins * sizeof(double);

    for (i = 0; i < ctx->n; ++i) {
        double sample = frame ? frame[i] : rpsd_load(ctx->ring, (start + i) & (ctx->n - 1));
        double y = sample * rpsd_load(ctx->window, i);
        rpsd_store(ctx->re, i, y);
        rpsd_store(ctx->im, i, 0.0);
        energy += y * y;
    }
    rpsd_store(ctx->energies, ctx->stats.frames, energy / ctx->norm);
    rpsd_fft(ctx);
    for (i = 0; i < ctx->bins; ++i) {
        double real = rpsd_load(ctx->re, i);
        double imaginary = rpsd_load(ctx->im, i);
        double scale = i == 0 || i == ctx->n / 2 ? 1.0 : 2.0;
        rpsd_store(out, i, power_density(real, imaginary, ctx->denominator, scale));
    }
    ++ctx->stats.frames;
    ctx->mad_valid = 0;
}
