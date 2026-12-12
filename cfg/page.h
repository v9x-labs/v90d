/* v90d/cfg - what the pages share: the style sheet, the frame around the
 * content (banner with the name, the menu of sections with their pages, the
 * footer) and the one script, /ui.js (PAGE_JS). The web interface is called
 * V.9x-OS. Nothing is fetched from elsewhere: the server's
 * Content-Security-Policy allows inline style and the box's own script, no
 * inline script; every page works without the script too. Written for this
 * project; light and dark follow the browser. */
#ifndef V90D_CFG_PAGE_H
#define V90D_CFG_PAGE_H
#include "sbuf.h"

#define PAGE_NAME "V.9x-OS"

/* the firmware's version: one place, fw/VERSION, handed in by the Makefiles
 * that build what goes into an image */
#ifndef V90D_VERSION
#define V90D_VERSION "dev"
#endif

/* the address the image always answers on besides its LAN address, so that
 * a wrong Ethernet setting cannot lock anybody out (fw/rcS sets it up) */
#define PAGE_RESCUE_IP "169.254.90.1"

/* the mark in the header: a box with three lamps and two antennas */
#define PAGE_LOGO \
    "<svg width=\"40\" height=\"40\" viewBox=\"0 0 40 40\" aria-hidden=\"true\">" \
    "<rect x=\"3\" y=\"14\" width=\"34\" height=\"14\" rx=\"2\" fill=\"#0b3a52\"/>" \
    "<circle cx=\"10\" cy=\"21\" r=\"2\" fill=\"#5ee07a\"/><circle cx=\"16\" cy=\"21\" r=\"2\" fill=\"#5ee07a\"/>" \
    "<circle cx=\"22\" cy=\"21\" r=\"2\" fill=\"#f2b33d\"/>" \
    "<path d=\"M12 14 L9 5 M28 14 L31 5\" stroke=\"#3d7590\" stroke-width=\"2.5\" stroke-linecap=\"round\"/></svg>"

