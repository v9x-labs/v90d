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

static void *serve_pair(void *arg)
{
    line_port *p = arg;
    serve(p, p->listen_fd);
    return NULL;
}

/* Once the socket worker consumes a block it must still read replies,
 * even when the daemon has not made room for that block yet. */
static void wait_for_pump(line_port *p, unsigned rx, unsigned tx)
{
    for (int i = 0; i < 2000; i++) {
        pthread_mutex_lock(&p->lock);
        int ready = p->pump.rx_r >= rx && p->pump.tx_w == tx;
        pthread_mutex_unlock(&p->lock);
        if (ready) return;
        usleep(1000);
    }
    assert(0 && "socket worker stalled");
}

static void check_backpressure(void)
{
    int fd[2], size = 2048, queued = 0;
    line_port p = { .fxs = -1, .hook_errors = 1 };
    uint8_t packet[PUMP_READ_COMPANDED] = {0}, reply[BLOCK] = {0};
    int16_t samples[BLOCK];
    uint8_t tx[BLOCK];
    pthread_t thread;

    alarm(10);
    running = 1;
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fd) == 0);
    assert(setsockopt(fd[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size) == 0);
    while (send(fd[0], packet, sizeof packet, MSG_DONTWAIT) == sizeof packet)
        queued++;
    assert(queued && (errno == EAGAIN || errno == EWOULDBLOCK));
    assert(pipe2(p.notify, O_NONBLOCK) == 0);
    assert(pthread_mutex_init(&p.lock, NULL) == 0);
    p.listen_fd = fd[0];
    assert(pthread_create(&thread, NULL, serve_pair, &p) == 0);
    wait_for_pump(&p, 0, LATENCY);

    pthread_mutex_lock(&p.lock);
    for (int block = 1; block <= 2; block++) {
        for (int j = 0; j < BLOCK; j++) samples[j] = block;
        pump_tick(&p.pump, samples, tx, BLOCK);
    }
    pthread_mutex_unlock(&p.lock);
    assert(write(p.notify[1], "x", 1) == 1);
    wait_for_pump(&p, BLOCK, LATENCY);
    for (int i = 0; i < 3; i++)
        assert(send(fd[1], reply, BLOCK, 0) == BLOCK);
    wait_for_pump(&p, BLOCK, LATENCY + 3 * BLOCK);

    for (int i = 0; i < queued; i++)
        assert(recv(fd[1], packet, sizeof packet, 0) == sizeof packet);
    for (int block = 1; block <= 2; block++) {
        assert(recv(fd[1], packet, sizeof packet, 0) == sizeof packet);
        assert(packet[0] == 0);
        for (int j = 1; j <= BLOCK; j++) assert(packet[j] == block);
    }
    close(fd[1]);
    assert(pthread_join(thread, NULL) == 0);
    assert(p.blocks == 2);
    close(fd[0]);
    close(p.notify[0]);
    close(p.notify[1]);
    pthread_mutex_destroy(&p.lock);
    alarm(0);
}

int main(void)
{
    check_codec();
    check_backpressure();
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
