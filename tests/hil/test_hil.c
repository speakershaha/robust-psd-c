#include "rpsd.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#define N 256
#define H (N / 2)
#define MAX_FRAMES 32
#define FS 1024.0
#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

typedef enum { WARMUP, TRACKING, ALARM } sensor_state;
typedef struct {
    rpsd_t *ctx;
    FILE *events;
    sensor_state state;
    uint32_t clear_frames;
    uint64_t next_sample;
    rpsd_stats_t stats;
    uint8_t mask[MAX_FRAMES];
    size_t rows;
} simulator;

static const char *const state_names[] = {"WARMUP", "TRACKING", "ALARM"};

static void start(simulator *sim, unsigned char *ws, size_t bytes, uint32_t hop)
{
    rpsd_config_t cfg = {N, hop, MAX_FRAMES, FS};
    CHECK(rpsd_init(ws, bytes, &cfg, &sim->ctx) == RPSD_OK);
    sim->state = WARMUP;
    sim->clear_frames = 0;
    sim->next_sample = 0;
    CHECK(rpsd_get_stats(sim->ctx, &sim->stats) == RPSD_OK);
}

static void step(simulator *sim, const char *scenario, const char *event, uint64_t first,
                 const double *samples, size_t count, uint32_t flags, rpsd_status_t expected)
{
    rpsd_stats_t before = sim->stats;
    sensor_state old_state = sim->state;
    int detected = 0;
    uint32_t i;
    size_t written;
    rpsd_status_t result = rpsd_push_samples_at(sim->ctx, first, flags, samples, count);

    CHECK(result == expected);
    CHECK(rpsd_get_stats(sim->ctx, &sim->stats) == RPSD_OK);
    if (result == RPSD_OK) {
        sim->next_sample = first + count;
        if (sim->stats.frames != 0) {
            CHECK(rpsd_get_mask(sim->ctx, sim->mask, sizeof(sim->mask), &written) == RPSD_OK);
            CHECK(written == sim->stats.frames);
        }
        if (sim->stats.gaps != before.gaps) {
            sim->state = WARMUP;
            sim->clear_frames = 0;
        }
        for (i = before.frames; i < sim->stats.frames; ++i) {
            if (sim->mask[i]) {
                detected = 1;
                sim->state = ALARM;
                sim->clear_frames = 0;
            } else if (sim->clear_frames < 3 && ++sim->clear_frames == 3) {
                sim->state = TRACKING;
            }
        }
        if (sim->stats.clipped_blocks != before.clipped_blocks) {
            sim->state = ALARM;
            sim->clear_frames = 0;
        }
    } else {
        CHECK(sim->stats.frames == before.frames && sim->stats.gaps == before.gaps &&
              sim->stats.missing_samples == before.missing_samples &&
              sim->stats.accepted_samples == before.accepted_samples &&
              sim->stats.clipped_blocks == before.clipped_blocks);
    }
    ++sim->rows;
    if (sim->events) {
        CHECK(fprintf(sim->events,
                      "%s,%s,%" PRIu64 ",%zu,%" PRIu32 ",%d,%s,%s,%" PRIu32
                      ",%d,%" PRIu32 ",%.17g,%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                      scenario, event, first, count, flags, (int)result,
                      state_names[old_state], state_names[sim->state], sim->stats.frames,
                      detected, sim->stats.flagged, sim->stats.p_hat, sim->stats.gaps,
                      sim->stats.missing_samples, sim->stats.clipped_blocks) > 0);
    }
}

static void feed(simulator *sim, const char *scenario, const char *event, const double *x,
                 size_t count, uint32_t flags)
{
    step(sim, scenario, event, sim->next_sample, x, count, flags, RPSD_OK);
}

static void fill(double *x, size_t n, double value)
{
    size_t i;
    for (i = 0; i < n; ++i)
        x[i] = value;
}

static void warm(simulator *sim, const char *scenario, const double *clean, unsigned hop)
{
    unsigned i;
    feed(sim, scenario, "first_clean_frame", clean, N, 0);
    CHECK(sim->state == WARMUP);
    for (i = 1; i < 9; ++i) {
        feed(sim, scenario, "warm_clean", clean, hop, 0);
        CHECK(sim->state == (i == 1 ? WARMUP : TRACKING));
    }
}

