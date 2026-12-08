/*
 * PulseWatch — a tiny vitals monitor that runs on QNX 8.0 and shows off the
 * things that make QNX QNX:
 *
 *   - native message passing (ChannelCreate / ConnectAttach / MsgSend /
 *     MsgReceive / MsgReply) between threads of one process,
 *   - a kernel timer delivering pulses (SIGEV_PULSE) into the same channel,
 *   - fixed-priority preemptive threads (SCHED_FIFO),
 *   - IPC round-trip latency measured with the CPU timestamp counter
 *     (ClockCycles()), not guessed.
 *
 * Three "sensor" threads (heart rate, SpO2, temperature) sample at different
 * rates and priorities and MsgSend their readings to a monitor thread. The
 * monitor keeps the latest values, answers every message, and once per
 * second — driven by a timer pulse, not a sleep loop — prints one status
 * line. Half-way through the run the heart-rate sensor simulates a
 * tachycardia episode so the alarm path fires.
 *
 * Build (QNX SDP 8.0, x86_64):
 *   qcc -Vgcc_ntox86_64 -O2 -Wall -o pulsewatch pulsewatch.c
 *
 * Run:
 *   ./pulsewatch [seconds]        (default 30)
 *
 * Copyright (c) 2026 PulseWatch contributors — MIT License (see LICENSE).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sched.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/netmgr.h>
#include <sys/utsname.h>

/* ------------------------------------------------------------------ */
/* Wire format                                                         */
/* ------------------------------------------------------------------ */

#define PW_MSG_SAMPLE   1
#define PW_PULSE_TIMER  (_PULSE_CODE_MINAVAIL + 0)

#define SENSOR_HR       0
#define SENSOR_SPO2     1
#define SENSOR_TEMP     2
#define NUM_SENSORS     3

typedef struct {
    uint16_t type;          /* PW_MSG_SAMPLE */
    uint16_t sensor;        /* SENSOR_* */
    float    value;         /* the reading itself */
    uint32_t count;         /* sender's cumulative sample count */
    double   rtt_min_us;    /* sender's MsgSend round-trip stats so far */
    double   rtt_avg_us;
    double   rtt_max_us;
} pw_msg_t;

typedef struct {
    int32_t  alarm;         /* monitor's current alarm state for the sender */
} pw_reply_t;

typedef union {
    pw_msg_t        msg;
    struct _pulse   pulse;
} pw_recv_t;

/* ------------------------------------------------------------------ */
/* Shared state                                                        */
/* ------------------------------------------------------------------ */

static int          g_chid;                 /* monitor's channel */
static int          g_duration = 30;        /* run length, seconds */
static struct timespec g_start;             /* CLOCK_MONOTONIC at start */
static uint64_t     g_cycles_per_sec;       /* TSC frequency */

static double elapsed_sec(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)(now.tv_sec - g_start.tv_sec)
         + (double)(now.tv_nsec - g_start.tv_nsec) / 1e9;
}

static double cycles_to_us(uint64_t cycles)
{
    return (double)cycles * 1e6 / (double)g_cycles_per_sec;
}

void pw_note_stats(int id, const void *stats);  /* defined below */

/* ------------------------------------------------------------------ */
/* Sensor threads (clients)                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int         id;
    const char *name;
    int         period_ms;
    double      baseline;   /* value it hovers around */
    double      lo, hi;     /* hard clamp */
    double      noise;      /* per-sample random step size */
    uint32_t    rng;        /* per-thread RNG state */
} sensor_cfg_t;

static float frand(sensor_cfg_t *s)         /* [0,1) */
{
    s->rng = s->rng * 1664525u + 1013904223u;
    return (float)(s->rng >> 8) / 16777216.0f;
}

