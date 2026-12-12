// Measure a foreground thread's wakeups alongside optional background CPU work.
#include <cpuid.h>
#include <inttypes.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { MaxWorkers = 16, MaxSeconds = 30, IntervalNs = 10000000,
       SamplesPerSecond = 1000000000 / IntervalNs, MaxBackgroundBatches = 512 };
enum CoreType { Unknown, Performance, Efficiency, CoreTypes };

static atomic_bool running = true;

struct BackgroundWorker {
    uint64_t observations[CoreTypes];
    uint64_t period;
    uint64_t latePeriods;
    unsigned batches;
    bool waitFailed;
};

static enum CoreType current_core(void) {
    unsigned eax, ebx, ecx, edx;
    __cpuid_count(0x1a, 0, eax, ebx, ecx, edx);
    switch (eax >> 24) {
        case 0x40: return Performance;
        case 0x20: return Efficiency;
        default: return Unknown;
    }
}

static void *background_work(void *context) {
    struct BackgroundWorker *worker = context;
    uint64_t state = 1;
    uint64_t deadline = mach_absolute_time();
    while (atomic_load_explicit(&running, memory_order_relaxed)) {
        for (unsigned batch = 0; batch < worker->batches; ++batch) {
            for (unsigned i = 0; i < 8192; ++i) {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
            }
            __asm__ volatile("" : "+r"(state));
            ++worker->observations[current_core()];
        }
        if (worker->period) {
            deadline += worker->period;
            const uint64_t now = mach_absolute_time();
            // Background QoS can coalesce timer wakeups. Finish the queued
            // batches after a late wake so each mode submits the same work.
            if (now > deadline) {
                ++worker->latePeriods;
            } else if (mach_wait_until(deadline) != KERN_SUCCESS) {
                worker->waitFailed = true;
                return NULL;
            }
        }
    }
    return NULL;
}

static int compare_ticks(const void *left, const void *right) {
    uint64_t a = *(const uint64_t *)left, b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

static bool parse_range(const char *value, long minimum, long maximum, long *out) {
    char *end;
    const long number = strtol(value, &end, 10);
    if (end == value || *end != '\0' || number < minimum || number > maximum)
        return false;
    *out = number;
    return true;
}

int main(int argc, char *argv[]) {
    long count = 0, seconds = 2, batches = 0;
    if (argc > 4 || (argc >= 2 && !parse_range(argv[1], 0, MaxWorkers, &count)) ||
        (argc >= 3 && !parse_range(argv[2], 1, MaxSeconds, &seconds)) ||
        (argc == 4 && !parse_range(argv[3], 0, MaxBackgroundBatches, &batches))) {
        fprintf(stderr, "Usage: %s [background workers, 0-16] [seconds, 1-30] "
                "[work batches per 20 ms, 0 for continuous]\n", argv[0]);
        return 2;
    }

    if (__get_cpuid_max(0, NULL) < 0x1a) {
        fputs("CPUID hybrid core type is unavailable.\n", stderr);
        return 1;
    }
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) != 0) {
        fputs("Unable to set the probe's interactive QoS class.\n", stderr);
        return 1;
    }
    mach_timebase_info_data_t clock;
    if (mach_timebase_info(&clock) != KERN_SUCCESS || !clock.numer || !clock.denom) {
        fputs("Unable to read the monotonic clock timebase.\n", stderr);
        return 1;
    }

    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) {
        fputs("Unable to initialize background thread attributes.\n", stderr);
        return 1;
    }
    if (pthread_attr_set_qos_class_np(&attributes, QOS_CLASS_BACKGROUND, 0) != 0) {
        pthread_attr_destroy(&attributes);
        fputs("Unable to set background QoS.\n", stderr);
        return 1;
    }
    pthread_t threads[MaxWorkers];
    struct BackgroundWorker workers[MaxWorkers] = {0};
    const uint64_t period = (uint64_t)IntervalNs * clock.denom / clock.numer;
    long started = 0;
    for (; started < count; ++started) {
        workers[started].batches = batches ? (unsigned)batches : 1;
        workers[started].period = batches ? 2 * period : 0;
        if (pthread_create(&threads[started], &attributes, background_work, &workers[started]) != 0)
            break;
    }
    pthread_attr_destroy(&attributes);

    uint64_t wakeups[CoreTypes] = {0};
    uint64_t late[MaxSeconds * SamplesPerSecond];
    const unsigned sample_count = (unsigned)seconds * SamplesPerSecond;
    uint64_t deadline = mach_absolute_time() + period;
    uint64_t missed = 0;
    unsigned samples = 0;
    if (started == count) {
        for (; samples < sample_count; ++samples) {
            if (mach_wait_until(deadline) != KERN_SUCCESS)
                break;
            const uint64_t now = mach_absolute_time();
            late[samples] = now > deadline ? now - deadline : 0;
            ++wakeups[current_core()];
            const uint64_t skipped = late[samples] / period;
            missed += skipped;
            deadline += (skipped + 1) * period;
        }
    }

    atomic_store_explicit(&running, false, memory_order_relaxed);
    uint64_t background[CoreTypes] = {0};
    uint64_t background_late = 0;
    bool background_wait_failed = false;
    for (long worker = 0; worker < started; ++worker) {
        pthread_join(threads[worker], NULL);
        background_late += workers[worker].latePeriods;
        background_wait_failed |= workers[worker].waitFailed;
        for (unsigned core = 0; core < CoreTypes; ++core)
            background[core] += workers[worker].observations[core];
    }
    if (samples != sample_count || background_wait_failed) {
        fputs("Unable to complete the requested QoS sample.\n", stderr);
        return 1;
    }

    qsort(late, sample_count, sizeof(late[0]), compare_ticks);
    const double us_per_tick = (double)clock.numer / clock.denom / 1000.0;
    printf("{\"backgroundWorkers\":%ld,\"durationSeconds\":%ld,\"wakeups\":%u,\"missedPeriods\":%" PRIu64 ","
           "\"wakeLatencyUs\":{\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f,\"max\":%.2f},"
           "\"foregroundWakeups\":{\"P\":%" PRIu64 ",\"E\":%" PRIu64 ",\"unknown\":%" PRIu64 "},"
           "\"backgroundObservations\":{\"P\":%" PRIu64 ",\"E\":%" PRIu64 ",\"unknown\":%" PRIu64 "},"
           "\"backgroundBatchesPer20ms\":%ld,\"backgroundLatePeriods\":%" PRIu64 "}\n",
           count, seconds, sample_count, missed, late[sample_count / 2 - 1] * us_per_tick,
           late[sample_count * 95 / 100 - 1] * us_per_tick,
           late[sample_count * 99 / 100 - 1] * us_per_tick, late[sample_count - 1] * us_per_tick,
           wakeups[Performance], wakeups[Efficiency], wakeups[Unknown],
           background[Performance], background[Efficiency], background[Unknown], batches, background_late);
    return 0;
}