static void spikes_and_bursts(simulator *sim, unsigned char *ws, size_t bytes)
{
    const size_t lengths[] = {1, 16, 64, 256};
    const size_t spike_offsets[] = {0, N / 2};
    double x[N], clean[N];
    size_t i, j;

    fill(clean, N, 1.0);
    for (i = 0; i < sizeof(spike_offsets) / sizeof(spike_offsets[0]); ++i) {
        start(sim, ws, bytes, N);
        warm(sim, "spike", clean, N);
        fill(x, N, 1.0);
        x[spike_offsets[i]] += 80.0;
        feed(sim, "spike", i == 0 ? "hann_first_sample" : "window_center", x, N, 0);
        CHECK(sim->stats.flagged == (uint32_t)i);
        CHECK(sim->state == (i == 0 ? TRACKING : ALARM));
        for (j = 0; j < 3; ++j) {
            feed(sim, "spike", "recovery", clean, N, 0);
            CHECK(sim->state == (i != 0 && j < 2 ? ALARM : TRACKING));
        }
    }
    start(sim, ws, bytes, H);
    warm(sim, "spike", clean, H);
    fill(x, N, 1.0);
    x[H / 2] += 80.0;
    feed(sim, "spike", "overlap_first_frame", x, H, 0);
    feed(sim, "spike", "overlap_second_frame", clean, H, 0);
    CHECK(sim->mask[9] == 1 && sim->mask[10] == 1 && sim->stats.flagged == 2);

    for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        char event[32];
        size_t length = lengths[i];
        size_t begin = N / 2 - length / 2;
        double amplitude = 80.0 / sqrt((double)length);

        start(sim, ws, bytes, H);
        warm(sim, "burst", clean, H);
        fill(x, N, 1.0);
        for (j = begin; j < begin + length; ++j)
            x[j] += amplitude;
        CHECK(snprintf(event, sizeof(event), "equal_energy_L%zu", length) > 0);
        feed(sim, "burst", event, x, N, 0);
        feed(sim, "burst", "overlap_tail", clean, H, 0);
        CHECK(sim->stats.frames == 12 && sim->mask[10] == 1);
        /* At L=1 the spike lies just after the first overlapping frame. */
        CHECK(sim->mask[9] == (uint8_t)(length > 1));
        /* It is at Hann's zero-weight first point in the third frame. */
        CHECK(sim->mask[11] == (uint8_t)(length > 1));
        CHECK(sim->stats.flagged == (length == 1 ? 1U : 3U) && sim->state == ALARM);
        for (j = 0; j < 3; ++j) {
            feed(sim, "burst", "recovery", clean, H, 0);
            CHECK(sim->state == (j < (length == 1 ? 1U : 2U) ? ALARM : TRACKING));
        }
    }
}

static void dropouts(simulator *sim, unsigned char *ws, size_t bytes)
{
    const uint64_t gaps[] = {1, H, N + 1, 0};
    double x[N], clean[N], psd[N / 2 + 1];
    size_t i, j;

    fill(clean, N, 1.0);
    for (i = 0; i < sizeof(gaps) / sizeof(gaps[0]); ++i) {
        uint64_t boundary;
        uint32_t flags = i == 3 ? RPSD_FLAG_DISCONTINUITY : 0;

        start(sim, ws, bytes, H);
        warm(sim, "dropout", clean, H);
        fill(x, N, 99.0);
        feed(sim, "dropout", "pre_gap_partial", x, 7, 0);
        fill(x, N, 2.0);
        boundary = sim->next_sample + gaps[i];
        step(sim, "dropout", "new_segment_partial", boundary, x, N - 1, flags, RPSD_OK);
        CHECK(sim->stats.gaps == 1 && sim->stats.missing_samples == gaps[i] &&
              sim->stats.frames == 9 && sim->state == WARMUP);
        step(sim, "dropout", "duplicate_packet", boundary, x, N - 1, flags, RPSD_ESEQUENCE);
        step(sim, "dropout", "out_of_order_packet", boundary - 1, x, 1, 0, RPSD_ESEQUENCE);
        feed(sim, "dropout", "new_segment_Nth_sample", x, 1, 0);
        CHECK(sim->stats.frames == 10 && sim->state == ALARM && sim->mask[9] == 1);
        CHECK(rpsd_get_psd(sim->ctx, RPSD_MEAN, psd, N / 2 + 1) == RPSD_OK);
        /* Nine retained unit frames plus one new amplitude-two frame. */
        CHECK(fabs(psd[0] - (13.0 / 10) * (2.0 * N / (3.0 * FS))) < 1e-13);
        start(sim, ws, bytes, H);
        warm(sim, "dropout_recovery", clean, H);
        boundary = sim->next_sample + gaps[i];
        step(sim, "dropout_recovery", "clean_segment", boundary, clean, N, flags, RPSD_OK);
        CHECK(sim->state == WARMUP && sim->stats.frames == 10);
        for (j = 0; j < 2; ++j) {
            feed(sim, "dropout_recovery", "clean_frame", clean, H, 0);
            CHECK(sim->state == (j == 0 ? WARMUP : TRACKING));
        }
    }
}

