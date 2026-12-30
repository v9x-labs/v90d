/* See page.h: the frame every page starts with. */
#include "page.h"

void page_top(sbuf_t *b, const char *title, const char *head, int active, const char *alone)
{
    static const struct { const char *href, *label; } tabs[] = {
        { "/", "Lines" }, { "/line", "Line Settings" }, { "/modem", "Modem Settings" }, { "/users", "Users" },
        { "/network", "Network" }, { "/system", "System" }, { "/firmware", "Firmware" },
        { "/calls", "Call Log" }, { "/dreamcast", "Consoles" }, { "/bbs", "BBS Directory" },
        { "/services", "Dialplan" }, { "/dialout", "Modem (FXO)" }, { "/radius", "RADIUS" },
        { "/syslog", "System Log" }, { "/diagnostics", "Diagnostics" }, { "/webtv", "WebTV" },
        { "/profiles", "Modem Profiles" }, { "/ppp", "Internet / PPP" }, { "/l2tp", "L2TP" },
        { "/fax", "Fax" }, { "/ppp/status", "PPP" }, { "/calling", "Calling" },
    };
    /* the sections and their pages, in the order they are shown; -1 ends a section */
    static const struct { const char *label; signed char tab[9]; } sections[] = {
        { "Status",         { 0, 7, PAGE_TAB_PPPSTATUS, PAGE_TAB_FAX, PAGE_TAB_SYSLOG, -1 } },
        { "Dialplan",       { PAGE_TAB_SERVICES, -1 } },
        { "Phone Lines",    { 1, PAGE_TAB_CALLING, PAGE_TAB_FXO, -1 } },
        { "Modem",          { 2, -1 } },
        { "Users",          { 3, -1 } },
        { "Services",       { PAGE_TAB_PROFILES, PAGE_TAB_PPP, PAGE_TAB_L2TP, PAGE_TAB_WEBTV, PAGE_TAB_BBS, PAGE_TAB_CONSOLES, PAGE_TAB_RADIUS, -1 } },
        { "Administration", { 4, 5, PAGE_TAB_DIAG, PAGE_TAB_FIRMWARE, -1 } },
    };
    int s, k, here = -1;

    sb_puts(b, page_theme == 1 ? "<!DOCTYPE html>\n<html lang=\"en\" data-theme=\"light\">"
             : page_theme == 2 ? "<!DOCTYPE html>\n<html lang=\"en\" data-theme=\"dark\">" : "<!DOCTYPE html>\n<html lang=\"en\">");
    sb_puts(b, "<head><meta charset=\"utf-8\">\n");
    sb_puts(b, head);
    sb_puts(b, "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
               "<title>" PAGE_NAME " "); sb_puts(b, title);
    sb_puts(b, "</title>\n<link rel=\"stylesheet\" href=\"/ui.css?v="); sb_puts(b, page_mark[0] ? page_mark : V90D_VERSION);
    sb_puts(b, "\">\n<script src=\"/ui.js?v="); sb_puts(b, page_mark[0] ? page_mark : V90D_VERSION);
    sb_puts(b, "\" defer></script>\n</head><body class=c>\n");
    sb_puts(b,
               "<div class=frame><header><div class=name>" PAGE_LOGO "<div><strong>" PAGE_NAME "</strong>" "<small>Dial-up Access Server &middot; v90d</small></div></div>"
               "<div class=device>Firmware Version: <b>" V90D_VERSION "</b>");
    if (!alone) {
        sb_puts(b, "<br>");
        if (page_model) { sb_puts(b, "Model: <b>"); sb_puts(b, page_model); sb_puts(b, "</b> &middot; "); }
        sb_puts(b, "<a href=\"/firmware\">Firmware</a>");
    }
    {   /* the look: the browser's, or the one the switch below chose */
        static const char *const names[3] = { "Auto", "Light", "Dark" }, *const vals[3] = { "auto", "light", "dark" };
        const char *back = alone ? "/login" : active < 0 ? "/settings" : tabs[active].href;
        int t;
        sb_puts(b, "<br>Theme: ");
        for (t = 0; t < 3; t++) {
            if (t) sb_puts(b, " &middot; ");
            if (t == page_theme) { sb_puts(b, "<b>"); sb_puts(b, names[t]); sb_puts(b, "</b>"); }
            else {
                sb_puts(b, "<a href=\"/theme?t="); sb_puts(b, vals[t]); sb_puts(b, "&amp;r="); sb_puts(b, back);
                sb_puts(b, "\">"); sb_puts(b, names[t]); sb_puts(b, "</a>");
            }
        }
    }
    sb_puts(b, "</div></header>\n<nav class=\"tb\">");
    if (alone) {
        sb_puts(b, "<b>"); sb_puts(b, alone); sb_puts(b, "</b></nav>\n<div class=single><main>\n");
        return;
    }
    for (s = 0; s < (int)(sizeof sections / sizeof sections[0]); s++) {
        int first = -1;
        for (k = 0; k < 9 && sections[s].tab[k] >= 0; k++) {
            int i = sections[s].tab[k];

            if ((i == PAGE_TAB_FXO && !page_fxo_tab) || (i == PAGE_TAB_CALLING && !page_calling_tab)) continue;
            if (first < 0) first = i;
            if (i == active) here = s;
        }
        sb_puts(b, "<a"); if (here == s) sb_puts(b, " class=\"sel\"");
        sb_puts(b, " href=\""); sb_puts(b, tabs[first].href); sb_puts(b, "\">");
        sb_puts(b, sections[s].label); sb_puts(b, "</a>");
    }
    sb_puts(b, "</nav>\n<div class=shell><aside>");
    if (page_side) page_side(b);
    if (here >= 0) {
        sb_puts(b, "<div class=submenu><div class=label>"); sb_puts(b, sections[here].label); sb_puts(b, "</div><div class=menu>");
        for (k = 0; k < 9 && sections[here].tab[k] >= 0; k++) {
            int i = sections[here].tab[k];
            const char *label = i == 2 && page_fxo_tab ? "Modem (FXS)" : tabs[i].label;

            if ((i == PAGE_TAB_FXO && !page_fxo_tab) || (i == PAGE_TAB_CALLING && !page_calling_tab)) continue;
            sb_puts(b, i == active ? "<a class=\"sel\" aria-current=page href=\"" : "<a href=\"");
            sb_puts(b, tabs[i].href); sb_puts(b, "\">"); sb_puts(b, label); sb_puts(b, "</a>");
            if (i == active) {
                if (i == 2) sb_puts(b, "<a class=nested href=#basic>Basic</a><a class=nested href=#repair>Line repair</a>"
                                      "<a class=nested href=#advanced>Advanced</a>");
                if (i == 1) sb_puts(b, "<a class=nested href=#telephone>Telephone line</a><a class=nested href=#limits>Call limits</a><a class=nested href=#serial>Serial port</a>");
                if (i == 5) sb_puts(b, "<a class=nested href=#general>General</a><a class=nested href=#maintenance>Maintenance</a>");
                if (i == PAGE_TAB_CONSOLES) sb_puts(b, "<a class=nested href=#dreamcast>Dreamcast</a><a class=nested href=#saturn>Saturn</a>");
            }
        }
        sb_puts(b, "</div></div><a class=\"rf action\" href=\""); sb_puts(b, tabs[active].href); sb_puts(b, "\">Refresh</a>");
    }
    sb_puts(b, "</aside><main>\n");
}

void page_help(sbuf_t *b, const char *help)
{
    sb_puts(b, "<div class=rail><section><h2>Help for this page</h2><div class=help>");
    sb_puts(b, help);
}

void page_rail(sbuf_t *b, const char *help)
{
    page_help(b, help);
    sb_puts(b, PAGE_HELP_END);
}
