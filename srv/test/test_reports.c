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

int dialsvc_in_use(void) { return 0; }
static int available;
int update_available(char *ver, size_t cap)
{
    snprintf(ver, cap, "1.2.3");
    return available;
}

static time_t no_clock(void) { return 0; }
static uint8_t audio[DIAGCAP_BYTES];
static void begin(int consent)
{
    live.diag_auto = consent;
    assert(!diagcap_begin(&rec, S, 0xff));
    rec.automatic = consent;
    diagcap_put(&rec, 1, 2);
    diagcap_cut(&rec, DIAGCAP_CUT_EC);
}
static void finish_retrains(st_end_t reason, unsigned retrains, int reached)
{
    st_call_t call = {0};
    call.end = reason;
    call.neg.valid = 1;
    call.neg.data_reached = reached;
    call.neg.retrains = retrains;
    strcpy(call.dialed, "5551234");
    status_add_call(&S[0].status, &call);
    rec_save(0, 200);
}

static void finish_call(st_end_t reason)
{
    finish_retrains(reason, 0, 0);
}

/* Stand in for the TLS program. No socket or real credential involved. */
static int check_request(int argc, char **argv)
{
    char b[65536] = {0}, *body, *cl, *cursor;
    const char *fields[] = {"serial", "fw", "call", "ended", "diag", "cap"};
    size_t i, len = fread(b, 1, sizeof b - 1, stdin);
    assert(argc == 3 && !strcmp(argv[1], "netstalgia.online") && !strcmp(argv[2], "443"));
    assert(strstr(b, "POST /debug/full-call HTTP/1.1\r\n") == b);
    assert(strstr(b, "\r\nX-Capture-Token: synthetic-full\r\n"));
    assert(strstr(b, "\r\nX-Full-Call-Consent: 1\r\n"));
    body = strstr(b, "\r\n\r\n"); cl = strstr(b, "Content-Length: ");
    assert(body && cl && strtoul(cl + 16, NULL, 10) == len - (size_t)(body + 4 - b));
    cursor = body;
    for (i = 0; i < 6; ++i) {
        char part[48];
        snprintf(part, sizeof part, "name=\"%s\"", fields[i]);
        cursor = strstr(cursor, part);
        assert(cursor);
    }
    assert(strstr(cursor, "filename=\"full-call.cap\"") && strstr(cursor, "\r\n\r\nV90DLIN1"));
    assert(len > 4 && !memcmp(b + len - 4, "--\r\n", 4));
    puts(getenv("REPORT_503") ? "HTTP/1.1 503 Disabled\r\n\r\n" :
         "HTTP/1.1 201 Created\r\n\r\n{\"stored\":\"test.cap\"}");
    return 0;
}

static void test_phone_light(void)
{
    static srv_t port;
    static faxcall_t fax;
    unsigned phase = 0;
    assert(!phone_light(&port, 0, &phase));
    port.tel.state = TEL_DIALTONE;
    for (int i = 0; i < 150; i++) {
        if (i == 30) port.tel.state = TEL_DIALING;
        if (i == 55) port.tel.state = TEL_CONNECTING;
        if (i == 80) { port.tel.state = TEL_ANSWERED; port.in_call = 1; }
        if (i == 120) port.dce.line.now.state = DCE_NEGOTIATING;
        assert(phone_light(&port, 1, &phase) == (i % 50 < 25));
        assert(port.status.lamp == ST_LAMP_BLINK);
    }
    port.dce.line.now.state = DCE_ONLINE;
    for (int i = 0; i < 100; i++) assert(phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_ON);
    port.dce.line.now.retraining = 1;
    for (int i = 0; i < 40; i++) assert(phone_light(&port, 1, &phase) == (i < 25) && port.status.lamp == ST_LAMP_BLINK);
    port.dce.line.now.retraining = 0;
    assert(phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_ON);
    port.dce.line.now.state = DCE_CLOSING;
    assert(!phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_OFF);
    port.tel.state = TEL_BUSY;
    assert(!phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_OFF);
    port.tel.state = TEL_DIALING;
    assert(phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_BLINK);
    assert(!phone_light(&port, 0, &phase) && !phase && port.status.lamp == ST_LAMP_OFF);
    /* a fax call: blinking until the modems agree on a rate, then steady */
    port.tel.state = TEL_ANSWERED; port.in_call = 0; port.fax_call = 1; port.fax = &fax;
    for (int i = 0; i < 50; i++) assert(phone_light(&port, 1, &phase) == (i < 25) && port.status.lamp == ST_LAMP_BLINK);
    fax.st.bitrate = 9600;
    for (int i = 0; i < 50; i++) assert(phone_light(&port, 1, &phase) && port.status.lamp == ST_LAMP_ON);
    puts("phone light: dialing, training, fax, error control, data, retrain and hangup passed");
}

