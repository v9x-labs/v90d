/* Host-only PCM stand-in for the adapter's 10 ms loop. */
#include <assert.h>
enum { PCM_OUT, PCM_IN, PCM_FORMAT_S16_LE };
struct pcm_config {
    unsigned channels, rate, period_size, period_count, format;
    unsigned start_threshold, stop_threshold, avail_min;
};
struct pcm {
    unsigned calls, skips, failures, prepares;
};

struct pcm *pcm_open(unsigned, unsigned, unsigned, const struct pcm_config *);
int pcm_is_ready(const struct pcm *);
int pcm_close(struct pcm *);

static const char *pcm_get_error(struct pcm *p)
{
    (void)p;
    return "simulated failure";
}

static int pcm_prepare(struct pcm *p)
{
    p->prepares++;
    return 0;
}

static int transfer(struct pcm *p, unsigned frames)
{
    unsigned i = p->calls++;
    if (i >= p->skips && i - p->skips < p->failures) return -1;
    return (int)frames;
}

static int pcm_readi(struct pcm *p, void *data, unsigned frames)
{
    memset(data, 0, frames * 8 * sizeof(int16_t));
    if (p->calls >= 6) running_test_stop();
    return transfer(p, frames);
}

static int pcm_writei(struct pcm *p, const void *data, unsigned frames)
{
    const int16_t *samples = data;
    for (unsigned i = 0; i < frames; i++)
        for (unsigned slot = 2; slot < 8; slot++)
            assert(samples[8 * i + slot] == 0);
    return transfer(p, frames);
}