#define PAGE_STYLE \
    "*{box-sizing:border-box}" \
    "body{margin:0;font:13px/1.45 Arial,\"Liberation Sans\",sans-serif;color:#192a36;background:#e7ecf1;--blue:#154e69;--navy:#0b374e;--edge:#c0ced8;--pale:#eef3f7;--link:#065d8b;--gold:#ffb43a}" \
    "a,button{color:var(--link);cursor:pointer;text-decoration:underline}" \
    "button,input,select{font:inherit}" \
    "button{padding:0;border:0;background:none}" \
    "button:hover,a:hover{color:#b04e00}" \
    "button:focus-visible,a:focus-visible{outline:2px solid orange}" \
    "input,select{accent-color:#0067a1;border:1px solid #8297a7;padding:5px;background:white;max-width:100%;color:#112432}" \
    "input[type=text]{width:170px}" \
    "input[type=checkbox]{vertical-align:middle;margin:0 6px 2px 0}" \
    ".frame{max-width:1152px;margin:auto;border:1px solid var(--edge);background:white}" \
    "header,.spread,.head,.bottom,.actions,footer{display:flex;align-items:center;justify-content:space-between;gap:10px}" \
    "header{padding:12px 19px;background:#fff}" \
    "header strong{font-size:23px;letter-spacing:-.5px;line-height:1.2}" \
    "header small{font-size:11px;color:#465766;display:block}" \
    "header .device{text-align:right;font-size:11.5px}" \
    ".name{display:flex;gap:12px;align-items:center}" \
    ".name svg{width:42px;height:42px}" \
    ".online{color:#176235;font-weight:bold}" \
    "nav{display:flex;background:var(--blue);border-bottom:3px solid var(--navy)}" \
    "nav a{color:white;border-right:1px solid #ffffff35;padding:14px 20px;font-size:12px;text-transform:uppercase;text-decoration:none;font-weight:bold;letter-spacing:.35px}" \
    "nav a:hover,aside a:hover{color:white;background:#206583}" \
    "nav .sel,nav .sel:hover{background:white;color:#172d3c;box-shadow:inset 0 3px var(--gold)}" \
    ".shell{display:grid;grid-template-columns:215px minmax(0,1fr)}" \
    "aside{background:var(--navy);color:white;padding:14px 0;min-height:610px}" \
    ".lampbox,.meter{margin:0 12px 16px;padding:10px;background:#104760;border:1px solid #286382}" \
    ".label{font-size:10.5px;letter-spacing:1.1px;text-transform:uppercase;color:#a6c7d7;font-weight:bold;padding:0 14px 7px}" \
    ".lampbox .label{padding:0 0 8px}" \
    ".lights{background:#072939;padding:9px 5px;display:flex;justify-content:space-around;font:bold 10px Arial;color:#b8d2dc;text-align:center}" \
    ".lights i,.led{display:block;width:10px;height:10px;background:#28434f;border:1px solid #52717d;border-radius:50%;margin:0 auto 6px}" \
    ".lights .on,.led{background:#65ec7e;border-color:#4ed36c;box-shadow:0 0 7px #52d87999}" \
    ".led{display:inline-block;vertical-align:middle;margin:0 7px 1px 0;width:8px;height:8px;background:#35af5a;border-color:#238a41;box-shadow:none}" \
    ".meter{padding:0;font-size:12px}" \
    ".meter div{display:flex;justify-content:space-between;padding:7px 9px;border-bottom:1px solid #31667d}" \
    ".meter div:last-child{border:none}" \
    ".meter span{color:#bcdae5}" \
    ".menu{margin-bottom:19px}" \
    ".menu a{display:block;width:100%;text-align:left;padding:10px 16px;font-weight:bold;font-size:12px;color:white;border-top:1px solid #275269;text-decoration:none}" \
    ".menu .sel,.menu .sel:hover{background:white;color:#1a3342;box-shadow:inset 4px 0 var(--gold)}" \
    ".menu a:before{content:\"\\203a \";margin-right:9px;color:#82b2c7}" \
    ".menu .sel:before{color:#c17000}" \
    "main{padding:16px 18px;min-width:0}" \
    ".head{margin-bottom:14px;flex-wrap:wrap}" \
    "h1{font-size:18px;line-height:1.2;margin:0;color:#133a50}" \
    ".muted,small,.hint{font-size:11.5px;color:#536675}" \
    ".spread{gap:5px;flex-wrap:wrap}" \
    ".two{display:grid;grid-template-columns:1fr 1fr;gap:14px}" \
    "section{border:1px solid var(--edge);margin-bottom:14px;min-width:0}" \
    "h2{margin:-1px;background:var(--navy);color:white;padding:7px 11px;font-weight:bold;display:flex;justify-content:space-between;align-items:center;font-size:13px;gap:6px;min-height:33px}" \
    "h2 button,h2 button:hover{color:white;font-size:12px}" \
    "h2 .state{text-transform:uppercase;font-size:10px;letter-spacing:.7px;background:#ffffff27;padding:2px 6px}" \
    "h2 .led{background:#83eb91;border:0;width:7px;height:7px}" \
    ".scroll{overflow:auto}" \
    "table{border-collapse:collapse;width:100%;font-size:12.5px}" \
    "th,td{padding:7px 11px;text-align:left;border-bottom:1px solid #dae2e9}" \
    "th{background:#e3eaf0;color:#2b4354;font-weight:bold;white-space:nowrap;font-size:12px}" \
    "tr:last-child td{border-bottom:none}" \
    "td+td,th+th{border-left:1px solid #dbe3e9}" \
    ".kv td:first-child,.matrix td:first-child{background:var(--pale);font-weight:bold;width:40%;text-align:right;color:#364e5e}" \
    ".matrix td:first-child{width:24%}" \
    ".matrix td:not(:first-child){width:38%}" \
    ".matrix th:not(:first-child){background:#406377;color:white}" \
    ".matrix .led{background:#69e585;border:0}" \
    ".fail{color:#a63317;font-weight:bold}" \
    ".fail:before{content:\"!\";display:inline-block;text-align:center;width:14px;line-height:14px;background:#b54321;color:white;margin-right:6px;font-size:11px}" \
    ".list{white-space:nowrap}" \
    ".list td{padding-block:10px}" \
    ".bottom{background:#f4f7f9;padding:8px 11px;border-top:1px solid #d1dde4;font-size:12px}" \
    ".action,.secondary,.tabs a{background:#075c84;color:white;font-size:12px;font-weight:bold;letter-spacing:.25px;padding:8px 16px;border:1px solid #064466;text-decoration:none;border-radius:2px}" \
    ".secondary,.tabs a{background:linear-gradient(white,#e1e7eb);color:#263c4a;border-color:#97a9b6}" \
    ".action:hover,.secondary:hover,.tabs a:hover,.tabs a.sel{color:white;background:#144964}" \
    ".tabs{display:flex;gap:4px;flex-wrap:wrap}" \
    ".tabs a{padding:7px 13px}" \
    ".actions{justify-content:flex-start;flex-wrap:wrap}" \
    ".actions .hint{margin-left:auto}" \
    ".help{padding:11px 13px;font-size:12.5px;line-height:1.55}" \
    ".help p{margin:0 0 10px}" \
    ".help p:last-child{margin:0}" \
    ".note{border-left:3px solid #e5a02b;background:#fff7e4;padding:9px 12px;font-size:12px;margin-bottom:14px;color:#533f1f}" \
    ".checkgrid{display:grid;grid-template-columns:repeat(5,1fr);gap:8px 12px}" \
    ".checkgrid label{white-space:nowrap}" \
    ".form td:first-child{width:24%;vertical-align:top;padding-top:10px}" \
    ".form small{display:block;margin-top:4px}" \
    ".minor{display:flex;gap:14px;flex-wrap:wrap;margin-bottom:13px;font-size:12px}" \
    ".minor .sel{font-weight:bold;color:var(--navy);text-decoration:none}" \
    "footer{border-top:1px solid var(--edge);background:#f1f5f7;color:#536577;font-size:11px;padding:8px 14px}" \
    "pre{white-space:pre-wrap;overflow-wrap:anywhere;padding:0 13px;font:12px/1.8 monospace}" \
    ".c{--navy:#103748;--blue:#194d62;--pale:#f2f4f4;--link:#005977}" \
    ".c nav .sel{background:#ffc355;color:#192f39}" \
    ".c nav{border-color:#edaa32}" \
    ".c .shell{grid-template-columns:190px minmax(0,1fr)}" \
    ".c h2{background:#405b68}" \
    ".c main{padding:15px}" \
    ".c .tabs a.sel{background:#0c4c66}" \
    ".c .help{background:#fffbe9}" \
    ".c .help p{margin-bottom:15px}" \
    ".rail{display:grid;grid-template-columns:minmax(0,1fr) 215px;gap:14px}" \
    ".rail>section{align-self:start}" \
    ".rail>section h2{background:#ffcf73;color:#302816}" \
    ".c .checkgrid{grid-template-columns:repeat(4,1fr)}" \
    ".c .form td:first-child{width:29%}" \
    ".c .actions .hint{width:100%}" \
    "@media(max-width:960px){.rail{grid-template-columns:1fr}" \
    ".two{grid-template-columns:1fr;gap:0}" \
    ".checkgrid{grid-template-columns:repeat(3,1fr)}" \
    "nav{flex-wrap:wrap}" \
    "nav a{padding:10px}" \
    ".frame{border:0}" \
    "}" \
    "@media(max-width:700px){body .frame .shell{display:block}" \
    "aside{min-height:0;padding:0}" \
    ".lampbox,.meter,.label{display:none}" \
    ".menu{display:flex;flex-wrap:wrap;margin:0}" \
    ".menu a{width:auto;padding:8px 10px}" \
    ".menu a:before{display:none}" \
    ".menu+.menu{display:none}" \
    "nav a{width:33.33%;font-size:10px;padding:10px 2px}main,.c main{padding:12px 9px}" \
    ".name svg{width:28px;height:28px}" \
    ".name{gap:5px}" \
    "header{padding:10px}" \
    "header strong{font-size:19px}" \
    "header .device,header small{font-size:10px}" \
    ".checkgrid,.c .checkgrid{grid-template-columns:1fr 1fr;gap:6px}" \
    ".form td:first-child{width:25%}" \
    "td,th{padding:6px;font-size:12px}" \
    ".form td input[type=text]{width:130px}" \
    ".head{gap:7px}" \
    ".bottom{flex-wrap:wrap}" \
    ".tabs a{padding:6px 9px}" \
    ".matrix td{white-space:nowrap}" \
    ".actions .hint{width:100%}" \
    ".minor{gap:10px}" \
    "footer{font-size:10px}" \
    ".rail{gap:0}" \
    ".head h1{font-size:16px}" \
    "}" \
    "body{--paper:#fff;--ink:#192a36;--subtle:#f4f7f9;--mut:#536675;--border:#dae2e9;--head:#e3eaf0;--help:#fffbe9;--warning:#a63317}" \
    "body,header,.frame,th,h1,.kv td:first-child,.minor .sel{color:var(--ink)}" \
    "header,.frame,.menu .sel,.menu .sel:hover,.pop{background:var(--paper);color:var(--ink)}" \
    "td,th,td+td,th+th,.bottom{border-color:var(--border)}" \
    "th{background:var(--head)}" \
    "footer,.bottom{background:var(--subtle)}" \
    "footer,.muted,.hint,small,header small{color:var(--mut)}" \
    ".c .help{background:var(--help)}" \
    ".c h2{background:#345364}" \
    ".fail{color:var(--warning)}" \
    "#themes button[aria-pressed=true]{font-weight:bold;text-decoration:none;color:inherit}" \
    ".menu .nested{padding:8px 12px 8px 31px;font-weight:normal;background:#082b3e}" \
    ".menu .nested.sel{color:#ffc765;background:#082637;font-weight:bold}" \
    ".menu .nested:before{content:\"\\2013 \";margin-right:7px}" \
    ".pop{width:min(930px,96vw);padding:0;border:1px solid var(--edge);max-height:95vh;overflow:auto}" \
    ".pop::backdrop{background:#001422a8}" \
    ".pop h2{background:var(--navy);padding:10px 15px}" \
    ".pop .tabs{margin:12px 14px}" \
    ".pop .pic{margin:12px 14px}" \
    ".pop canvas{width:100%;height:auto;display:block}" \
    ".pop pre{max-height:49vh;overflow:auto;background:var(--pale);padding:12px;margin:12px 14px;border:1px solid var(--border)}" \
    ".thumb{display:block;border:1px solid #49606c;background:#10161b;line-height:0}" \
    ".thumb:hover{outline:2px solid var(--gold)}" \
    ".thumb canvas{display:block;width:112px;height:42px}" \
    ".history td{padding:8px}" \
    ".history tr:nth-child(even){background:var(--pale)}" \
    ".permission{padding:15px 14px;border-top:1px solid var(--edge);background:var(--pale);font-weight:bold}" \
    ".permission input{accent-color:#16744a}" \
    ".report{padding:10px 12px;background:var(--subtle);border-top:1px solid var(--edge)}" \
    ".report b{display:block;margin-bottom:3px}" \
    "@media(max-width:700px){.menu .nested{padding:8px}" \
    ".menu .nested:before{display:none}" \
    ".menu{display:flex}" \
    ".history th:nth-child(3),.history td:nth-child(3),.history th:nth-child(4),.history td:nth-child(4){display:none}" \
    ".history td,.history th{padding:6px 4px;font-size:11px}" \
    ".history .fail{white-space:normal}" \
    ".thumb canvas{width:72px;height:35px}" \
    ".history td:nth-child(5){white-space:normal}" \
    ".history .fail:before{display:none}" \
    ".name small{max-width:105px}" \
    ".c .rail>section{margin-top:10px}" \
    "}" \
    ".pop canvas{max-height:calc(95vh - 209px);object-fit:contain;background:#10161b}" \
    ".pop .pic small{display:block;padding-top:6px}" \
    ".pop .bottom{gap:8px}" \
    ".pop .bottom span{flex:1}" \
    "@media(max-width:700px){.pop canvas{max-height:50vh}" \
    ".pop .bottom span{flex-basis:100%}" \
    "h2{flex-wrap:wrap}" \
    "}" \
    ".directory,form+section[data-pane=dreamcast]{margin-top:20px}.directory td{overflow-wrap:anywhere}.directory tbody tr:nth-child(odd),.routes tbody tr:nth-child(even){background:var(--pale)}" \
    ".routes input[type=text],.routes select,.profiles input[type=text],.profiles select{width:100%;min-width:0}" \
    ".routes td,.routes th,.profiles td,.profiles th{padding:8px 6px;overflow-wrap:anywhere}" \
    ".routes.ready{table-layout:fixed}.routes.ready th:last-child{width:60px}.routes.ready th:nth-child(3){width:26%}" \
    ".routes .remove{color:var(--warning)}.routes tr:focus-within{background:var(--help)}" \
    ".routegrid{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px;align-items:end;padding:5px}" \
    ".routegrid label{display:block;font-weight:bold}.routegrid label:nth-child(5){grid-column:span 2}" \
    ".routegrid input,.routegrid select{display:block;margin-top:4px}.routeactions{display:flex;gap:8px;align-items:center;flex-wrap:wrap}" \
    ".routes:not(.ready){min-width:720px}.profiles th:first-child{width:34px}" \
    "@media(max-width:700px){" \
    ".routegrid{grid-template-columns:repeat(2,minmax(0,1fr))}.routeactions{grid-column:1/-1}" \
    ".routes.ready,.routes.ready tbody,.routes.ready tr,.routes.ready td{display:block}" \
    ".routes.ready thead{display:none}.routes.ready td{padding:5px 10px;border:none}" \
    ".routes.ready td[data-label]:before{display:inline-block;width:42%;content:attr(data-label);font-weight:bold}" \
    ".routes.ready tr{padding:5px 0;border-top:1px solid var(--border)}" \
    ".profiles td,.profiles th{padding:5px 2px}.profiles th:first-child{width:19px}" \
    "}" \
    ".accounts input{width:100%!important;min-width:0;background:var(--paper);color:var(--ink)}" \
    ".accounts td,.accounts th{padding:8px}" \
    ".accounts th:first-child{width:34px}" \
    ".accounts th:last-child{width:78px}" \
    ".accounts{table-layout:fixed}" \
    ".accounts .remove{color:var(--warning)}" \
    ".accounts tr:nth-child(even){background:var(--pale)}" \
    ".accounts input::placeholder{color:var(--mut)}" \
    "#adduser:disabled{opacity:.55;cursor:default}" \
    "#accountNote{font-size:12px;text-align:right}" \
    "#serviceNote{margin-top:10px}" \
    "@media(max-width:700px){.accounts td,.accounts th{padding:5px 3px}" \
    ".accounts th:first-child{width:23px}" \
    ".accounts th:last-child{width:57px}" \
    ".accounts input{font-size:12px;padding:6px 3px}" \
    "}" \
    "#statusDetails{scroll-margin-top:10px}" \
    ".statusgrid td{padding:6px 9px}" \
    ".statusgrid .kv td:first-child{width:47%}" \
    ".rates th,.rates td{white-space:nowrap;padding:7px 8px}" \
    ".rates th{font-size:11.5px}" \
    ".rates td{font-size:12px}" \
    ".statusgrid .secondary{display:inline-block;margin-bottom:12px}" \
    "button:disabled{opacity:.65;cursor:default}" \
    "input[type=file]{width:200px}" \
    "@media(max-width:700px){.statusgrid .kv td{overflow-wrap:anywhere}" \
    ".rates td,.rates th{padding:6px}" \
    ".statusgrid .kv td:first-child{width:43%}" \
    "#updateMessage{display:block;max-width:245px}" \
    "}" \
    ".rail>div,.statusgrid>div{min-width:0}" \
    ".frame{margin:16px auto}" \
    "h2{line-height:1.45;margin:-1px -1px 0}" \
    "h2 a,h2 a:hover,h2 small{color:white;font-size:12px}" \
    "aside{display:flex;flex-direction:column}" \
    ".lampbox{order:-2}" \
    ".submenu{order:-1}" \
    ".rf{align-self:center}" \
    "body.c .shell .menu a.nested.sel,body.c .shell .menu a.nested.sel:hover{background:#082637;color:#ffc765}" \
    ".c nav a.sel:hover{background:#ffc355;color:#192f39}" \
    ".x{overflow:auto}textarea{max-width:100%;background:var(--paper);color:var(--ink)}" \
    "form{margin:0}" \
    "section>p,section>form>p,.lg p{padding:9px 12px;margin:0}" \
    "td small{display:block}[data-pane=basic] td small{display:inline;margin-left:4px;color:inherit;font-size:inherit}" \
    "tr>th:first-child:not(:last-child){white-space:normal}" \
    "section>table tr>th:only-of-type,form>table tr>th:only-of-type{background:var(--pale);width:40%;text-align:right;font-size:12.5px;color:var(--ink);white-space:normal}" \
    "main .rail form section>table tr>th:only-of-type{width:29%;vertical-align:top;padding-top:10px}" \
    "main .rail form .wide>table tr>th:only-of-type{width:40%;vertical-align:middle;padding-top:7px}" \
    ".statusgrid section>table tr>th:only-of-type{width:47%;padding:6px 9px}" \
    "input[type=submit],input[type=button],input[type=reset]{cursor:pointer;font-size:12px;padding:8px 16px;font-weight:bold;letter-spacing:.25px;border-radius:2px}" \
    "input[type=submit]:not(.secondary),input[type=button]:not(.no){background:#075c84;color:white;border-color:#064466}" \
    ".pop h2 button{color:white}.pop .bottom{flex-wrap:wrap}.pop .bottom .sendnote{padding:0;flex:1}.pop .tabs .copy{margin-left:auto}" \
    ".pop .bottom span:empty{display:none}.pop .bottom .sendnote:empty{display:block}" \
    "tr>th+td{border-left:1px solid var(--border)}.actions+section{margin-top:14px}.meter .sl span:last-child{color:white}" \
    "@media(max-width:700px){.pop .bottom .sendnote{flex-basis:100%}.history{table-layout:fixed}.history th{white-space:normal}.history th:nth-child(2){width:36px}.history th:last-child{width:48px}.history th:nth-child(6){width:83px}}" \
    "input.def,.off{position:absolute;left:-9999px;width:1px;height:1px;overflow:hidden}" \
    "main .rail form section>table{table-layout:fixed}main .rail form section>table.list{table-layout:auto}main .rail form section>table th{overflow-wrap:anywhere}" \
    ".lg{max-width:440px;margin:45px auto}" \
    ".single{display:block}" \
    ".lg input{max-width:100%}" \
    ".ov{position:fixed;inset:0;background:#001422a8;display:flex;z-index:5}" \
    ".pop{margin:auto}" \
    ".pop textarea{margin:0 14px;width:calc(100% - 28px);height:48vh;background:var(--pale);color:var(--ink);border:1px solid var(--edge);font:12px/1.8 monospace;padding:12px}" \
    ".pop .bottom{margin:0}" \
    ".pop .tabs a[aria-selected=true]{background:#0c4c66;color:white}" \
    ".sendnote{padding:9px 14px;overflow-wrap:anywhere}" \
    ".thumb{width:fit-content}" \
    ".thumb canvas{pointer-events:none}" \
    ".pop .pic{overflow:auto}" \
    ".log{max-height:70vh;overflow:auto}" \
    "summary{cursor:pointer;color:var(--link)}" \
    "details{margin-top:14px}" \
    "[hidden]{display:none!important}" \
    ".rail>section{grid-column:2;grid-row:1}" \
    ".rail>div{grid-column:1;grid-row:1}" \
    "@media(max-width:960px){.rail>section{grid-column:1;grid-row:2}" \
    "}" \
    "@media(max-width:700px){.frame{margin:0}" \
    ".rf{display:none}" \
    ".submenu{width:100%}" \
    ".checkgrid label{white-space:normal}" \
    ".tabs a{padding:6px 9px}" \
    "section>table{table-layout:fixed}" \
    "td,th{overflow-wrap:anywhere}" \
    ".name svg{flex-shrink:0}" \
    "nav a{text-align:center}" \
    ".pop .bottom{flex-wrap:wrap}" \
    ".menu a{white-space:nowrap}" \
    "}" \
    ":root[data-theme=light]{color-scheme:light}" \
    "[data-theme=dark] body{color-scheme:dark;--paper:#131c22;--ink:#e3e9ed;--subtle:#17252d;--mut:#afc1cb;--border:#2c3d47;--head:#213541;--help:#29281f;--warning:#ff9b88;--pale:#192a34;--edge:#354954;--link:#83cbf1;--navy:#08293a;--blue:#0f3a50;background:#0b1115}" \
    "[data-theme=dark] body header svg rect{fill:#2a637a}" \
    "[data-theme=dark] body header svg path{stroke:#79b3ca}" \
    "[data-theme=dark] body .menu .sel{background:#254c5e}" \
    "[data-theme=dark] .meter,[data-theme=dark] .lampbox{background:#10384a}" \
    "[data-theme=dark] h2{background:#264657}" \
    "[data-theme=dark] input,[data-theme=dark] select{background:#0d181f;color:var(--ink);border-color:#59717d}" \
    "[data-theme=dark] .secondary,[data-theme=dark] .tabs a:not(.sel){color:var(--ink);background:#243641;border-color:#506773}" \
    "[data-theme=dark] .action,[data-theme=dark] .tabs a.sel{background:#185b7c;border-color:#427993}" \
    "[data-theme=dark] a:hover,[data-theme=dark] a:where(:not(.sel)):hover{color:#ffc465}" \
    "[data-theme=dark] .menu a:where(:not(.sel)):hover{background:#214d62}" \
    "[data-theme=dark] .online{color:#86e597}" \
    "[data-theme=dark] .note{background:#302c1f;color:#f0d799}" \
    "@media(prefers-color-scheme:dark){:root:not([data-theme]) body{color-scheme:dark;--paper:#131c22;--ink:#e3e9ed;--subtle:#17252d;--mut:#afc1cb;--border:#2c3d47;--head:#213541;--help:#29281f;--warning:#ff9b88;--pale:#192a34;--edge:#354954;--link:#83cbf1;--navy:#08293a;--blue:#0f3a50;background:#0b1115}" \
    ":root:not([data-theme]) body header svg rect{fill:#2a637a}" \
    ":root:not([data-theme]) body header svg path{stroke:#79b3ca}" \
    ":root:not([data-theme]) body .menu .sel{background:#254c5e}" \
    ":root:not([data-theme]) .meter,:root:not([data-theme]) .lampbox{background:#10384a}" \
    ":root:not([data-theme]) h2{background:#264657}" \
    ":root:not([data-theme]) input,:root:not([data-theme]) select{background:#0d181f;color:var(--ink);border-color:#59717d}" \
    ":root:not([data-theme]) .secondary,:root:not([data-theme]) .tabs a:not(.sel){color:var(--ink);background:#243641;border-color:#506773}" \
    ":root:not([data-theme]) .action,:root:not([data-theme]) .tabs a.sel{background:#185b7c;border-color:#427993}" \
    ":root:not([data-theme]) a:hover,:root:not([data-theme]) a:where(:not(.sel)):hover{color:#ffc465}" \
    ":root:not([data-theme]) .menu a:where(:not(.sel)):hover{background:#214d62}" \
    ":root:not([data-theme]) .online{color:#86e597}" \
    ":root:not([data-theme]) .note{background:#302c1f;color:#f0d799}" \
    "}" \
    "body.c .shell .menu a.sel:hover:not(.nested){color:var(--ink)}" \
    ".c h2 a:hover{color:white}" \
    ".c .rail>section h2{background:#ffcf73;color:#302816}"

