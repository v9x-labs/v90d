/* See diagcap.h. */
#include <string.h>
#include "diagcap.h"

void diagcap_init(diagcap_t *r, uint8_t *buf)
{
    memset(r, 0, sizeof *r);
    r->buf = buf;
    r->data_at = DIAGCAP_NO_DATA;
}

int diagcap_begin(diagcap_t *r, const void *owner, uint8_t silence)
{
    if (!r->buf || r->state == DIAGCAP_RECORDING) return -1;
    r->state = DIAGCAP_RECORDING;
    r->cut = DIAGCAP_CUT_NONE;
    r->n = 0;
    r->data_at = DIAGCAP_NO_DATA;
    memset(&r->rt, 0, sizeof r->rt);
    r->seq++;
    r->owner = owner;
    r->silence = silence;
    r->automatic = 0;
    r->log_count = 0;
    r->n_dec = 0;
    r->dec_more = 0;
    memcpy(r->buf, "V90DLIN1", DIAGCAP_HDR);
    return 0;
}

/* sample i of the recording: its heard value and its sent codeword */
static void store(uint8_t *buf, uint32_t i, int16_t heard, uint8_t sent)
{
    uint8_t *blk = buf + DIAGCAP_HDR + (size_t)(i / DIAGCAP_BLOCK) * DIAGCAP_BLOCK_OCTETS;
    uint32_t j = i % DIAGCAP_BLOCK;
    uint16_t u = (uint16_t)heard;
    blk[2 * j] = (uint8_t)(u & 0xFFu);
    blk[2 * j + 1] = (uint8_t)(u >> 8);
    blk[2 * DIAGCAP_BLOCK + j] = sent;
}

void diagcap_put(diagcap_t *r, int16_t heard, uint8_t sent)
{
    if (r->state != DIAGCAP_RECORDING) return;
    store(r->buf, r->n++, heard, sent);
    if (r->n >= DIAGCAP_SAMPLES) diagcap_cut(r, DIAGCAP_CUT_CAP);
}

void diagcap_mark_data(diagcap_t *r)
{
    if (r->state == DIAGCAP_RECORDING && r->data_at == DIAGCAP_NO_DATA) r->data_at = r->n;
}

void diagcap_cut(diagcap_t *r, diagcap_cut_t why)
{
    uint32_t i, end;
    if (r->state != DIAGCAP_RECORDING) return;
    end = r->n;
    /* back to data mode: what came after it may be the caller's data */
    if (why != DIAGCAP_CUT_EC && r->data_at < r->n) r->n = r->data_at;
    /* the erased samples overwritten, and the last block kept made whole:
     * silence from the last real sample to the end of the last block used */
    if (end % DIAGCAP_BLOCK) end += DIAGCAP_BLOCK - end % DIAGCAP_BLOCK;
    for (i = r->n; i < end; i++) store(r->buf, i, 0, r->silence);
    r->state = DIAGCAP_DONE;
    r->cut = why;
}

void diagcap_drop(diagcap_t *r)
{
    r->state = DIAGCAP_EMPTY;
    r->cut = DIAGCAP_CUT_NONE;
    r->n = 0;
    r->data_at = DIAGCAP_NO_DATA;
    r->owner = NULL;
    r->n_dec = 0;
    r->dec_more = 0;
}

void diagcap_note_decision(diagcap_t *r, const v90m_decision *d)
{
    if (r->state == DIAGCAP_EMPTY) return;
    if (r->n_dec < DIAGCAP_DECISIONS) r->dec[r->n_dec++] = *d;
    else r->dec_more++;
}

void diagcap_retrain(diagcap_t *r, const v90m_t *modem, uint32_t sample, int16_t heard, uint8_t sent)
{
    if (r->state != DIAGCAP_DONE) return;
    if (!modem) {
        r->rt.active = 0;
        r->rt.resumed = 1;
        return;
    }
    if (!r->rt.active) {
        memset(&r->rt, 0, sizeof r->rt);
        r->rt.active = 1;
        r->rt.start = sample;
        r->rt.offset = (r->n + DIAGCAP_BLOCK - 1) / DIAGCAP_BLOCK * DIAGCAP_BLOCK;
        v90m_get_stats(modem, &r->rt.stats);
        v90m_get_restarts(modem, &r->rt.cause);
        r->rt.vf_result = v90m_get_vfc(modem, &r->rt.vf, sizeof r->rt.vf);
        r->rt.vs_result = v90m_get_vfc_start(modem, &r->rt.vs, sizeof r->rt.vs);
    }
    if (r->rt.n < DIAGCAP_RETRAIN_SAMPLES) {
        uint32_t pos = r->rt.offset + r->rt.n++;
        /* Pad before use, including when a shorter retrain replaces one. */
        if (!(pos % DIAGCAP_BLOCK)) {
            uint8_t *blk = r->buf + DIAGCAP_HDR + (pos / DIAGCAP_BLOCK) * DIAGCAP_BLOCK_OCTETS;
            memset(blk, 0, 2 * DIAGCAP_BLOCK);
            memset(blk + 2 * DIAGCAP_BLOCK, r->silence, DIAGCAP_BLOCK);
        }
        store(r->buf, pos, heard, sent);
    }
}

size_t diagcap_size(const diagcap_t *r)
{
    if (r->state != DIAGCAP_DONE || !r->n) return 0;
    uint32_t n = r->rt.n ? r->rt.offset + r->rt.n : r->n;
    return DIAGCAP_HDR + (size_t)((n + DIAGCAP_BLOCK - 1) / DIAGCAP_BLOCK) * DIAGCAP_BLOCK_OCTETS;
}

const char *diagcap_cut_name(diagcap_cut_t c)
{
    switch (c) {
    case DIAGCAP_CUT_EC:    return "error_control";
    case DIAGCAP_CUT_CAP:   return "cap";
    case DIAGCAP_CUT_END:   return "call_end";
    case DIAGCAP_CUT_NO_EC: return "no_error_control";
    default:                return "none";
    }
}
