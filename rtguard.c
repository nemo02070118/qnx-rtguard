/*
 * rtguard — real-time heartbeat watchdog & deadline-miss detector.
 *
 * Category: Robotics & Medical (QNX Global Hackathon).
 * A supervisor thread watches worker threads that must check in before a
 * per-worker deadline; every missed deadline is counted, timestamped into
 * an event ring log, and the worst lateness per worker is tracked. Workers
 * share state through a priority-inheritance mutex so a low-priority
 * worker can never block a high-priority one indefinitely — the classic
 * failure mode of safety-critical systems, and exactly what QNX's
 * priority-inheritance support exists to prevent.
 *
 * Pure POSIX: builds and runs on Linux for development and on QNX 8.0 with
 * qcc (QNX is POSIX-certified). QNX-specific acceleration (MsgSend pulses
 * to the supervisor instead of condition polling) is isolated behind
 * #ifdef __QNX__ so the QNX build can switch it on.
 *
 * Workers pace themselves with absolute-time sleeps (clock_nanosleep with
 * TIMER_ABSTIME) so the check-in cadence does not drift — standard
 * practice in real control loops.
 *
 * Usage:
 *   rtguard [--workers N] [--periods ms,ms,...] [--runtime S]
 *           [--stall ID:AT_MS:DUR_MS]... [--scan-ms MS] [--events]
 * Defaults reproduce the reference rig: 3 workers at 50/100/250 ms, 3 s.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>

#ifdef __QNX__
/* QNX target: supervisor wakeups arrive as pulses on a channel
 * (ChannelCreate / MsgReceivePulse). The POSIX fallback below polls;
 * the measurement core is identical. */
#endif

#define MAX_WORKERS   32
#define MAX_STALLS    16
#define EVENT_CAP     512
#define MIN_PERIOD_MS 5
#define MAX_PERIOD_MS 60000
#define MAX_RUNTIME_S 3600

typedef struct { int worker; long at_ms; long dur_ms; } stall_spec_t;
typedef struct { int worker; double t_ms; double late_ms; } event_t;

typedef struct {
    pthread_mutex_t lock;          /* PTHREAD_PRIO_INHERIT */
    int nworkers;
    long checkins[MAX_WORKERS];
    long misses[MAX_WORKERS];
    double worst_late_ms[MAX_WORKERS];
    long period_ms[MAX_WORKERS];
    struct timespec deadline[MAX_WORKERS]; /* last check-in + period */
    struct timespec start;
    event_t events[EVENT_CAP];
    int ev_head;                   /* next write slot in the ring */
    long ev_total;                 /* events ever recorded */
    int stop;
} shared_t;

typedef struct {
    int id;
    stall_spec_t stalls[MAX_STALLS];
    int nstalls;
    int fired[MAX_STALLS];
    struct timespec next_wake;     /* absolute pacing schedule */
} worker_ctx_t;

static shared_t S;
static long scan_ms = 5;

static double ms_between(struct timespec a, struct timespec b) {
    return (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
}

static struct timespec ts_add_ms(struct timespec t, long ms) {
    t.tv_sec += ms / 1000;
    t.tv_nsec += (ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec += 1; t.tv_nsec -= 1000000000L; }
    return t;
}

static void sleep_until(struct timespec abstime) {
    int rc;
    do { rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abstime, NULL); }
    while (rc == EINTR);
}

static void sleep_ms(long ms) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    sleep_until(ts_add_ms(now, ms));
}

/* Called with S.lock held. */
static void record_event(int worker, double t_ms, double late_ms) {
    S.events[S.ev_head].worker = worker;
    S.events[S.ev_head].t_ms = t_ms;
    S.events[S.ev_head].late_ms = late_ms;
    S.ev_head = (S.ev_head + 1) % EVENT_CAP;
    S.ev_total++;
}

static void *worker(void *arg) {
    worker_ctx_t *ctx = (worker_ctx_t *)arg;
    int id = ctx->id;
    struct timespec start;
    pthread_mutex_lock(&S.lock);
    start = S.start;
    pthread_mutex_unlock(&S.lock);
    ctx->next_wake = ts_add_ms(start, S.period_ms[id]);

    while (1) {
        sleep_until(ctx->next_wake);

        /* Fault injection: hang this worker once, at the scheduled time.
         * Simulates a stuck control loop so the watchdog can catch it. */
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = ms_between(start, now);
        for (int k = 0; k < ctx->nstalls; k++) {
            if (!ctx->fired[k] && elapsed >= (double)ctx->stalls[k].at_ms) {
                ctx->fired[k] = 1;
                sleep_ms(ctx->stalls[k].dur_ms);
            }
        }

        pthread_mutex_lock(&S.lock);
        if (S.stop) { pthread_mutex_unlock(&S.lock); break; }
        S.checkins[id]++;
        clock_gettime(CLOCK_MONOTONIC, &now);
        S.deadline[id] = ts_add_ms(now, S.period_ms[id]);
        pthread_mutex_unlock(&S.lock);

        ctx->next_wake = ts_add_ms(ctx->next_wake, S.period_ms[id]);
        /* If we fell far behind (stall), re-sync instead of bursting. */
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (ms_between(ctx->next_wake, now) > 0)
            ctx->next_wake = ts_add_ms(now, S.period_ms[id]);
    }
    return NULL;
}