static void clipping(simulator *sim, unsigned char *ws, size_t bytes)
{
    double x[N], clean[N];
    unsigned flagged, pattern, i;

    fill(clean, N, 1.0);
    for (flagged = 0; flagged <= 1; ++flagged) {
        for (pattern = 0; pattern < 3; ++pattern) {
            const char *labels[] = {"positive_rail", "negative_rail", "alternating_rails"};
            uint32_t flags = flagged ? RPSD_FLAG_CLIPPED : 0;

            start(sim, ws, bytes, N);
            warm(sim, "clipping", clean, N);
            for (i = 0; i < N; ++i) {
                double overdrive = pattern == 0 ? 4.0 : -4.0;
                if (pattern == 2 && i % 2 == 0)
                    overdrive = 4.0;
                x[i] = fmax(-1.0, fmin(1.0, overdrive));
            }
            /* Three continuous frames at the rail, with exactly the same
             * frame energy as the reference. Only device metadata alarms. */
            for (i = 0; i < 3; ++i) {
                feed(sim, "clipping", labels[pattern], x, N, flags);
                CHECK(sim->stats.clipped_blocks == (flagged ? i + 1 : 0) &&
                      sim->stats.flagged == 0 && sim->state == (flagged ? ALARM : TRACKING));
            }
            for (i = 0; i < 3; ++i) {
                feed(sim, "clipping", "recovery", clean, N, 0);
                CHECK(sim->state == (flagged && i < 2 ? ALARM : TRACKING));
            }
        }
    }
}

static FILE *open_report(const char *dir, const char *name)
{
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *file;
    CHECK(length >= 0 && (size_t)length < sizeof(path));
    file = fopen(path, "w");
    if (!file)
        perror(path);
    CHECK(file != NULL);
    return file;
}

int main(int argc, char **argv)
{
    const char *dir = NULL;
    rpsd_config_t cfg = {N, H, MAX_FRAMES, FS};
    simulator sim = {0};
    unsigned char *ws;
    size_t bytes;

    if (argc == 3 && strcmp(argv[1], "--out-dir") == 0 && argv[2][0] != '\0')
        dir = argv[2];
    else if (argc != 1) {
        fprintf(stderr, "usage: %s [--out-dir <dir>]\n", argv[0]);
        return 2;
    }
    if (dir) {
#ifdef _WIN32
        int result = _mkdir(dir);
#else
        int result = mkdir(dir, 0777);
#endif
        CHECK(result == 0 || errno == EEXIST);
        sim.events = open_report(dir, "events.csv");
        CHECK(fputs("scenario,event,first_sample,count,flags,status,old_state,state,frames,"
                    "new_mad_alarm,flagged_total,p_hat,gaps,missing_samples,clipped_blocks\n",
                    sim.events) >= 0);
    }
    CHECK(rpsd_workspace_size_bytes(&cfg, &bytes) == RPSD_OK);
    ws = malloc(bytes);
    CHECK(ws != NULL);
    spikes_and_bursts(&sim, ws, bytes);
    dropouts(&sim, ws, bytes);
    clipping(&sim, ws, bytes);
    free(ws);
    if (dir) {
        FILE *manifest;
        CHECK(fclose(sim.events) == 0);
        manifest = open_report(dir, "manifest.json");
        CHECK(fprintf(manifest,
                      "{\n  \"schema_version\": 1,\n  \"result\": \"pass\",\n  \"nfft\": %u,"
                      "\n  \"fs_hz\": %.0f,\n  \"hops\": [%u, %u],"
                      "\n  \"warmup_clean_frames\": 3,\n  \"burst_lengths\": [1, 16, 64, 256],"
                      "\n  \"drop_sizes\": [1, %u, %u],\n  \"event_rows\": %zu,"
                      "\n  \"events\": \"events.csv\"\n}\n",
                      (unsigned)N, FS, (unsigned)H, (unsigned)N, (unsigned)H,
                      (unsigned)(N + 1), sim.rows) > 0);
        CHECK(fclose(manifest) == 0);
    }
    printf("hil: PASS (spike, burst, dropout, clipping, recovery), %zu event rows\n", sim.rows);
    return 0;
}