static void test_flash(void)
{
    char dir[] = "/tmp/v90d-flash-XXXXXX", pic[96], note[96];
    struct timespec nap = {0, 10000000};
    int i, fd, was;
    fax_t *fax;
    v90mfax_page page_of;
    const char *why;
    assert(mkdtemp(dir));
    spec_dir = dir;
    snprintf(pic, sizeof pic, "%s/1-7.bin", dir);
    snprintf(note, sizeof note, "%s/restart", dir);
    assert(!setenv("V90NV_RESTART_NOTE", note, 1));
    assert(!setenv("V90NV_STATE", "/dev/null", 1));
    fw_tool = "/bin/false"; /* simulate a rejected upload */
    fw_update_cmd = "false";
    n_ports = 2;
    cfg_default(&live);
    S[0].cfg = S[1].cfg = live;
    diagcap_init(&rec, NULL); /* discard the static test fixture */
    rec_apply();
    assert(rec.buf && !rec.full_limit);
    assert(!strcmp(rec_ports, "line 1 and line 2"));
    S[0].rec_call = 1;
    begin(1);
    finish_call(ST_END_TRAIN_FAILED);
    assert(saved.port && diagsvc_pending());
    fd = open(pic, O_CREAT | O_RDWR, 0600);
    assert(fd >= 0);
    assert(fw_install(NULL)); /* no release offered */
    assert(fw_take(NULL, HTTPD_FW_UPLOAD, fd, "", 0, 0, "application/octet-stream"));
    S[1].tel.state = TEL_ANSWERED;
    assert(fw_take(NULL, HTTPD_FW_UPLOAD, fd, "", 0, 50, "application/octet-stream"));
    assert(rec.buf && saved.port && diagsvc_pending() && !access(pic, F_OK));
    S[1].tel.state = TEL_ONHOOK;
    /* a fax that nobody has downloaded holds it up, one that was does not */
    strcpy(live.fax_number, "329");
    faxsvc_apply(&live, mem_available);
    assert(S[0].fax && S[1].fax);
    fax = fax_begin(S[0].fax->store, 1, 1);
    memset(&page_of, 0, sizeof page_of);
    page_of.width = 1728; page_of.xres = 8031; page_of.yres = 3850;
    assert(!fax_page_begin(S[0].fax->store, fax, &page_of) && !fax_write(S[0].fax->store, fax, (const uint8_t *)"page", 4));
    fax_page_end(S[0].fax->store, fax, 1, 1, 0);
    fax_end(S[0].fax->store, fax, 1, V90MFAX_DONE);
    why = fw_take(NULL, HTTPD_FW_UPLOAD, fd, "", 0, 50, "application/octet-stream");
    assert(why && strstr(why, "faxes") && S[0].fax && rec.buf);
    was = available; available = 1;
    why = fw_install(NULL);
    assert(why && strstr(why, "faxes") && S[0].fax && rec.buf);
    available = was;
    assert(!faxsvc_http.act(NULL, fax->id, HTTPD_FAX_DONE));
    assert(!fw_take(NULL, HTTPD_FW_UPLOAD, fd, "", 0, 50, "application/octet-stream"));
    close(fd);
    assert(!diagsvc_pending() && !saved.port && !rec_json[0] && !rec_ports[0]);
    assert(!S[0].rec && !S[1].rec && !rec.buf && access(pic, F_OK) < 0);
    assert(!S[0].fax && !S[1].fax);
    live.fax_number[0] = 0;
    rec_apply();
    assert(!rec.buf);
    for (i = 0; i < 200 && fw_busy(); i++) nanosleep(&nap, NULL);
    assert(!fw_busy());
    rec_apply();
    assert(rec.buf && S[0].rec == &rec && S[1].rec == &rec && !diagsvc_pending());
    live.diag_auto = 0;
    live.diag_full = 1;
    strcpy(live.admin_password, "test");
    rec_apply();
    assert(rec.buf && rec.full_limit);
    assert(!strncmp(rec_ports, "line 1 and line 2, max ", 23));
    /* the status text follows the settings, and is not rebuilt when they stay */
    S[1].cfg.opts &= ~CFG_OPT(CFG_OPT_STARTUP_REC);
    rec_apply();
    assert(rec.buf && !strncmp(rec_ports, "line 1, max ", 12));
    S[1].cfg.opts |= CFG_OPT(CFG_OPT_STARTUP_REC);
    rec_apply();
    assert(!strncmp(rec_ports, "line 1 and line 2, max ", 23));
    rec_ports[5] = '#';                      /* a rebuild would undo this */
    rec_apply();
    assert(rec_ports[5] == '#');
    rec_ports[5] = ' ';
    uint8_t *mapping = rec.buf;
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    uint8_t *last = mapping + ((DIAGCAP_HDR + 3u * rec.full_limit - 1) / page) * page;
    unsigned char resident;
    assert(!mincore(mapping, 1, &resident));
    S[0].rec_call = 1;
    assert(!diagcap_begin(&rec, S, 0xff));
    /* Dirty every page, including the last block, before installation. */
    while (rec.state == DIAGCAP_RECORDING) diagcap_put(&rec, 123, 45);
    assert(rec.cut == DIAGCAP_CUT_CAP && rec.n == rec.full_limit);
    finish_call(ST_END_CALLER_HANGUP);
    assert(saved.port);
    available = 1;
    assert(!fw_install(NULL));
    assert(!rec.buf && !rec.full_limit && !saved.port && !rec_json[0]);
    assert(mincore(mapping, 1, &resident) < 0 && errno == ENOMEM);
    assert(mincore(last, 1, &resident) < 0 && errno == ENOMEM);
    rec_apply();
    assert(!rec.buf);
    for (i = 0; i < 200 && fw_busy(); i++) nanosleep(&nap, NULL);
    assert(!fw_busy());
    rec_apply();
    assert(rec.buf && rec.full_limit && live.diag_full && rec.state == DIAGCAP_EMPTY);
    /* the flash tool's arguments, environment and descriptors: the
     * request's on 0 and 1, what came early on 3, nothing else of ours */
    {
        char tool[96], out[96], got[256];
        const char *tool_was = fw_tool;
        FILE *f;
        ssize_t n;
        int o;
        snprintf(tool, sizeof tool, "%s/tool", dir);
        snprintf(out, sizeof out, "%s/out", dir);
        f = fopen(tool, "w");
        assert(f);
        fputs("#!/bin/sh\necho \"$1 $2 $3 $V90NV_EARLY_FD $(env | grep -c '^V90NV_EARLY_FD=')\"\n"
              "cat <&3\n( : >&9 ) 2>/dev/null && echo leak\nexit 0\n", f);
        assert(!fclose(f) && !chmod(tool, 0700));
        o = open(out, O_CREAT | O_RDWR | O_TRUNC, 0600);
        assert(o >= 0 && dup2(o, 9) == 9);          /* without close-on-exec */
        assert(!setenv("V90NV_EARLY_FD", "7", 1));  /* the tool's own wins */
        fw_tool = tool;
        assert(!fw_take(NULL, HTTPD_FW_STOCK, o, "early", 5, 50, NULL));
        for (i = 0; i < 200 && fw_busy(); i++) nanosleep(&nap, NULL);
        assert(!fw_busy());
        assert(lseek(o, 0, SEEK_SET) == 0);
        n = read(o, got, sizeof got - 1);
        assert(n > 0);
        got[n] = 0;
        assert(!strcmp(got, "serve-stock 50  3 1\nearly"));
        close(o); close(9);
        assert(!unlink(out) && !unlink(tool) && !unsetenv("V90NV_EARLY_FD"));
        fw_tool = tool_was;
    }
    fw_update_cmd = "touch \"$V90NV_RESTART_NOTE\" && true";
    assert(!fw_install(NULL));
    for (i = 0; i < 200 && fw_job.pid; i++) { nanosleep(&nap, NULL); (void)fw_busy(); }
    rec_apply();
    assert(!fw_job.pid && fw_restarting && !rec.buf);
    assert(!unlink(note) && !rmdir(dir));
    puts("flash: idle guard, recording disposal, failed update recovery and restart passed");
}