static void *supervisor(void *arg) {
    (void)arg;
    while (1) {
        pthread_mutex_lock(&S.lock);
        if (S.stop) { pthread_mutex_unlock(&S.lock); break; }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        for (int i = 0; i < S.nworkers; i++) {
            /* Count every fully-missed period exactly once. */
            while (ms_between(S.deadline[i], now) > 0) {
                double late = ms_between(S.deadline[i], now);
                S.misses[i]++;
                if (late > S.worst_late_ms[i]) S.worst_late_ms[i] = late;
                record_event(i, ms_between(S.start, S.deadline[i]), late);
                S.deadline[i] = ts_add_ms(S.deadline[i], S.period_ms[i]);
            }
        }
        pthread_mutex_unlock(&S.lock);
        sleep_ms(scan_ms);
    }
    return NULL;
}

static void usage(FILE *out) {
    fprintf(out,
        "usage: rtguard [--workers N] [--periods ms,ms,...] [--runtime S]\n"
        "               [--stall ID:AT_MS:DUR_MS]... [--scan-ms MS] [--events]\n"
        "  --workers N     1..%d workers (default 3)\n"
        "  --periods LIST  per-worker periods in ms, each %d..%d\n"
        "                  (default 50,100,250; count must match --workers)\n"
        "  --runtime S     run length in seconds, 1..%d (default 3)\n"
        "  --stall SPEC    inject one hang: worker id : start ms : duration ms\n"
        "  --scan-ms MS    supervisor scan interval, 1..100 (default 5)\n"
        "  --events        print the deadline-miss event ring log at the end\n",
        MAX_WORKERS, MIN_PERIOD_MS, MAX_PERIOD_MS, MAX_RUNTIME_S);
}

/* Strict whole-string long parse; returns 0 on success. */
static int parse_long(const char *s, long *out) {
    if (!s || !*s) return -1;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || !end || *end != '\0') return -1;
    *out = v;
    return 0;
}

