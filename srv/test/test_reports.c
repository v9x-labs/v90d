/* Exercise the daemon's queue without starting the daemon or polling the network. */
#define main daemon_main
#include "../main.c"
#undef main
#include <assert.h>

int if_mac(const char *dev, uint8_t mac[6])
{
    (void)dev;
    memset(mac, 0, 6);
    return 0;
}

static uint8_t audio[DIAGCAP_BYTES];
static void begin(int consent)
{
    live.diag_auto = consent;
    assert(!diagcap_begin(&rec, S, 0xff));
    rec.automatic = consent;
    diagcap_put(&rec, 1, 2);
    diagcap_cut(&rec, DIAGCAP_CUT_EC);
}
static void finish_call(st_end_t reason)
{
    st_call_t call = {0};
    call.end = reason;
    strcpy(call.dialed, "5551234");
    status_add_call(&S[0].status, &call);
    rec_save(0, 200);
}

int main(void)
{
    int i;
    cfg_default(&live);
    S[0].cfg = live;
    status_init(&S[0].status);
    S[0].rec = &rec;
    S[0].rec_call = S[1].rec_call = 1;
    diagcap_init(&rec, audio);
    begin(1);
    finish_call(ST_END_CALLER_HANGUP);
    assert(!saved.port && !diagsvc_pending());
    begin(0);
    live.diag_auto = 1; /* No retroactive consent. */
    finish_call(ST_END_TRAIN_FAILED);
    assert(saved.port == 1 && !diagsvc_pending());
    assert(!rec_request(1, 1, NULL, 0, 220));
    assert(!rec_request(2, 2, NULL, 0, 220));
    assert(!strcmp(rec_request(1, 2, NULL, 0, 220), DIAG_ISP));
    strcpy(live.diag_url, "https://example.org");
    assert(!strncmp(rec_request(1, 2, NULL, 0, 220), "Configure", 9));
    begin(1);
    rec_consent(0);
    rec_consent(1);
    finish_call(ST_END_AUTH_FAILED);
    assert(!diagsvc_pending());
    begin(1);
    for (i = 0; i < DIAGCAP_LOG_LINES + 1; i++)
        modem_event(0, CFG_LOG_DEBUG, "decision %d", i);
    modem_event(1, CFG_LOG_DEBUG, "other line");
    logf_(CFG_LOG_DEBUG, "unrelated credentials");
    finish_call(ST_END_RETRAIN_FAILED);
    assert(saved.automatic && diagsvc_pending());
    assert(strstr(rec_json, "\"submission_mode\":\"automatic\""));
    assert(strstr(rec_json, "\"system_log_truncated\":true"));
    assert(strstr(rec_json, "decision 10") && !strstr(rec_json, "decision 0"));
    assert(!strstr(rec_json, "5551234") && !strstr(rec_json, "other line") && !strstr(rec_json, "credentials"));
    assert(!strncmp(rec_request(1, 4, NULL, 0, 250), "Queued", 6));
    rec_consent(0);
    assert(!diagsvc_pending());
    live.diag_url[0] = 0;
    assert(!rec_request(1, 4, "https://example.org", 19, 250));
    assert(!diagsvc_pending());
    assert(!strncmp(rec_request(1, 4, DIAG_ISP, strlen(DIAG_ISP), 260), "Queued", 6));
    assert(strstr(rec_json, "\"submission_mode\":\"manual\""));
    rec_consent(0);
    assert(diagsvc_pending()); /* A separate manual request. */
    diagsvc_drop();
    begin(0);
    assert(!rec_request(1, 4, DIAG_ISP, strlen(DIAG_ISP), 270));
    finish_call(ST_END_ERROR);
    assert(!strstr(rec_json, "decision 10") && !diagsvc_pending());
    puts("reports: consent, failure filter, log isolation, cancellation and manual retry passed");
    return 0;
}