int main(int argc, char **argv)
{
    int i;
    if (!strcmp(argv[0], DIAGSVC_CAPUP_NAME)) return check_request(argc, argv);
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
    begin(1);
    finish_retrains(ST_END_PPP_CLOSED, 2, 0);
    assert(!saved.port && !diagsvc_pending());
    begin(1);
    finish_retrains(ST_END_LOCAL, 3, 1);
    assert(!saved.port && !diagsvc_pending());
    begin(1);
    finish_retrains(ST_END_PPP_CLOSED, 1, 1);
    assert(!saved.port && !diagsvc_pending());
    begin(1);
    finish_retrains(ST_END_PPP_CLOSED, 5, 1);
    assert(saved.port == 1 && !saved.automatic && !diagsvc_pending());
    assert(!strcmp(rec_request(1, saved.number, NULL, 0, 220), DIAG_ISP));
    assert(!strncmp(rec_request(1, saved.number, DIAG_ISP, strlen(DIAG_ISP), 260), "Queued", 6));
    assert(strstr(rec_json, "\"submission_mode\":\"manual\""));
    diagsvc_drop();
    begin(0);
    finish_retrains(ST_END_CALLER_HANGUP, 2, 1);
    assert(saved.port == 1 && !saved.automatic && !diagsvc_pending());
    assert(strstr(rec_json, "\"retrains\":2") && !strstr(rec_json, "5551234"));
    assert(!rec_request(1, saved.number, "https://example.org", 19, 260));
    assert(!diagsvc_pending());
    S[0].cfg.opts &= ~CFG_OPT(CFG_OPT_STARTUP_REC);
    assert(!rec_request(1, saved.number, DIAG_ISP, strlen(DIAG_ISP), 270));
    assert(!diagsvc_pending());
    assert(!diagcap_budget(8192) && !diagcap_budget(8200));
    assert(diagcap_budget(12288) <= 4096u * 1024);
    assert(diagcap_budget(32768) <= 16384u * 1024);
    assert(diagcap_budget(999999) <= DIAGCAP_FULL_MAX);
    assert((diagcap_budget(999999) - DIAGCAP_HDR) % 24000 == 0);
    assert(!diagcap_budget_fax(8192, 4000, 0) && !diagcap_budget_fax(12000, 0, 6000) && !diagcap_budget_fax(12000, 4000, 8000));
    assert(diagcap_budget_fax(17000, 3000, 7000) == DIAGCAP_HDR + 24000u * 127);        /* whole seconds in 3000 KiB, with the header */
    assert(diagcap_budget_fax(11192, 8808, 5000) == DIAGCAP_HDR + 24000u * 127);        /* 5000 KiB would leave less than 8 MiB */
    assert(diagcap_budget_fax(999999, 0, 0) <= DIAGCAP_FULL_MAX);
    live.diag_full = 1;
    strcpy(live.admin_password, "pw");
    S[0].cfg = live;
    rec.full_limit = DIAGCAP_BLOCK;
    assert(!diagcap_begin(&rec, S, 0xff));
    diagcap_mark_data(&rec);
    for (i = 0; i < 2 * (int)DIAGCAP_BLOCK; i++) diagcap_put(&rec, 42, 2);
    assert(rec.n == DIAGCAP_BLOCK && rec.cut == DIAGCAP_CUT_CAP);
    rec.automatic = live.diag_auto = 1; /* Even a stale opt-in cannot send full audio. */
    finish_call(ST_END_TRAIN_FAILED);
    assert(!saved.automatic && !diagsvc_pending());
    assert(strstr(rec_json, "\"submission_mode\":\"manual\""));
    assert(strstr(rec_json, "\"full_call\":true") && strstr(rec_json, "\"truncated\":true"));
    {
        size_t len;
        int truncated;
        uint32_t n = saved.number;
        assert(full_audio(1, n, &len, &truncated) == audio && truncated && len == DIAGCAP_HDR + 3 * DIAGCAP_BLOCK);
        assert(!full_audio(2, n, &len, &truncated) && !full_audio(1, n-1, &len, &truncated));
        assert(!rec_request(1, n, DIAG_ISP, strlen(DIAG_ISP), 260));
        assert(!strcmp(rec_request(1, n, NULL, 0, 260), DIAGSVC_FULL_URL));
        assert(!strncmp(rec_request(1, n, DIAGSVC_FULL_URL, strlen(DIAGSVC_FULL_URL), 260), "Queued", 6));
        diagsvc_set_clock(no_clock);
        diagsvc_poll(260 + DIAGSVC_FIRST_MS, 1, rec.seq);
        assert(!diagsvc_pending() && !diagsvc_delivered());
        assert(!diagcap_begin(&rec, S, 0xff));
        assert(!full_audio(1, n, &len, &truncated));
        diagcap_put(&rec, 1, 2);
        diagcap_cut(&rec, DIAGCAP_CUT_END);
        finish_call(ST_END_CALLER_HANGUP);
        assert(full_audio(1, saved.number, &len, &truncated) == audio && !truncated);
        diagsvc_set_clock(NULL);
        for (i = 0; i < 2; i++) {
            int j;
            if (!i) setenv("REPORT_503", "1", 1);
            else unsetenv("REPORT_503");
            assert(!strncmp(rec_request(1, saved.number, DIAGSVC_FULL_URL, strlen(DIAGSVC_FULL_URL), 260), "Queued", 6));
            for (j = 0; j < 1000 && diagsvc_pending(); j++) {
                struct timespec nap = {0, 2000000};
                diagsvc_poll(260 + DIAGSVC_FIRST_MS + j, 1, rec.seq);
                nanosleep(&nap, NULL);
            }
            assert(!diagsvc_pending() && !!diagsvc_delivered() == i);
            if (!i) assert(strstr(diagsvc_result(), "503"));
        }
        live.diag_full = 0;
        assert(!full_audio(1, saved.number, &len, &truncated));
    }
    test_phone_light();
    test_flash();
    puts("reports: consent, failure filter, log isolation, cancellation and manual retry passed");
    return 0;
}
