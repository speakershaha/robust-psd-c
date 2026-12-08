#include "rpsd_internal.h"

#include <float.h>
#include <math.h>

static double log_energy(double energy)
{
    return log(fmax(energy, DBL_MIN));
}

static size_t round_half_even(double value)
{
    size_t whole = (size_t)value;
    double remainder = value - (double)whole;
    if (remainder > 0.5 || (remainder == 0.5 && (whole & 1) != 0))
        ++whole;
    return whole;
}

static double schwock_bias(size_t clean, double q)
{
    double h = (double)(clean - 1) * q;
    size_t r = (size_t)h + 1;
    size_t i;
    double bias = 0.0;

    for (i = 0; i < r; ++i)
        bias += 1.0 / (double)(clean - i);
    if (clean > r)
        bias += (h - (double)(r - 1)) / (double)(clean - r);
    return bias;
}

void rpsd_detect(rpsd_t *ctx)
{
    rpsd_stats_t *stats = &ctx->stats;
    size_t n = stats->frames;
    size_t i, lower, clean;
    uint32_t flagged = 0;
    double center, q25, fraction, delta, threshold;

    if (ctx->mad_valid)
        return;
    for (i = 0; i < n; ++i)
        rpsd_store(ctx->scratch, i, log_energy(rpsd_load(ctx->energies, i)));
    rpsd_sort(ctx->scratch, n);
    center = rpsd_median_sorted(ctx->scratch, n);
    lower = (n - 1) / 4;
    fraction = (double)((n - 1) % 4) * 0.25;
    q25 = rpsd_load(ctx->scratch, lower);
    if (fraction != 0.0) {
        double upper = rpsd_load(ctx->scratch, lower + 1);
        delta = upper - q25;
        /* Match NumPy's linear interpolation from the closer endpoint. */
        if (fraction < 0.5)
            q25 += fraction * delta;
        else
            q25 = upper - (1.0 - fraction) * delta;
    }
    threshold = center + 2.5 * ((center - q25) / 0.6745);

    for (i = 0; i < n; ++i) {
        ctx->mask[i] = (uint8_t)(log_energy(rpsd_load(ctx->energies, i)) > threshold);
        flagged += ctx->mask[i];
    }
    stats->flagged = flagged;
    stats->p_hat = (double)flagged / (double)n;
    stats->saturated = (uint32_t)(stats->p_hat >= 0.45);
    stats->p_eff = fmin(stats->p_hat, 0.45);
    clean = round_half_even((1.0 - stats->p_eff) * (double)n);
    if (clean == 0)
        clean = 1;
    stats->n_clean = (uint32_t)clean;
    stats->q_eff = 0.5 / (1.0 - stats->p_eff);
    stats->bias_factor = schwock_bias(clean, stats->q_eff);
    ctx->mad_valid = 1;
}