/* The head and the frame down to the open <main>. title: after the name in
 * <title>; head: more lines for <head>; active: the tab of this page (the
 * index below, which for 1..5 is the settings page number of settings.h),
 * or, for a page outside the login, alone = the one tab it shows. */
#define PAGE_TAB_FIRMWARE 6
#define PAGE_TAB_CALLS 7
#define PAGE_TAB_CONSOLES 8
#define PAGE_TAB_BBS 9
#define PAGE_TAB_SERVICES 10
#define PAGE_TAB_FXO 11
#define PAGE_TAB_RADIUS 12
#define PAGE_TAB_SYSLOG 13
#define PAGE_TAB_DIAG 14
#define PAGE_TAB_WEBTV 15
#define PAGE_TAB_PROFILES 16
#define PAGE_TAB_PPP 17
#define PAGE_TAB_L2TP 18
/* The Dreamcast tab is shown only while a port has that service. Whoever
 * knows the settings says so before a page is made (the settings pages by
 * themselves, the server for the others); defined in status.c. */
extern int page_consoles_tab;   /* a port uses the dreamcast or saturn service */
/* The box has an FXO line (the HT813): its dial-out modem gets a page, Modem
 * (FXO), and the page of the phone ports' modem is called Modem (FXS).
 * Set once at start (settings_set_fxo); defined in status.c. */