static void *sensor_thread(void *arg)
{
    sensor_cfg_t *cfg = (sensor_cfg_t *)arg;
    int coid = ConnectAttach(ND_LOCAL_NODE, 0, g_chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        fprintf(stderr, "PulseWatch: %s ConnectAttach failed: %s\n",
                cfg->name, strerror(errno));
        return NULL;
    }

    double   value = cfg->baseline;
    uint32_t count = 0;
    double   rtt_sum = 0.0, rtt_min = 1e18, rtt_max = 0.0;

    for (;;) {
        /* ---- generate one reading ---------------------------------- */
        double target = cfg->baseline;
        double pull = 0.10;         /* how fast value chases the target */
        if (cfg->id == SENSOR_HR) {
            /* Scripted tachycardia episode in the second half of the run,
             * so the monitor's alarm path is exercised on every demo.
             * The pull is stronger during the episode so HR actually
             * crosses the 110 bpm alarm threshold before it ends. */
            double t = elapsed_sec();
            if (t > g_duration * 0.5 && t < g_duration * 0.5 + 4.0) {
                target = 132.0;
                pull = 0.22;
            }
        }
        value += (target - value) * pull
               + (frand(cfg) - 0.5) * 2.0 * cfg->noise;
        if (value < cfg->lo) value = cfg->lo;
        if (value > cfg->hi) value = cfg->hi;

        /* ---- send it to the monitor, timing the round trip --------- */
        pw_msg_t   msg;
        pw_reply_t reply;
        memset(&msg, 0, sizeof msg);
        msg.type   = PW_MSG_SAMPLE;
        msg.sensor = (uint16_t)cfg->id;
        msg.value  = (float)value;

        uint64_t t0 = ClockCycles();
        int rc = MsgSend(coid, &msg, sizeof msg, &reply, sizeof reply);
        uint64_t t1 = ClockCycles();
        if (rc == -1) {
            fprintf(stderr, "PulseWatch: %s MsgSend failed: %s\n",
                    cfg->name, strerror(errno));
            delay(cfg->period_ms);
            continue;
        }

        double rtt = cycles_to_us(t1 - t0);
        count++;
        rtt_sum += rtt;
        if (rtt < rtt_min) rtt_min = rtt;
        if (rtt > rtt_max) rtt_max = rtt;

        /* Publish our cumulative stats for the monitor's 1 Hz display.
         * They travel in a plain per-sensor slot (see pw_note_stats):
         * one writer per slot, display-only reads. */
        pw_msg_t stats;
        memset(&stats, 0, sizeof stats);
        stats.count      = count;
        stats.rtt_min_us = rtt_min;
        stats.rtt_avg_us = rtt_sum / count;
        stats.rtt_max_us = rtt_max;
        pw_note_stats(cfg->id, &stats);

        delay(cfg->period_ms);
    }
    return NULL;
}

/* The monitor reads per-sensor stats from these slots. A plain array is
 * safe enough here: each slot has exactly one writer thread, values are
 * only ever read for display, and a torn read would show up as one odd
 * status line, never a crash. (In production code you would MsgSend the
 * stats — which is exactly what the header of the *next* sample could do;
 * for a teaching demo the slot keeps the message path minimal.) */
static pw_msg_t g_stats[NUM_SENSORS];
static volatile int g_stats_valid[NUM_SENSORS];

void pw_note_stats(int id, const void *stats)
{
    g_stats[id] = *(const pw_msg_t *)stats;
    g_stats_valid[id] = 1;
}

/* ------------------------------------------------------------------ */
/* Monitor thread (server) — runs on the main thread                   */
/* ------------------------------------------------------------------ */

static double   g_latest[NUM_SENSORS];
static int      g_have[NUM_SENSORS];
static uint64_t g_msg_total;
static int      g_alarm_ticks;
static double   g_hr_hist[16];
static int      g_hr_hist_len;

static int hr_alarm(double hr)
{
    return hr > 110.0 || hr < 45.0;
}

