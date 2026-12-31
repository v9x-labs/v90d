/* The text of the PPP pages and the PPP log: see ppptext.h. */
#include <stdarg.h>
#include "ppp.h"
#include "ppptext.h"

const char *const *ppp_cells;

void ppp_put(sbuf_t *b, const char *fmt, ...)
{
    static const char *const *next_cell;
    va_list ap;
    uint32_t v;
    int i;

    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt == '^') { sb_puts(b, "<tr><th>"); next_cell = ppp_cells; continue; }
        if (*fmt == '|') { sb_puts(b, *next_cell++); continue; }
        if (*fmt == '~') { sb_puts(b, "</td></tr>\n"); continue; }
        if (*fmt != '%') { sb_putc(b, *fmt); continue; }
        if (*++fmt == 's') { sb_puts(b, va_arg(ap, const char *)); continue; }
        if (*fmt == 'h') { sb_html(b, va_arg(ap, const char *), 512, 0); continue; }
        v = va_arg(ap, uint32_t);
        switch (*fmt) {
        case 'u': sb_u64(b, v); break;
        case 'x': for (i = 24; i >= 0; i -= 8) sb_hex2(b, v >> i & 255u); break;
        case 'i': sb_ip(b, v); break;
        case 'f': sb_fix1(b, (int32_t)v); break;
        case 'm': sb_u64(b, v / 1000u); sb_putc(b, '.'); sb_pad(b, v % 1000u, 3); break;
        default:
            if (*fmt == 't') v %= 86400u;
            if (*fmt == 't' || v >= 3600u) { sb_pad(b, v / 3600u, v < 360000u ? 2 : 4); sb_putc(b, ':'); }
            sb_pad(b, v / 60u % 60u, 2); sb_putc(b, ':'); sb_pad(b, v % 60u, 2);
        }
    }
    va_end(ap);
}

const char *ppp_proto_name(uint16_t proto, char buf[8])
{
    static const struct { uint16_t proto; char name[7]; } t[] = {
        { PPP_PROTO_LCP, "LCP" }, { PPP_PROTO_CCP, "CCP" }, { PPP_PROTO_IPCP, "IPCP" }, { PPP_PROTO_PAP, "PAP" },
        { PPP_PROTO_CHAP, "CHAP" }, { PPP_PROTO_SPAP, "SPAP" }, { PPP_PROTO_EAP, "EAP" }, { 0x8057, "IPv6CP" }, { PPP_PROTO_CBCP, "CBCP" },
        { PPP_PROTO_BACP, "BACP" }, { PPP_PROTO_BAP, "BAP" } };
    unsigned i;
    sbuf_t b;
    for (i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i].proto == proto) return t[i].name;
    sb_init(&b, buf, 8); sb_hex2(&b, proto >> 8); sb_hex2(&b, proto & 255u); sb_end(&b);
    return buf;
}

const char *ppp_code_name(uint16_t proto, uint8_t code)
{
    static const char *const cp[] = { "Configure-Request", "Configure-Ack", "Configure-Nak", "Configure-Reject", "Terminate-Request", "Terminate-Ack", "Code-Reject",
                                      "Protocol-Reject", "Echo-Request", "Echo-Reply", "Discard-Request", "Identification", "Time-Remaining", "Reset-Request", "Reset-Ack",
                                      "Authenticate-Request", "Authenticate-Ack", "Authenticate-Nak", "Challenge", "Response", "Success", "Failure",
                                      "Request", "Response", "Ack",
                                      "Call-Request", "Call-Response", "Callback-Request", "Callback-Response", "Link-Drop-Query-Request", "Link-Drop-Query-Response",
                                      "Call-Status-Indication", "Call-Status-Response" };
    unsigned at = 0, n = 0;     /* the names of the protocol's codes: from at, n of them */
    switch (proto) {
    case PPP_PROTO_PAP: at = 15; n = 3; break;
    case PPP_PROTO_EAP: if (code == 1) return "Request";       /* fall through */
    case PPP_PROTO_CHAP: at = 18; n = 4; break;
    case PPP_PROTO_CBCP: at = 22; n = 3; break;
    case PPP_PROTO_LCP: n = 13; break;
    case PPP_PROTO_CCP: n = code == 14 || code == 15 ? 15 : 7; break;
    case PPP_PROTO_BAP: at = 25; n = 8; break;
    case PPP_PROTO_IPCP: case PPP_PROTO_BACP: n = 7; break;
    default: break;
    }
    return code && code <= n ? cp[at + code - 1u] : NULL;
}