extern int page_fxo_tab;
/* The top of the left column on every page: the box's lamps and its lines
 * at a glance. Drawn by whoever knows the lines (status.c, status_side)
 * before a page is made; NULL draws nothing (the flash tools, the tests). */
extern void (*page_side)(sbuf_t *b);
/* the box's model as the header names it ("HT802"); NULL: not named */
extern const char *page_model;
/* the look the viewer chose with the switch in the header (its cookie,
 * httpd.c): 0 the browser's, 1 light, 2 dark; set before each page */
extern int page_auto_reports;
extern int page_theme;
/* a mark of the style sheet's text for its address (/ui.css?v=), so a
 * browser that keeps it fetches a changed one at once; set by httpd_init,
 * empty: the version stands in */
extern char page_mark[9];
/* The frame, laid out as a router's set-up pages: the name, the firmware
 * and the model at the top; a row of tabs, one per section; down the left
 * the lamps, the lines at a glance and the pages of this section, then
 * Refresh. A tab leads to its section's first page, so every page is two
 * links away with no script and no hover. */
static inline void page_top(sbuf_t *b, const char *title, const char *head, int active, const char *alone)
{
    static const struct { const char *href, *label; } tabs[] = {
        { "/", "Lines" }, { "/line", "Line Settings" }, { "/modem", "Modem Settings" }, { "/users", "Users" },
        { "/network", "Network" }, { "/system", "System" }, { "/firmware", "Firmware" },
        { "/calls", "Call Log" }, { "/dreamcast", "Consoles" }, { "/bbs", "BBS Directory" },
        { "/services", "Numbers" }, { "/dialout", "Modem (FXO)" }, { "/radius", "RADIUS" },
        { "/syslog", "System Log" }, { "/diagnostics", "Diagnostics" }, { "/webtv", "WebTV" },
        { "/profiles", "Modem Profiles" }, { "/ppp", "Internet / PPP" }, { "/l2tp", "L2TP" },
    };
    /* the sections and their pages, in the order they are shown; -1 ends a section */
    static const struct { const char *label; signed char tab[9]; } sections[] = {
        { "Status",         { 0, 7, PAGE_TAB_SYSLOG, -1 } },
        { "Phone Lines",    { 1, PAGE_TAB_FXO, -1 } },
        { "Modem",          { 2, -1 } },
        { "Users",          { 3, -1 } },
        { "Services",       { PAGE_TAB_SERVICES, PAGE_TAB_PROFILES, PAGE_TAB_PPP, PAGE_TAB_L2TP, PAGE_TAB_WEBTV, PAGE_TAB_BBS, PAGE_TAB_CONSOLES, PAGE_TAB_RADIUS, -1 } },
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

            if (i == PAGE_TAB_FXO && !page_fxo_tab) continue;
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

            if (i == PAGE_TAB_FXO && !page_fxo_tab) continue;
            sb_puts(b, i == active ? "<a class=\"sel\" aria-current=page href=\"" : "<a href=\"");
            sb_puts(b, tabs[i].href); sb_puts(b, "\">"); sb_puts(b, label); sb_puts(b, "</a>");
            if (i == active) {
                if (i == 2) sb_puts(b, "<a class=nested href=#basic>Basic</a><a class=nested href=#repair>Line repair</a>"
                                      "<a class=nested href=#advanced>Advanced</a>");
                if (i == 1) sb_puts(b, "<a class=nested href=#telephone>Telephone line</a><a class=nested href=#limits>Call limits</a>");
                if (i == 5) sb_puts(b, "<a class=nested href=#general>General</a><a class=nested href=#maintenance>Maintenance</a>");
                if (i == PAGE_TAB_CONSOLES) sb_puts(b, "<a class=nested href=#dreamcast>Dreamcast</a><a class=nested href=#saturn>Saturn</a>");
            }
        }
        sb_puts(b, "</div></div><a class=\"rf action\" href=\""); sb_puts(b, tabs[active].href); sb_puts(b, "\">Refresh</a>");
    }
    sb_puts(b, "</aside><main>\n");
}