static void print_status(int tick)
{
    static const char spark[] = " .:-=+*#%@";
    char trace[17];
    int i;
    for (i = 0; i < g_hr_hist_len && i < 16; i++) {
        int idx = (int)((g_hr_hist[i] - 50.0) / 9.0);
        if (idx < 0) idx = 0;
        if (idx > 9) idx = 9;
        trace[i] = spark[idx];
    }
    trace[i] = '\0';

    int alarm = g_have[SENSOR_HR] && hr_alarm(g_latest[SENSOR_HR]);
    if (alarm) g_alarm_ticks++;

    printf("[t=%3ds] HR %3.0f bpm | SpO2 %3.0f %% | Temp %4.1f C | "
           "msgs %4" PRIu64 " | IPC RTT avg %6.1f us max %6.1f us | "
           "%s | trace %s\n",
           tick,
           g_have[SENSOR_HR]   ? g_latest[SENSOR_HR]   : 0.0,
           g_have[SENSOR_SPO2] ? g_latest[SENSOR_SPO2] : 0.0,
           g_have[SENSOR_TEMP] ? g_latest[SENSOR_TEMP] : 0.0,
           g_msg_total,
           g_stats_valid[SENSOR_HR] ? g_stats[SENSOR_HR].rtt_avg_us : 0.0,
           g_stats_valid[SENSOR_HR] ? g_stats[SENSOR_HR].rtt_max_us : 0.0,
           alarm ? "*** ALARM: HR out of range ***" : "status OK",
           trace);
    fflush(stdout);
}

static void print_summary(int ticks)
{
    printf("\n==== PulseWatch summary ====\n");
    printf("Uptime:            %d s (%d display ticks)\n", ticks, ticks);
    printf("Messages handled:  %" PRIu64 " total", g_msg_total);
    if (g_stats_valid[SENSOR_HR])
        printf(" (HR %" PRIu32, g_stats[SENSOR_HR].count);
    if (g_stats_valid[SENSOR_SPO2])
        printf(", SpO2 %" PRIu32, g_stats[SENSOR_SPO2].count);
    if (g_stats_valid[SENSOR_TEMP])
        printf(", Temp %" PRIu32, g_stats[SENSOR_TEMP].count);
    printf(")\n");
    if (g_stats_valid[SENSOR_HR])
        printf("IPC round-trip (HR sensor): min %.1f us  avg %.1f us  "
               "max %.1f us over %" PRIu32 " MsgSend calls\n",
               g_stats[SENSOR_HR].rtt_min_us,
               g_stats[SENSOR_HR].rtt_avg_us,
               g_stats[SENSOR_HR].rtt_max_us,
               g_stats[SENSOR_HR].count);
    printf("Alarm ticks:       %d\n", g_alarm_ticks);
    printf("Threads (SCHED_FIFO): monitor prio 15, HR prio 14, "
           "SpO2 prio 11, Temp prio 9\n");
    printf("PulseWatch done.\n");
    fflush(stdout);
}

static void spawn(void *(*fn)(void *), void *arg, int prio, const char *name)
{
    pthread_attr_t attr;
    struct sched_param sp;
    pthread_t th;
    int rc;

    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    pthread_attr_setschedparam(&attr, &sp);
    rc = pthread_create(&th, &attr, fn, arg);
    if (rc != 0) {
        fprintf(stderr, "PulseWatch: pthread_create(%s): %s\n",
                name, strerror(rc));
        exit(1);
    }
    pthread_attr_destroy(&attr);
}