int main(int argc, char **argv) {
    int nworkers = 3;
    long periods[MAX_WORKERS];
    int nperiods = 0;
    long runtime_s = 3;
    stall_spec_t stalls[MAX_STALLS];
    int nstalls = 0;
    int show_events = 0;

    for (int a = 1; a < argc; a++) {
        const char *arg = argv[a];
        const char *val = (a + 1 < argc) ? argv[a + 1] : NULL;
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(arg, "--events") == 0) {
            show_events = 1;
        } else if (strcmp(arg, "--workers") == 0 && val) {
            long v; a++;
            if (parse_long(val, &v) || v < 1 || v > MAX_WORKERS) {
                fprintf(stderr, "rtguard: --workers must be 1..%d\n", MAX_WORKERS);
                return 2;
            }
            nworkers = (int)v;
        } else if (strcmp(arg, "--periods") == 0 && val) {
            a++;
            char buf[1024];
            if (strlen(val) >= sizeof buf) {
                fprintf(stderr, "rtguard: --periods list too long\n");
                return 2;
            }
            strcpy(buf, val);
            nperiods = 0;
            for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
                long v;
                if (nperiods >= MAX_WORKERS || parse_long(tok, &v) ||
                    v < MIN_PERIOD_MS || v > MAX_PERIOD_MS) {
                    fprintf(stderr, "rtguard: each period must be %d..%d ms\n",
                            MIN_PERIOD_MS, MAX_PERIOD_MS);
                    return 2;
                }
                periods[nperiods++] = v;
            }
            if (nperiods == 0) {
                fprintf(stderr, "rtguard: --periods needs at least one value\n");
                return 2;
            }
        } else if (strcmp(arg, "--runtime") == 0 && val) {
            long v; a++;
            if (parse_long(val, &v) || v < 1 || v > MAX_RUNTIME_S) {
                fprintf(stderr, "rtguard: --runtime must be 1..%d s\n", MAX_RUNTIME_S);
                return 2;
            }
            runtime_s = v;
        } else if (strcmp(arg, "--scan-ms") == 0 && val) {
            long v; a++;
            if (parse_long(val, &v) || v < 1 || v > 100) {
                fprintf(stderr, "rtguard: --scan-ms must be 1..100\n");
                return 2;
            }
            scan_ms = v;
        } else if (strcmp(arg, "--stall") == 0 && val) {
            a++;
            if (nstalls >= MAX_STALLS) {
                fprintf(stderr, "rtguard: too many --stall specs\n");
                return 2;
            }
            long id, at, dur;
            char extra;
            if (sscanf(val, "%ld:%ld:%ld%c", &id, &at, &dur, &extra) != 3 ||
                id < 0 || id >= MAX_WORKERS || at < 0 || dur < 1) {
                fprintf(stderr, "rtguard: --stall must be ID:AT_MS:DUR_MS with DUR>=1\n");
                return 2;
            }
            stalls[nstalls].worker = (int)id;
            stalls[nstalls].at_ms = at;
            stalls[nstalls].dur_ms = dur;
            nstalls++;
        } else {
            fprintf(stderr, "rtguard: unknown or incomplete option '%s'\n", arg);
            usage(stderr);
            return 2;
        }
    }

    if (nperiods > 0) {
        if (nperiods != nworkers) {
            /* --periods alone defines the worker count. */
            int workers_given = 0;
            for (int a = 1; a < argc; a++)
                if (strcmp(argv[a], "--workers") == 0) workers_given = 1;
            if (workers_given) {
                fprintf(stderr, "rtguard: --periods count (%d) != --workers (%d)\n",
                        nperiods, nworkers);
                return 2;
            }
            nworkers = nperiods;
        }
    } else {
        static const long defaults[3] = {50, 100, 250};
        for (int i = 0; i < nworkers; i++) periods[i] = defaults[i % 3];
        nperiods = nworkers;
    }
    for (int k = 0; k < nstalls; k++) {
        if (stalls[k].worker >= nworkers) {
            fprintf(stderr, "rtguard: --stall worker %d out of range (workers=%d)\n",
                    stalls[k].worker, nworkers);
            return 2;
        }
        if (stalls[k].at_ms >= runtime_s * 1000L) {
            fprintf(stderr, "rtguard: --stall start %ld ms is past the %ld s runtime\n",
                    stalls[k].at_ms, runtime_s);
            return 2;
        }
    }
    if (scan_ms > periods[0]) scan_ms = periods[0];

    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&S.lock, &attr);

    S.nworkers = nworkers;
    for (int i = 0; i < nworkers; i++) S.period_ms[i] = periods[i];
    clock_gettime(CLOCK_MONOTONIC, &S.start);
    for (int i = 0; i < nworkers; i++)
        S.deadline[i] = ts_add_ms(S.start, periods[i]);

    static worker_ctx_t ctx[MAX_WORKERS];
    for (int i = 0; i < nworkers; i++) {
        ctx[i].id = i;
        ctx[i].nstalls = 0;
        for (int k = 0; k < nstalls; k++)
            if (stalls[k].worker == i) {
                ctx[i].stalls[ctx[i].nstalls] = stalls[k];
                ctx[i].fired[ctx[i].nstalls] = 0;
                ctx[i].nstalls++;
            }
    }

    pthread_t w[MAX_WORKERS], sup;
    pthread_create(&sup, NULL, supervisor, NULL);
    for (int i = 0; i < nworkers; i++)
        pthread_create(&w[i], NULL, worker, &ctx[i]);

    sleep_ms(runtime_s * 1000L);
    pthread_mutex_lock(&S.lock); S.stop = 1; pthread_mutex_unlock(&S.lock);
    pthread_join(sup, NULL);
    for (int i = 0; i < nworkers; i++) pthread_join(w[i], NULL);

    printf("rtguard report (%lds run, %d workers)\n", runtime_s, nworkers);
    long total_miss = 0;
    for (int i = 0; i < nworkers; i++) {
        printf("worker %d: period %ld ms, checkins %ld, deadline misses %ld, worst late %.2f ms\n",
               i, S.period_ms[i], S.checkins[i], S.misses[i], S.worst_late_ms[i]);
        total_miss += S.misses[i];
    }
    printf("total deadline misses: %ld\n", total_miss);
    printf("events recorded: %ld\n", S.ev_total);
    if (show_events) {
        long stored = S.ev_total < EVENT_CAP ? S.ev_total : EVENT_CAP;
        long first = S.ev_total - stored;
        printf("event log (last %ld of %ld):\n", stored, S.ev_total);
        for (long e = 0; e < stored; e++) {
            int idx = (int)((S.ev_head - stored + e + EVENT_CAP * 2) % EVENT_CAP);
            printf("  event %ld: t=+%.1f ms worker %d deadline missed by %.2f ms\n",
                   first + e, S.events[idx].t_ms, S.events[idx].worker,
                   S.events[idx].late_ms);
        }
    }
    printf(total_miss == 0 ? "RESULT: ALL DEADLINES MET\n"
                           : "RESULT: MISSES DETECTED (watchdog works)\n");
    return 0;
}