static inline void page_help(sbuf_t *b, const char *help)
{
    sb_puts(b, "<div class=rail><section><h2>Help for this page</h2><div class=help>");
    sb_puts(b, help);
}
#define PAGE_HELP_END "</div></section><div>"
static inline void page_rail(sbuf_t *b, const char *help)
{
    page_help(b, help);
    sb_puts(b, PAGE_HELP_END);
}

#define PAGE_RAIL_END "</div></div>"

/* The pages' one script, served at /ui.js (the policy allows script from
 * the box only, none inline). It does three things, and without it every
 * page still works:
 * - an Add button that names a template (data-tpl) puts a copy of it into
 *   its table (data-rows), the IDX in its field names replaced by the next
 *   row number, up to data-max rows, without leaving the page. A browser
 *   without it posts the button: the page is saved and comes back with one
 *   more row (settings.h);
 * - a link marked data-pop opens the text it leads to in a window on the
 *   page, with Copy and Close, and Tab goes round inside it. Only the reply
 *   to the link followed last is used, and none once the window was closed
 *   (or Esc pressed). Without the script, or when the text cannot be had (a
 *   login that has ended), the link is followed as any other. Copy is the
 *   old execCommand: the clipboard's newer interface needs https. The
 *   window has two tabs (role tab and tabpanel, Enter, Space and the arrow
 *   keys): "Log", shown first, holds the text; "Start-up picture" the
 *   call's start-up picture, fetched when the window opens: /calls/spec
 *   with the link's query, drawn on a canvas the panel's height (the
 *   text's), with the events and outgoing of /calls/log.json as markers
 *   and strip names; or a line saying there is none (404, or nothing in
 *   it) or that it could not be read. Copy and Close are under both; Copy
 *   copies the text alone from either tab (the text's panel, when not
 *   shown, is put off the screen, so that it can still be selected);
 * - the page of calls (id="calls") is read again every 15 s, but not while
 *   such a window is open (without script the page does it itself). */
