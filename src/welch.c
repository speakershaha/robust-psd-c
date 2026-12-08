#include "rpsd_internal.h"

static void sift_down(unsigned char *values, size_t root, size_t end)
{
    while (root < end / 2) {
        size_t child = 2 * root + 1;
        double root_value = rpsd_load(values, root);
        double child_value = rpsd_load(values, child);
        if (child + 1 < end && child_value < rpsd_load(values, child + 1)) {
            ++child;
            child_value = rpsd_load(values, child);
        }
        if (root_value >= child_value)
            break;
        rpsd_store(values, root, child_value);
        rpsd_store(values, child, root_value);
        root = child;
    }
}

void rpsd_sort(unsigned char *values, size_t n)
{
    size_t i;

    for (i = n / 2; i > 0; --i)
        sift_down(values, i - 1, n);
    for (i = n; i > 1; --i) {
        double tmp = rpsd_load(values, i - 1);
        rpsd_store(values, i - 1, rpsd_load(values, 0));
        rpsd_store(values, 0, tmp);
        sift_down(values, 0, i - 1);
    }
}

double rpsd_median_sorted(const unsigned char *values, size_t n)
{
    double upper = rpsd_load(values, n / 2);
    if (n % 2 != 0)
        return upper;
    return (rpsd_load(values, n / 2 - 1) + upper) * 0.5;
}

static double median_bias(size_t n)
{
    size_t i;
    double bias = 1.0;
    for (i = 1; i <= (n - 1) / 2; ++i)
        bias += 1.0 / (2.0 * (double)i + 1.0) - 1.0 / (2.0 * (double)i);
    return bias;
}

void rpsd_welch(rpsd_t *ctx, rpsd_method_t method, double *out)
{
    size_t bins = ctx->bins;
    size_t n = ctx->stats.frames;
    size_t i, j;
    double bias;

    if (method == RPSD_MEAN) {
        for (i = 0; i < bins; ++i) {
            double mean = 0.0;
            for (j = 0; j < n; ++j)
                mean += (rpsd_load(ctx->powers, j * bins + i) - mean) / (double)(j + 1);
            out[i] = mean;
        }
        return;
    }
    if (method == RPSD_BLIND_MAD_SCHWOCK) {
        rpsd_detect(ctx);
        bias = ctx->stats.bias_factor;
    } else {
        bias = median_bias(n);
    }
    for (i = 0; i < bins; ++i) {
        for (j = 0; j < n; ++j)
            rpsd_store(ctx->scratch, j, rpsd_load(ctx->powers, j * bins + i));
        rpsd_sort(ctx->scratch, n);
        out[i] = rpsd_median_sorted(ctx->scratch, n) / bias;
    }
}