int main(int argc, char *argv[])
{
    if (argc > 1) {
        g_duration = atoi(argv[1]);
        if (g_duration < 5)    g_duration = 5;
        if (g_duration > 600)  g_duration = 600;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    struct utsname uts;
    uname(&uts);
    g_cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    printf("PulseWatch 1.0 — QNX native IPC vitals monitor\n");
    printf("System: %s %s %s, %d CPU(s), timestamp counter %.1f MHz\n",
           uts.sysname, uts.release, uts.machine,
           (int)_syspage_ptr->num_cpu,
           (double)g_cycles_per_sec / 1e6);
    printf("Threads (SCHED_FIFO): monitor=15 HR=14 SpO2=11 Temp=9; "
           "running %d s, one status line per second.\n\n", g_duration);

    /* The monitor runs at the highest priority so replies are prompt. */
    struct sched_param msp;
    memset(&msp, 0, sizeof msp);
    msp.sched_priority = 15;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &msp);

    g_chid = ChannelCreate(0);
    if (g_chid == -1) {
        fprintf(stderr, "PulseWatch: ChannelCreate: %s\n", strerror(errno));
        return 1;
    }
    int coid = ConnectAttach(ND_LOCAL_NODE, 0, g_chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        fprintf(stderr, "PulseWatch: ConnectAttach: %s\n", strerror(errno));
        return 1;
    }

    clock_gettime(CLOCK_MONOTONIC, &g_start);

    static sensor_cfg_t cfgs[NUM_SENSORS] = {
        /* id, name, period_ms, base,  lo,   hi,   noise, rng seed */
        { SENSOR_HR,   "HR",   250, 72.0, 38.0, 180.0, 1.2,  12345u },
        { SENSOR_SPO2, "SpO2", 1000, 98.0, 94.0, 100.0, 0.4, 67890u },
        { SENSOR_TEMP, "Temp", 2000, 36.8, 36.2,  37.4, 0.05, 24680u },
    };
    spawn(sensor_thread, &cfgs[SENSOR_HR],   14, "HR");
    spawn(sensor_thread, &cfgs[SENSOR_SPO2], 11, "SpO2");
    spawn(sensor_thread, &cfgs[SENSOR_TEMP],  9, "Temp");

    /* 1 Hz timer pulse into our own channel — this drives the display. */
    struct sigevent ev;
    timer_t timerid;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PW_PULSE_TIMER, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &timerid) == -1) {
        fprintf(stderr, "PulseWatch: timer_create: %s\n", strerror(errno));
        return 1;
    }
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec    = 1;
    it.it_interval.tv_sec = 1;
    timer_settime(timerid, 0, &it, NULL);

    int ticks = 0;
    for (;;) {
        pw_recv_t rbuf;
        int rcvid = MsgReceive(g_chid, &rbuf, sizeof rbuf, NULL);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            fprintf(stderr, "PulseWatch: MsgReceive: %s\n", strerror(errno));
            return 1;
        }
        if (rcvid == 0) {                       /* a pulse, not a message */
            if (rbuf.pulse.code == PW_PULSE_TIMER) {
                ticks++;
                print_status(ticks);
                if (ticks >= g_duration) {
                    print_summary(ticks);
                    /* Demo-grade shutdown: all threads live in this
                     * process; exiting ends them together. */
                    exit(0);
                }
            }
            continue;
        }
        /* a real message from a sensor */
        if (rbuf.msg.type == PW_MSG_SAMPLE &&
            rbuf.msg.sensor < NUM_SENSORS) {
            int s = rbuf.msg.sensor;
            g_latest[s] = rbuf.msg.value;
            g_have[s] = 1;
            g_msg_total++;
            if (s == SENSOR_HR) {
                if (g_hr_hist_len < 16) {
                    g_hr_hist[g_hr_hist_len++] = rbuf.msg.value;
                } else {
                    memmove(&g_hr_hist[0], &g_hr_hist[1],
                            sizeof(double) * 15);
                    g_hr_hist[15] = rbuf.msg.value;
                }
            }
            pw_reply_t reply;
            reply.alarm = (g_have[SENSOR_HR] &&
                           hr_alarm(g_latest[SENSOR_HR])) ? 1 : 0;
            MsgReply(rcvid, EOK, &reply, sizeof reply);
        } else {
            MsgReply(rcvid, ENOSYS, NULL, 0);
        }
    }
    return 0;
}