#define PAGE_JS \
    "(function(){\n" \
    "var d=document,pop=null,from=null,ask=0;\n" \
    "function add(e,b){\n" \
    " if(b.getAttribute('name')!=='add'||!b.getAttribute('data-tpl'))return;\n" \
    " var t=d.getElementById(b.getAttribute('data-tpl')),r=d.getElementById(b.getAttribute('data-rows'));\n" \
    " if(!t||!r||!t.innerHTML||!r.insertAdjacentHTML)return;\n" \
    " if(e.preventDefault)e.preventDefault();\n" \
    " var n=r.getElementsByTagName('tr').length,m=+b.getAttribute('data-max');\n" \
    " var empty=r.querySelector('tr[hidden]');if(empty){empty.hidden=false;b.disabled=n>=m&&!r.querySelector('tr[hidden]');empty.querySelector('input').focus();return false;}\n" \
    " if(n<m){\n" \
    "  r.insertAdjacentHTML('beforeend',t.innerHTML.replace(/IDX/g,String(n)));\n" \
    "  var f=r.getElementsByTagName('tr')[n].getElementsByTagName('input')[0];if(f&&f.focus)f.focus();\n" \
    " }\n" \
    " if(n+1>=m)b.disabled=true;\n" \
    " if(r.id==='urows')accounts();else routes();\n" \
    " return false;\n" \
    "}\n" \
    "function make(tag,cls,text,to){\n" \
    " var x=d.createElement(tag);if(cls)x.className=cls;\n" \
    " if(text)x.appendChild(d.createTextNode(text));to.appendChild(x);return x;\n" \
    "}\n" \
    "function button(text,to){\n" \
    " var x=d.createElement('input');x.type='button';x.value=text;to.appendChild(x);return x;\n" \
    "}\n" \
    "function close(){\n" \
    " ask++;\n" \
    " if(!pop)return;\n" \
    " d.body.removeChild(pop);pop=null;\n" \
    " if(from&&from.focus)from.focus();\n" \
    "}\n" \
    "function show(text,q,picture){\n" \
    " close();\n" \
    " pop=make('div','ov','',d.body);\n" \
    " var w=make('div','pop','',pop);w.setAttribute('role','dialog');w.setAttribute('aria-modal','true');\n" \
    " w.setAttribute('aria-label','Call log');\n" \
    " var title=make('h2','',text.split('\\n')[0].replace(/^Port /,'Line '),w),x=make('button','','Close',title);\n" \
    " var l=make('div','tabs','',w),tb=[make('a','','Log',l),make('a','','Start-up picture',l)],\n" \
    "  pn=[make('div','','',w),make('div','pic','',w)],i,\n" \
    "  t=make('textarea','','',pn[0]);t.readOnly=true;t.setAttribute('wrap','off');t.value=text;\n" \
    " var p=make('p','bottom','',w),s=make('span','','',p),c=make('button','copy','Copy log',l),settings;\n" \
    " l.setAttribute('role','tablist');l.setAttribute('aria-label','Call log');\n" \
    " for(i=0;i<2;i++){\n" \
    "  tb[i].id='ct'+i;tb[i].tabIndex=0;tb[i].setAttribute('role','tab');tb[i].setAttribute('aria-controls','cp'+i);\n" \
    "  pn[i].id='cp'+i;pn[i].setAttribute('role','tabpanel');pn[i].setAttribute('aria-labelledby','ct'+i);\n" \
    "  tb[i].onclick=go(i);\n" \
    " }\n" \
    " pn[1].tabIndex=0;\n" \
    " function go(k){return function(e){e=e||window.event;if(e.preventDefault)e.preventDefault();pick(k);};}\n" \
    " function pick(k){\n" \
    "  for(i=0;i<2;i++)tb[i].setAttribute('aria-selected',i===k?'true':'false');\n" \
    "  pn[0].className=k?'off':'';pn[0].setAttribute('aria-hidden',k?'true':'false');\n" \
    "  if(k)pn[1].removeAttribute('hidden');else pn[1].setAttribute('hidden','');\n" \
    "  pop.at=k;c.hidden=!!k;pop.stops=[x,tb[0],tb[1]];if(!k)pop.stops.push(c);pop.stops.push(k?pn[1]:t);if(settings)pop.stops.push(settings);if(send&&!send.disabled)pop.stops.push(send);\n" \
    " }\n" \
    " l.onkeydown=function(e){\n" \
    "  e=e||window.event;var k=e.keyCode,j=e.target===tb[1]?1:0;\n" \
    "  if(k===13||k===32)pick(j);\n" \
    "  else if(k===35||k===36||k===37||k===39){j=k===36?0:k===35?1:1-j;pick(j);tb[j].focus();}\n" \
    "  else return;\n" \
    "  if(e.preventDefault)e.preventDefault();\n" \
    " };\n" \
    " c.onclick=function(){\n" \
    "  var ok=false,k=pop.at;\n" \
    "  if(t.focus)t.focus({preventScroll:true});t.select();\n" \
    "  try{ok=d.execCommand('copy');}catch(e){}\n" \
    "  if(k&&!ok){pick(0);t.focus();t.select();}else if(k)c.focus();\n" \
    "  s.innerHTML='';s.appendChild(d.createTextNode(ok?'Copied':'Press Ctrl+C to copy'));\n" \
    " };\n" \
    " var dialog=pop,send,note,waiting=false;\n" \
    " function recording(dest){\n" \
    "  if(dialog!==pop)return;\n" \
    "  var r=new XMLHttpRequest();\n" \
    "  r.open(dest?'POST':'GET','/calls/recording?'+q,true);\n" \
    "  if(dest){send.disabled=true;r.setRequestHeader('X-Send-Recording',dest);}\n" \
    "  r.onloadend=function(){\n" \
    "   if(dialog!==pop)return;\n" \
    "   var msg=r.responseText||'',ok=r.status===200&&/^text\\/plain/.test(r.getResponseHeader('Content-Type')||'');\n" \
    "   if(!ok&&!note)return;\n" \
    "   if(!note){note=make('span','sendnote','',p);settings=make('a','','Diagnostics settings',p);settings.href='/diagnostics';note.setAttribute('role','status');}\n" \
    "   if(!ok)msg=r.status===404?'Recording no longer available.':'Could not check upload. Reopen the call log.';\n" \
    "   if(ok&&msg.indexOf('https://')===0){\n" \
    "    if(!send){send=button('Send once',p);send.title='Send recording';}\n" \
    "    send.disabled=false;send.onclick=function(){recording(msg);};\n" \
    "    note.textContent=(waiting?'Upload failed. Try again. ':'')+'Send start-up and retrain audio, redacted call and system logs, modem diagnostics and device ID to '+msg;\n" \
    "   }else{\n" \
    "    if(send)send.disabled=true;\n" \
    "    note.textContent=msg;\n" \
    "    if(msg.indexOf('Queued.')===0){waiting=true;setTimeout(function(){recording();},3000);}\n" \
    "   }\n" \
    "   pick(pop.at);\n" \
    "  };\n" \
    "  r.send();\n" \
    " }\n" \
    " if(q)recording();\n" \
    " x.onclick=close;\n" \
    " pick(picture?1:0);\n" \
    " pop.onclick=function(e){if((e||window.event).target===pop)close();};\n" \
    " x.focus();\n" \
    " if(q&&window.DataView)pic(pn[1],q,ask);\n" \
    " else pn[1].appendChild(d.createTextNode('The start-up picture could not be read'));\n" \
    "}\n" \
    "function draw(s,u,p,ev,out){\n" \
    " var T=110,H=128,G=26,L=40,W=100,r=p[0].r,i,j,k,x,y,v,o,c=d.createElement('canvas'),g,pal=[],\n" \
    "  cs=[0,0,64,200,0,0,255,220,0,255,255,255],last=-99,\n" \
    "  nm=out?['Answerer, heard','Us, calling: sent']:['Caller, heard','Us, sent'];\n" \
    " for(i=0;i<256;i++){\n" \
    "  v=Math.max(0,Math.min(1,(i-60)/130))*3;k=Math.min(2,v|0);v-=k;pal[i]=[];\n" \
    "  for(j=0;j<3;j++)pal[i][j]=cs[k*3+j]+(cs[k*3+3+j]-cs[k*3+j])*v;\n" \
    " }\n" \
    " for(i=0;i<2;i++)W=Math.max(W,Math.round(p[i].t*r/1000)+p[i].n);\n" \
    " c.width=L+W+12;c.height=T+2*H+G+40;\n" \
    " s.appendChild(c);g=c.getContext&&c.getContext('2d');if(!g)return;\n" \
    " g.fillStyle='#10161b';g.fillRect(0,0,c.width,c.height);g.font='11px sans-serif';\n" \
    " for(i=0;i<2;i++){\n" \
    "  var q=p[i],y0=T+i*(H+G),h=Math.max(1,Math.floor(H/q.b)),im=g.createImageData(W,H),a=im.data,\n" \
    "   x0=Math.round(q.t*r/1000);\n" \
    "  for(j=0;j<q.n&&x0+j<W;j++)for(k=0;k<q.b&&k*h<H;k++){\n" \
    "   v=u.getUint8(q.o+j*q.b+k);if(v>200)continue;\n" \
    "   for(y=0;y<h;y++){o=((H-1-k*h-y)*W+x0+j)*4;a[o]=pal[v][0];a[o+1]=pal[v][1];a[o+2]=pal[v][2];a[o+3]=255;}\n" \
    "  }\n" \
    "  g.putImageData(im,L,y0);g.fillStyle='#e3e9ed';\n" \
    "  g.textAlign='left';g.fillText(nm[i],L,y0-5);g.textAlign='right';\n" \
    "  for(k=0;k<=4;k++){y=y0+H-Math.round((k*1000+15.6)/4000*H);g.fillRect(L-4,y,4,1);g.fillText(k*1000,L-6,y+(k?4:0));}\n" \
    " }\n" \
    " y=T+2*H+G;g.textAlign='center';\n" \
    " for(k=0;k*r<=W;k++){x=L+k*r;g.fillRect(x,y,1,4);if(k%2===0)g.fillText(k+' s',x,y+15);}\n" \
    " g.textAlign='left';g.fillText('Hz',4,T-5);g.fillText('-70',L,y+33);g.fillText('-5 dBm0',L+170,y+33);\n" \
    " for(k=0;k<128;k++){v=pal[Math.round(60+k*130/127)];g.fillStyle='rgb('+(v[0]|0)+','+(v[1]|0)+','+(v[2]|0)+')';g.fillRect(L+30+k,y+25,1,9);}\n" \
    " for(i=0;i<ev.length;i++){\n" \
    "  x=L+Math.round(ev[i].at_ms*r/1000);if(!(x<=L+W))continue;\n" \
    "  g.fillStyle='rgba(255,255,255,.75)';g.fillRect(x,T-16,1,2*H+G+16);\n" \
    "  last=Math.max(x,last+12);g.save();g.translate(last+9,T-20);g.rotate(-Math.PI/2);\n" \
    "  g.fillStyle='#e3e9ed';g.fillText(ev[i].t,0,0);g.restore();\n" \
    " }\n" \
    "}\n" \
    "function decode(f,parts){\n" \
    "  var u=null,p=parts,o=0,i;\n" \
    "  if(f.status===200&&f.response){\n" \
    "   u=new DataView(f.response);\n" \
    "   for(i=0;i<2;i++){\n" \
    "    if(u.byteLength<o+14||u.getUint32(o)!==0x56395350||u.getUint8(o+4)!==1){u=null;break;}\n" \
    "    p[i]={b:u.getUint8(o+5),r:u.getUint8(o+6),n:u.getUint16(o+8,true),t:u.getUint32(o+10,true),o:o+14};\n" \
    "    o+=14+p[i].n*p[i].b;if(u.byteLength<o||!p[i].b||!p[i].r){u=null;break;}\n" \
    "   }\n" \
    "  }\n" \
    "  return u;\n" \
    "}\n" \
    "function thumbs(){\n" \
    " var links=d.querySelectorAll('#calls a[data-pop]'),counts={},at=0;\n" \
    " function next(){\n" \
    "  if(at>=links.length)return;\n" \
    "  var link=links[at++],q=link.href.split('?')[1],port=q.split('&')[0],f=new XMLHttpRequest();\n" \
    "  counts[port]=(counts[port]||0)+1;\n" \
    "  if(counts[port]>4)return next();\n" \
    "  f.onloadend=function(){\n" \
    "   var p=[],u=decode(f,p),box=d.createElement('div'),src,a,c,g,i;\n" \
    "   if(u&&p[0].n+p[1].n){\n" \
    "    draw(box,u,p,[],false);\n" \
    "    src=box.firstChild;\n" \
    "    if(src&&src.width){\n" \
    "     a=make('a','thumb','',link.parentNode.previousElementSibling);\n" \
    "     a.href=link.href;a.setAttribute('data-pop','');a.setAttribute('aria-label','Enlarge start-up picture');\n" \
    "     c=make('canvas','','',a);c.width=300;c.height=108;g=c.getContext('2d');\n" \
    "     for(i=0;i<2;i++)g.drawImage(src,40,110+i*154,src.width-52,128,0,i*55,300,53);\n" \
    "    }\n" \
    "   }\n" \
    "   next();\n" \
    "  };\n" \
    "  f.open('GET','/calls/spec?'+q,true);f.responseType='arraybuffer';f.send();\n" \
    " }\n" \
    " next();\n" \
    "}\n" \
    "function pic(s,q,me){\n" \
    " var f=new XMLHttpRequest(),j=new XMLHttpRequest(),n=0;\n" \
    " function done(){\n" \
    "  if(++n<2||me!==ask)return;\n" \
    "  var p=[],u=decode(f,p),i,e,ev=[],out=false;\n" \
    "  if(j.status===200)try{\n" \
    "   e=JSON.parse(j.responseText);out=e.outgoing===true;e=e.events||[];\n" \
    "   for(i=0;i<e.length;i++)ev.push({at_ms:+e[i].at_ms,t:e[i].stage+(e[i].modulation!=='none'?' '+e[i].modulation:e[i].trying!=='none'?' '+e[i].trying:'')});\n" \
    "  }catch(x){ev=[];}\n" \
    "  if(u&&p[0].n+p[1].n){draw(s,u,p,ev,out);make('small','','Frequency in Hz. Time in seconds. Brighter colors indicate a stronger signal.',s);}\n" \
    "  else s.appendChild(d.createTextNode(f.status===404||u?'No start-up picture kept for this call':'The start-up picture could not be read'));\n" \
    " }\n" \
    " f.onloadend=j.onloadend=done;\n" \
    " f.open('GET','/calls/spec?'+q,true);f.responseType='arraybuffer';f.send();\n" \
    " j.open('GET','/calls/log.json?'+q,true);j.send();\n" \
    "}\n" \
    "function tab(e){\n" \
    " var f=pop.stops,n=f.length,i=0;\n" \
    " while(i<n&&f[i]!==d.activeElement)i++;\n" \
    " i=i<n?(i+(e.shiftKey?n-1:1))%n:(e.shiftKey?n-1:0);\n" \
    " e.preventDefault();f[i].focus();\n" \
    "}\n" \
    "function open(e,a){\n" \
    " if(a.getAttribute('data-pop')===null||!window.XMLHttpRequest)return;\n" \
    " if(e.button||e.ctrlKey||e.metaKey||e.shiftKey||e.altKey)return;\n" \
    " e.preventDefault();from=a;\n" \
    " var r=new XMLHttpRequest(),mine=++ask;\n" \
    " r.onreadystatechange=function(){\n" \
    "  if(r.readyState!==4||mine!==ask)return;\n" \
    "  if(r.status===200&&/^text\\/plain/.test(r.getResponseHeader('Content-Type')||''))show(r.responseText,a.href.split('?')[1],a.className==='thumb');\n" \
    "  else window.location.href=a.href;\n" \
    " };\n" \
    " r.open('GET',a.href,true);r.send();\n" \
    "}\n" \
    "if(d.addEventListener){\n" \
    " d.addEventListener('click',function(e){\n" \
    "  var b=e.target;if(!b||!b.getAttribute)return;\n" \
    "  if(b.tagName==='A')open(e,b);else add(e,b);\n" \
    " },false);\n" \
    " d.addEventListener('keydown',function(e){\n" \
    "  if(e.keyCode===27)close();else if(e.keyCode===9&&pop)tab(e);\n" \
    " },false);\n" \
    "}\n" \
    "function panes(){\n" \
    " var links=d.querySelectorAll('.nested'),panels=d.querySelectorAll('[data-pane]'),i,k;\n" \
    " if(!links.length)return;\n" \
    " k=links[0].hash;\n" \
    " for(i=0;i<links.length;i++)if(location.hash===links[i].hash)k=location.hash;\n" \
    " for(i=0;i<links.length;i++)links[i].className='nested'+(links[i].hash===k?' sel':'');\n" \
    " var other=d.querySelector('.head .tabs a[href]');if(other)other.hash=k;\n" \
    " for(i=0;i<panels.length;i++)panels[i].hidden='#'+panels[i].getAttribute('data-pane')!==k;\n" \
    "}\n" \
    "function routes(){\n" \
    " var rows=d.getElementById('srows');if(!rows)return;\n" \
    " var table=rows.parentNode,heads=table.tHead.rows[0].cells,total=0,i,r,add=d.querySelector('[data-rows=srows]');\n" \
    " table.className='routes ready';\n" \
    " heads[0].hidden=heads[5].hidden=heads[6].hidden=true;heads[7].hidden=false;\n" \
    " function prepare(row){\n" \
    "  var fields=[],action=row.insertCell(-1),panel=row.insertCell(-1),grid=make('div','routegrid','',panel);\n" \
    "  var edit=make('button','','Edit',action),done=make('button','secondary','Done',grid),remove=make('button','remove','Remove',grid);\n" \
    "  edit.type=done.type=remove.type='button';panel.colSpan=5;\n" \
    "  for(var k=1;k<=6;k++){\n" \
    "   var td=row.cells[k],label=make('label','',heads[k].textContent,grid);\n" \
    "   td.setAttribute('data-label',heads[k].textContent);\n" \
    "   fields[k]=td.firstChild;label.appendChild(fields[k]);\n" \
    "  }\n" \
    "  var actions=make('div','routeactions','',grid);actions.appendChild(done);actions.appendChild(remove);\n" \
    "  function service(){\n" \
    "   var direct=fields[4].value==='raw'||fields[4].value==='telnet';\n" \
    "   fields[5].parentNode.hidden=fields[6].parentNode.hidden=!direct;\n" \
    "  }\n" \
    "  function open(on){\n" \
    "   for(var k=0;k<8;k++)row.cells[k].hidden=on||!k||k===5||k===6;\n" \
    "   panel.hidden=!on;service();\n" \
    "   for(k=1;k<=4;k++)row.cells[k].textContent=k<3?fields[k].value:fields[k].options[fields[k].selectedIndex].text;\n" \
    "   if(!on&&fields[5].value&&!fields[5].parentNode.hidden)make('small','',fields[5].value+':'+fields[6].value,row.cells[4]);\n" \
    "  }\n" \
    "  fields[4].onchange=service;\n" \
    "  edit.onclick=function(){open(true);fields[1].focus();};\n" \
    "  done.onclick=function(){\n" \
    "   if(!fields[1].value){fields[1].focus();return;}\n" \
    "   if(!fields[2].value){fields[2].focus();return;}\n" \
    "   open(false);edit.focus();routes();\n" \
    "  };\n" \
    "  remove.onclick=function(){\n" \
    "   for(var k=1;k<=6;k++)if(fields[k].options)fields[k].selectedIndex=0;else fields[k].value='';\n" \
    "   open(true);row.hidden=true;add.disabled=false;routes();add.focus();\n" \
    "  };\n" \
    "  open(!fields[1].value||!!d.querySelector('.error'));\n" \
    " }\n" \
    " for(i=0;i<rows.rows.length;i++){\n" \
    "  r=rows.rows[i];\n" \
    "  if(r.cells.length===7)prepare(r);\n" \
    "  if(r.querySelector('input').value)total++;\n" \
    " }\n" \
    " d.getElementById('svcCount').textContent=total+' of '+add.getAttribute('data-max');\n" \
    "}\n" \
    "function accounts(){\n" \
    " var rows=d.querySelectorAll('#urows tr'),i,total=0;\n" \
    " for(i=0;i<rows.length;i++){\n" \
    "  var row=rows[i],remove=row.querySelector('.remove'),user=row.querySelector('input[type=text]'),pass=row.querySelector('input[type=password]');\n" \
    "  if(!user||user.value)total++;\n" \
    "  if(remove){\n" \
    "   remove.hidden=false;pass.placeholder=user.defaultValue?'Unchanged':'Required';\n" \
    "   remove.onclick=function(){\n" \
    "    var r=this.parentNode.parentNode;\n" \
    "    r.querySelector('input[type=text]').value=r.querySelector('input[type=password]').value='';\n" \
    "    r.hidden=true;var add=d.querySelector('[data-rows=urows]');if(add)add.disabled=false;accounts();\n" \
    "   };\n" \
    "  }\n" \
    " }\n" \
    " var count=d.getElementById('count');\n" \
    " if(count)count.textContent=total+' of 16';\n" \
    "}\n" \
    "function controls(){\n" \
    " var service=d.querySelector('[name=service]'),note=d.getElementById('serviceNote'),server=d.querySelector('[name=webtv_server]'),addr=d.querySelector('[name=webtv_addr]'),agree=d.querySelector('[name=diag_auto]');\n" \
    " if(service&&note)note.hidden=service.value!=='webtv';\n" \
    " if(server&&addr)addr.parentNode.parentNode.hidden=server.value!=='other';\n" \
    " if(agree)d.getElementById('summary').textContent=agree.checked===agree.defaultChecked?(agree.checked?'Enabled for future failed calls.':'Automatic reporting is off.'):agree.checked?'Save to enable reports for future failed calls.':'Save to stop future reports and cancel queued uploads.';\n" \
    " accounts();routes();\n" \
    "}\n" \
    "if(d.querySelector&&d.addEventListener){\n" \
    " var here=location.pathname;\n" \
    " if(/^\\/(port2|modem2|line2|dreamcast2)$/.test(here)){\n" \
    "  var back=d.querySelectorAll('header a[href^=\"/theme\"]');\n" \
    "  for(var j=0;j<back.length;j++)back[j].href=back[j].href.split('&r=')[0]+'&r='+here;\n" \
    "  d.querySelector('.rf').href=here;\n" \
    " }\n" \
    " panes();controls();\n" \
    " window.addEventListener('hashchange',panes);\n" \
    " d.addEventListener('change',controls);\n" \
    " d.addEventListener('reset',function(e){\n" \
    "  if(e.target.querySelector('#urows,#srows')){e.preventDefault();location.reload();}\n" \
    "  else setTimeout(controls,0);\n" \
    " });\n" \
    " if(window.DataView&&window.XMLHttpRequest)thumbs();\n" \
    "}\n" \
    "function again(){\n" \
    " setTimeout(function(){\n" \
    "  if(!d.getElementById('calls')&&!d.getElementById('statusDetails'))return;\n" \
    "  if(pop)again();else window.location.reload();\n" \
    " },d.getElementById('statusDetails')?5000:15000);\n" \
    "}\n" \
    "again();\n" \
    "})();\n"

#define PAGE_ALONE_END "</main></div><footer>" PAGE_NAME " &middot; v90d " V90D_VERSION "</footer></div></body></html>\n"

#define PAGE_END \
    "</main></div>\n<footer><span>" PAGE_NAME " &middot; v90d " V90D_VERSION "</span><a href=\"/logout\">Logout</a></footer></div>\n</body></html>\n"

#endif
