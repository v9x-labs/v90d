/* Exercise the real loop without opening devices or requesting RT scheduling. */
static void running_test_stop(void);
#define main adapter_main
#define sched_setscheduler test_scheduler
#include "../ht8xxv2line.c"
#undef main

int test_scheduler(pid_t pid, int policy, const struct sched_param *param)
{
    (void)pid; (void)policy; (void)param;
    return 0;
}

static void running_test_stop(void) { running = 0; }

static void check_codec(void)
{
    codec_tables();
    for (int law = 0; law < 2; law++) {
        for (int v = -32768; v <= 32767; v++) {
            int best = 0, distance = 65536;
            for (int c = 0; c < 256; c++) {
                int d = abs(pump_lin16(law, c) - v);
                if (d < distance) { distance = d; best = c; }
            }
            assert(encode[law][(uint16_t)v] == best);
        }
    }
}

static void check_errors(unsigned reads, unsigned writes, int expected)
{
    struct pcm capture = { .failures = reads };
    struct pcm playback = { .skips = 3, .failures = writes };
    running = 1;
    for (int k = 0; k < PORTS; k++)
        pump_start(&port[k].pump, idle(0), LATENCY);
    int result = audio_loop(&capture, &playback);
    assert(result == expected);
    assert(capture.prepares == (reads < 3 ? reads : 2));
    assert(playback.prepares == (writes < 3 ? writes : 2));
}

int main(void)
{
    check_codec();
    for (int k = 0; k < PORTS; k++) {
        pthread_mutex_init(&port[k].lock, NULL);
        port[k].notify[1] = -1;
    }
    check_errors(0, 0, 0);
    check_errors(2, 2, 0);
    check_errors(3, 0, 1);
    check_errors(0, 3, 1);
    puts("ht8xxv2 adapter tests passed");
    return 0;
}
