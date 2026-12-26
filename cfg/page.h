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

/* The style sheet, served at /ui.css. Neither it nor PAGE_JS is kept in the
 * daemon as text: the build gzips both into page_gz.h (mkpagegz.sh) and
 * httpd.c serves those octets, so that only a third of their size is RAM. */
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
    ".form small,#dcp small,[data-form]+small{display:block;margin-top:4px}" \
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
    "main .rail form section>table tr>th:only-of-type,#dcp th{width:29%;vertical-align:top;padding-top:10px}" \
    "main .rail form .wide>table tr>th:only-of-type{width:40%;vertical-align:middle;padding-top:7px}" \
    ".statusgrid section>table tr>th:only-of-type{width:47%;padding:6px 9px}" \
    "input[type=submit],input[type=button],input[type=reset]{cursor:pointer;font-size:12px;padding:8px 16px;font-weight:bold;letter-spacing:.25px;border-radius:2px}" \
    "input[type=submit]:not(.secondary),input[type=button]:not(.no){background:#075c84;color:white;border-color:#064466}" \
    "form.hup{float:right;margin:-2px 0 -2px 10px}.hup input[type]{padding:3px 10px;font-size:11px;line-height:12px;background:none;color:var(--warning);border:1px solid}" \
    ".hup input:hover,.hup input:focus,.pop input.hup{background:var(--warning);color:var(--paper);border-color:var(--warning)}.pop>.muted,.pop .actions{margin:12px 15px}.pop section{border-width:0 0 1px;margin:0}" \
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
    ".pop .tabs a[aria-selected=true]{background:#0c4c66!important;color:white;border-color:var(--gold)!important}" \
    ".sendnote{padding:9px 14px;overflow-wrap:anywhere}" \
    ".thumb{width:fit-content}" \
    ".thumb canvas{pointer-events:none}" \
    ".pop .pic{overflow:auto}" \
    ".log{max-height:70vh;overflow:auto}" \
    "summary{cursor:pointer;color:var(--link)}" \
    "details{margin-top:14px}" \
    ".mm{color:var(--mut);margin-left:10px;white-space:nowrap}.mm:empty{display:none}" \
    ".lgd{display:flex;flex-wrap:wrap;gap:4px 16px;margin:0;padding:7px 9px;font-size:11.5px}.lgd i{display:inline-block;width:14px;height:4px;margin-right:6px;vertical-align:middle}" \
    "#spectrum canvas{display:block;width:100%;height:auto;cursor:pointer}.snr{margin-top:9px}.snr td,.snr th{padding:5px 7px;text-align:right;overflow-wrap:normal}.snr th,#v-level,#v-snr{white-space:nowrap}" \
    ".dw{position:relative;display:inline-block}.c .db{padding:4px 7px;border:0;background:none;line-height:1;cursor:pointer}" \
    ".dot{display:inline-block;width:10px;height:10px;border-radius:50%;vertical-align:middle;border:1px solid var(--mut)}.dot.good{background:#35af5a}.dot.fair{background:var(--gold)}.dot.poor{background:#d2401f}" \
    ".tip{display:none;position:absolute;z-index:4;top:26px;width:280px;background:var(--paper);color:var(--ink);border:1px solid var(--edge);box-shadow:0 3px 12px #00142255;font-size:12px;font-weight:normal;white-space:normal}.open .tip,.tip>*{display:block}" \
    ".tt{background:#345364;color:white;padding:7px 11px;font-size:13px}.tx{padding:9px 11px 0}.tx:empty{display:none}.lim{padding:5px 11px;border-top:1px solid var(--border)}.tx+.lim{margin-top:9px}.lim .dot{margin-right:8px}.lim b{display:inline-block;width:3.2em}.lim.cur{background:var(--pale);box-shadow:inset 4px 0 var(--gold)}" \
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
extern int page_auto_reports, page_full_recording;
extern int page_theme;
/* a mark of what /ui.css and /ui.js serve (their gzip octets) for their
 * addresses (?v=), so a browser that keeps them fetches changed ones at
 * once; set by httpd_init, empty: the version stands in */
extern char page_mark[9];
/* The frame, laid out as a router's set-up pages: the name, the firmware
 * and the model at the top; a row of tabs, one per section; down the left
 * the lamps, the lines at a glance and the pages of this section, then
 * Refresh. A tab leads to its section's first page, so every page is two
 * links away with no script and no hover. In pagetop.c, which every
 * program that includes this header links (built with that program's
 * V90D_VERSION). */
void page_top(sbuf_t *b, const char *title, const char *head, int active, const char *alone);
/* the help column beside a page's form: page_help opens it with the text,
 * PAGE_HELP_END closes it; page_rail does both (in pagetop.c too) */
void page_help(sbuf_t *b, const char *help);
#define PAGE_HELP_END "</div></section><div>"
void page_rail(sbuf_t *b, const char *help);

#define PAGE_RAIL_END "</div></div>"

/* The pages' one script, served at /ui.js (the policy allows script from
 * the box only, none inline). It does six things, and without it every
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
 *   window has three tabs (role tab and tabpanel, Enter, Space and the arrow
 *   keys): "Log", shown first, holds the text; "Start-up picture" the
 *   call's start-up picture, fetched when the window opens: /calls/spec
 *   with the link's query, drawn on a canvas the panel's height (the
 *   text's), with the events and outgoing of /calls/log.json as markers
 *   and strip names, or a line saying there is none (404, or nothing in
 *   it) or that it could not be read; "Line response", for a call that has
 *   it, the graph of the report and spectrum of the same reply, as in the
 *   live graph's window. Copy and Close are under all; Copy
 *   copies the text alone from any tab (the text's panel, when not
 *   shown, is put off the screen, so that it can still be selected);
 * - a link marked data-form (the Dreamcast Now profile's Edit profile)
 *   opens a window of the same kind with the form of the page it leads to
 *   (its form id=dcp), Close and Esc, Tab round inside; Save posts it
 *   from the window, which then shows the page that comes back (saved, or
 *   why not) and Cancel closes it. When that page cannot be had (no such
 *   form in the answer: a login that has ended) the link is followed;
 * - the page of calls (id="calls") is read again every 15 s, but not while
 *   such a window is open (without script the page does it itself);
 * - the status page (id="statusDetails") is read every 5 s and its cells are
 *   changed in place; the page itself is loaded again when a line's state
 *   or call is another, once no window is open and the focus is not in the
 *   line's details;
 * - during a call (data-live, the port) /live.json is read once a second
 *   while the page is visible: the cells v-KEY and m-KEY, the ratings' dots
 *   r-KEY, each a button that opens a popup with the limits, and the graph
 *   (id="spectrum"), whose Enlarge button opens it in a window with the sent
 *   signal, the range since the window was opened, and the table of tones. */
#define PAGE_JS \
    "(function(){\n" \
    "var d=document,pop=null,from=null,ask=0,graph=null,last=null,timer=0,rates=['good','fair','poor'],box=d.getElementById('statusDetails');\n" \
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
    " ask++;graph=null;\n" \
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
    " var l=make('div','tabs','',w),tb=[make('a','','Log',l),make('a','','Start-up picture',l),make('a','','Line response',l)],\n" \
    "  pn=[make('div','','',w),make('div','pic','',w),make('div','pic','',w)],i,\n" \
    "  t=make('textarea','','',pn[0]);t.readOnly=true;t.setAttribute('wrap','off');t.value=text;\n" \
    " if(!q){tb[0].hidden=true;t.style.height='0';t.style.height='min(75vh,'+(t.scrollHeight+t.offsetHeight-t.clientHeight)+'px)';}\n" \
    " var p=make('p','bottom','',w),s=make('span','','',p),c=make('button','copy','Copy log',l),settings;\n" \
    " l.setAttribute('role','tablist');l.setAttribute('aria-label','Call log');\n" \
    " for(i=0;i<3;i++){\n" \
    "  tb[i].id='ct'+i;tb[i].tabIndex=0;tb[i].setAttribute('role','tab');tb[i].setAttribute('aria-controls','cp'+i);\n" \
    "  pn[i].id='cp'+i;pn[i].setAttribute('role','tabpanel');pn[i].setAttribute('aria-labelledby','ct'+i);\n" \
    "  tb[i].onclick=go(i);\n" \
    " }\n" \
    " pn[1].tabIndex=pn[2].tabIndex=0;\n" \
    " function go(k){return function(e){e=e||window.event;if(e.preventDefault)e.preventDefault();pick(k);};}\n" \
    " function pick(k){\n" \
    "  for(i=0;i<3;i++)tb[i].setAttribute('aria-selected',i===k?'true':'false');\n" \
    "  pn[0].className=k?'off':'';pn[0].setAttribute('aria-hidden',k?'true':'false');\n" \
    "  pn[1].hidden=k!==1;pn[2].hidden=k!==2;\n" \
    "  pop.at=k;c.hidden=!!k;pop.stops=q?[x,tb[0],tb[1]]:[x];if(!tb[2].hidden)pop.stops.push(tb[2]);if(!k)pop.stops.push(c);pop.stops.push(k?pn[k]:t);if(download&&!download.hidden)pop.stops.push(download);if(settings)pop.stops.push(settings);if(send&&!send.disabled)pop.stops.push(send);\n" \
    " }\n" \
    " l.onkeydown=function(e){\n" \
    "  e=e||window.event;var k=e.keyCode,j=Math.max(0,tb.indexOf(e.target)),n=tb[2].hidden?2:3;\n" \
    "  if(k===13||k===32)pick(j);\n" \
    "  else if(q&&(k===35||k===36||k===37||k===39)){j=k===36?0:k===35?n-1:(j+(k===39?1:n-1))%n;pick(j);tb[j].focus();}\n" \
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
    " var dialog=pop,send,note,download,full,waiting=false;\n" \
    " function recording(dest){\n" \
    "  if(dialog!==pop)return;\n" \
    "  var r=new XMLHttpRequest();\n" \
    "  r.open(dest?'POST':'GET','/calls/recording?'+q,true);\n" \
    "  if(dest&&full){if(!window.confirm('Send this recording, diagnostics, logs and device ID to '+dest+'? Passwords and private session traffic may be recoverable. Only authorized ISP operators can review it. It expires after 24 hours. Confirm you have permission from everyone on the call.'))return;r.setRequestHeader('X-Full-Call-Consent','1');}\n" \
    "  if(dest){send.disabled=true;r.setRequestHeader('X-Send-Recording',dest);}\n" \
    "  r.onloadend=function(){\n" \
    "   if(dialog!==pop)return;\n" \
    "   var msg=r.responseText||'',ok=r.status===200&&/^text\\/plain/.test(r.getResponseHeader('Content-Type')||'');\n" \
    "   full=ok&&r.getResponseHeader('X-Full-Call');\n" \
    "   if(full){if(!download){download=make('a','','',p);download.href='/calls/audio?'+q;}download.textContent='Download '+(full==='truncated'?'truncated':'full')+' call ('+((+r.getResponseHeader('X-Capture-Bytes')-8)/24000).toFixed(2)+' s)';}\n" \
    "   if(download)download.hidden=!full;\n" \
    "   if(!ok&&!note)return;\n" \
    "   if(!note){note=make('span','sendnote','',p);settings=make('a','','Diagnostics settings',p);settings.href='/diagnostics';note.setAttribute('role','status');}\n" \
    "   if(!ok)msg=r.status===404?'Recording no longer available.':'Could not check upload. Reopen the call log.';\n" \
    "   if(ok&&msg.indexOf('https://')===0){\n" \
    "    if(!send){send=button('Send once',p);send.title='Send recording';}\n" \
    "    send.disabled=false;send.onclick=function(){recording(msg);};\n" \
    "    note.textContent=full?'Manual upload only. Audio can expose passwords and private traffic.':(waiting?'Upload failed. Try again. ':'')+'Send start-up and retrain audio, redacted call and system logs, modem diagnostics and device ID to '+msg;\n" \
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
    " tb[1].hidden=!q;tb[2].hidden=true;\n" \
    " if(q&&window.DataView)pic(pn[1],q,ask,function(r,u){response(pn[2],r,u);tb[2].hidden=false;pick(pop.at);});\n" \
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
    "function pic(s,q,me,got){\n" \
    " var f=new XMLHttpRequest(),j=new XMLHttpRequest(),n=0;\n" \
    " function done(){\n" \
    "  if(++n<2||me!==ask)return;\n" \
    "  var p=[],u=decode(f,p),i,e,ev=[],out=false;\n" \
    "  if(j.status===200)try{\n" \
    "   e=JSON.parse(j.responseText);out=e.outgoing===true;i=e.report&&e.report.last.response_db;if(i&&!i.some(function(v){return v!==null;}))i=null;if(i||e.spectrum)got(i,e.spectrum);e=e.events||[];\n" \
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
    "function sure(e,b){\n" \
    " e.preventDefault();close();from=b;\n" \
    " pop=make('div','ov','',d.body);\n" \
    " var w=make('div','pop','',pop),p,y,n;w.style.cssText='width:auto;overflow:visible';w.setAttribute('role','alertdialog');w.setAttribute('aria-modal','true');\n" \
    " w.setAttribute('aria-label',make('h2','','Are you sure you want to hang up?',w).textContent);\n" \
    " var r=b.closest&&b.closest('tr');make('p','muted',b.title.slice(8)+(r?', '+r.cells[2].textContent:''),w);\n" \
    " p=make('p','bottom','',w);p.style.justifyContent='flex-end';y=button('Yes',p);y.className='hup';n=button('No',p);n.className='no secondary';\n" \
    " y.onclick=function(){y.disabled=true;b.form.submit();};n.onclick=close;\n" \
    " pop.onclick=function(e){if((e||window.event).target===pop)close();};\n" \
    " pop.stops=[y,n];n.focus();\n" \
    "}\n" \
    "function form(e,a){\n" \
    " if(!window.DOMParser||!window.XMLHttpRequest||e.button||e.ctrlKey||e.metaKey||e.shiftKey||e.altKey)return;\n" \
    " e.preventDefault();close();from=a;\n" \
    " pop=make('div','ov','',d.body);\n" \
    " var w=make('div','pop','',pop),dialog=pop;w.style.cssText='width:min(640px,96vw);overflow-x:hidden';w.setAttribute('role','dialog');w.setAttribute('aria-modal','true');w.setAttribute('aria-label','Dreamcast Now profile');\n" \
    " function shut(){var x=make('button','','Close',w.getElementsByTagName('h2')[0]);x.onclick=close;return x;}\n" \
    " function go(body){\n" \
    "  var r=new XMLHttpRequest();\n" \
    "  r.onreadystatechange=function(){\n" \
    "   if(r.readyState!==4||dialog!==pop)return;\n" \
    "   var s=new DOMParser().parseFromString(r.responseText,'text/html').getElementById('dcp'),f;\n" \
    "   if(!s){window.location.href=a.href;return;}\n" \
    "   w.innerHTML=s.outerHTML;shut();\n" \
    "   f=w.getElementsByTagName('form')[0];\n" \
    "   f.querySelector('.cancel').onclick=function(e){e.preventDefault();close();};\n" \
    "   f.onsubmit=function(e){e.preventDefault();var b=f.querySelector('[type=submit]');b.disabled=true;b.value='Saving...';\n" \
    "    go('user='+encodeURIComponent(f.user.value)+'&email='+encodeURIComponent(f.email.value));};\n" \
    "   pop.stops=w.querySelectorAll('button,input,a');f.user.focus();\n" \
    "  };\n" \
    "  r.open(body?'POST':'GET',a.href,true);\n" \
    "  if(body)r.setRequestHeader('Content-Type','application/x-www-form-urlencoded');\n" \
    "  r.send(body||null);\n" \
    " }\n" \
    " make('h2','','Dreamcast Now profile',w);pop.stops=[shut()];pop.stops[0].focus();\n" \
    " make('p','muted','Reading the profile from dreamcast.online...',w);\n" \
    " pop.onclick=function(e){if((e||window.event).target===pop)close();};\n" \
    " go();\n" \
    "}\n" \
    "function open(e,a){\n" \
    " if(a.getAttribute('data-pop')===null||!window.XMLHttpRequest)return;\n" \
    " if(e.button||e.ctrlKey||e.metaKey||e.shiftKey||e.altKey)return;\n" \
    " e.preventDefault();from=a;\n" \
    " var r=new XMLHttpRequest(),mine=++ask;\n" \
    " r.onreadystatechange=function(){\n" \
    "  if(r.readyState!==4||mine!==ask)return;\n" \
    "  if(r.status===200&&/^text\\/plain/.test(r.getResponseHeader('Content-Type')||''))show(r.responseText,a.href.indexOf('/live')<0?a.href.split('?')[1]:'',a.className==='thumb');\n" \
    "  else window.location.href=a.href;\n" \
    " };\n" \
    " r.open('GET',a.href,true);r.send();\n" \
    "}\n" \
    "if(d.addEventListener){\n" \
    " d.addEventListener('click',function(e){\n" \
    "  var b=e.target,o,q;if(!b||!b.getAttribute)return;\n" \
    "  q=b.closest&&b.closest('.dw');\n" \
    "  if(!q||b.closest('.db')){o=shut();if(q&&o!==q)tip(q);}\n" \
    "  if(q)return;\n" \
    "  if(b.parentNode.id==='spectrum'&&b.tagName==='CANVAS')b=b.parentNode.querySelector('button');\n" \
    "  if(b.className==='enlarge')big(b);\n" \
    "  else if(b.tagName==='A'){if(b.getAttribute('data-form')!==null)form(e,b);else open(e,b);}else if(b.type==='submit'&&b.form&&b.form.getAttribute('action')==='/hangup')sure(e,b);else add(e,b);\n" \
    " },false);\n" \
    " d.addEventListener('keydown',function(e){\n" \
    "  if(e.keyCode===27){if(!shut())close();}else if(e.keyCode===9&&pop)tab(e);\n" \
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
    " var dc=d.querySelector('[name=dreamcast_server]');\n" \
    " if(dc)['dreamcast_host','dreamcast_port'].forEach(function(n){var f=d.querySelector('[name='+n+']');f.disabled=f.parentNode.parentNode.hidden=dc.value!=='other';});\n" \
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
    " d.addEventListener('change',function(e){var f=e.target;if(f.checked&&(f.name==='diag_full'||f.name==='diag_auto'))f.form.elements[f.name==='diag_full'?'diag_auto':'diag_full'].checked=false;controls();});\n" \
    " d.addEventListener('reset',function(e){\n" \
    "  if(e.target.querySelector('#urows,#srows')){e.preventDefault();location.reload();}\n" \
    "  else setTimeout(controls,0);\n" \
    " });\n" \
    " if(window.DataView&&window.XMLHttpRequest)thumbs();\n" \
    "}\n" \
    "function plot(c,j,o){\n" \
    " var g=c.getContext&&c.getContext('2d'),W=c.width,H=c.height,L=34,R=W-8,T=9,B=H-20,i,ref,named=o&&W>700&&j.resp,rx=hex(j.rx),tx=o&&hex(j.tx),lo,hi;\n" \
    " if(!g)return;\n" \
    " function X(f){return L+(R-L)*f/4000;}\n" \
    " function Y(v){return T+(B-T)*Math.min(40,Math.max(0,-v))/40;}\n" \
    " function most(a){return Math.max.apply(null,a.filter(function(){return true;}));}\n" \
    " function at(a){\n" \
    "  for(var q=[],k=0,b,s,n;k<25;k++)if(!j.resp||j.resp[k]!==null){\n" \
    "   for(b=s=n=0;b<64;b++)if(Math.abs(62.5*b+15.6-150*k-150)<75){s+=Math.pow(10,a[b]/20);n++;}\n" \
    "   q[k]=20*Math.log(s/n)/Math.LN10;\n" \
    "  }\n" \
    "  return q;\n" \
    " }\n" \
    " function curve(a,top,color,width,dash){\n" \
    "  g.beginPath();g.strokeStyle=color;g.lineWidth=width;g.setLineDash(dash);\n" \
    "  a.forEach(function(v,i){g.lineTo(X(150*i+150),Y((v-top)/2));});\n" \
    "  g.stroke();g.setLineDash([]);\n" \
    " }\n" \
    " g.fillStyle='#10161b';g.fillRect(0,0,W,H);g.font=(o?13:11)+'px Arial,sans-serif';g.fillStyle='#b9c7d0';\n" \
    " for(i=0;i<=4;i++){\n" \
    "  g.textAlign='right';g.fillText(-10*i,L-5,Y(-10*i)+4);\n" \
    "  g.textAlign=i===4?'right':'center';if(!named||i%4===0)g.fillText(named&&i?'Hz':1000*i+(i===4?' Hz':''),X(1000*i),H-6);\n" \
    "  g.fillRect(L,Math.round(Y(-10*i)),R-L,.3);\n" \
    " }\n" \
    " if(j.resp){\n" \
    "  g.textAlign='center';if(named)g.font='10px Arial,sans-serif';\n" \
    "  for(i=0;i<25;i++)if(j.resp[i]!==null){g.fillRect(Math.round(X(150*i+150)),T,.4,B-T+4);if(named)g.fillText(150*i+150,X(150*i+150),H-6);}\n" \
    " }\n" \
    " if(rx){\n" \
    "  if(o){\n" \
    "   if(j.lo){o.lo=hex(j.lo);o.hi=hex(j.hi);}\n" \
    "   for(i=0;i<64;i++){o.lo[i]=Math.min(o.lo[i],rx[i]);o.hi[i]=Math.max(o.hi[i],rx[i]);}\n" \
    "   lo=at(o.lo);hi=at(o.hi);ref=most(hi);\n" \
    "   g.beginPath();g.fillStyle='#2b5a70';\n" \
    "   hi.forEach(function(v,i){g.lineTo(X(150*i+150),Y((v-ref)/2));});\n" \
    "   for(i=24;i>=0;i--)if(lo[i]!==undefined)g.lineTo(X(150*i+150),Y((lo[i]-ref)/2));\n" \
    "   g.fill();\n" \
    "  }\n" \
    "  rx=at(rx);if(!o)ref=most(rx);\n" \
    "  if(tx){tx=at(tx);curve(tx,most(tx),'#9aa9b3',1.5,[5,4]);}\n" \
    "  curve(rx,ref,'#6cc5ea',o?2:1.5,[]);\n" \
    " }\n" \
    " if(j.resp){\n" \
    "  g.beginPath();g.strokeStyle=g.fillStyle='#ffb43a';g.lineWidth=2;\n" \
    "  for(i=0;i<25;i++)if(j.resp[i]!==null)g.lineTo(X(150*i+150),Y(j.resp[i]/10));\n" \
    "  g.stroke();\n" \
    "  for(i=0;i<25;i++)if(j.resp[i]!==null)g.fillRect(X(150*i+150)-3,Y(j.resp[i]/10)-3,6,6);\n" \
    " }\n" \
    "}\n" \
    "function legend(p,k){\n" \
    " var t=make('p','lgd','',p);\n" \
    " k.forEach(function(k){var s=make('span','','',t);make('i','','',s).style.background='#'+k[0];s.appendChild(d.createTextNode(k[1]));});\n" \
    "}\n" \
    "function response(s,r,u){\n" \
    " var c=make('canvas','','',s),n=window.innerWidth<700,t,h,v,i,k=[];\n" \
    " c.width=n?460:900;c.height=n?280:360;c.setAttribute('role','img');c.setAttribute('aria-label','Line response and spectrum of the call');\n" \
    " plot(c,{resp:r&&r.map(function(x){return x===null?null:x*10;}),rx:u&&u.rx_avg,tx:u&&u.tx,lo:u&&u.rx_min,hi:u&&u.rx_max},{});\n" \
    " if(u)k=[['6cc5ea','Modem\\'s signal, average of the call'],['2b5a70','Its lowest to highest']];\n" \
    " if(r)k.push(['ffb43a','Line response, last measured']);\n" \
    " if(u)k.push(['9aa9b3','Sent signal, last']);\n" \
    " legend(s,k);\n" \
    " make('small','','Decibels below the strongest point of each curve, at the measured frequencies. The signals are averaged over 150 Hz.',s);\n" \
    " if(!r)return;\n" \
    " t=make('table','snr','',make('div','scroll','',s));h=t.insertRow(-1);v=t.insertRow(-1);\n" \
    " make('th','','Hz',h);make('th','','dB',v);\n" \
    " for(i=0;i<25;i++)if(r[i]!==null){make('th','',String(150*i+150),h);make('td','',r[i].toFixed(1),v);}\n" \
    "}\n" \
    "function hex(s){\n" \
    " if(!s)return null;\n" \
    " for(var a=[],i=0;i<64;i++)a[i]=parseInt(s.substr(2*i,2),16);\n" \
    " return a;\n" \
    "}\n" \
    "function big(b){\n" \
    " close();from=b;\n" \
    " pop=make('div','ov','',d.body);\n" \
    " var w=make('div','pop','',pop),h=make('h2','',b.parentNode.firstChild.data,w),x=make('button','','Close',h),p,i,t,o;\n" \
    " w.setAttribute('role','dialog');w.setAttribute('aria-modal','true');w.setAttribute('aria-label','Spectrum');\n" \
    " x.onclick=close;pop.onclick=function(e){if(e.target===pop)close();};\n" \
    " p=make('div','pic','',w);o=graph={c:make('canvas','','',p),lo:[],hi:[]};\n" \
    " o.c.width=window.innerWidth<700?460:900;o.c.height=o.c.width===460?280:360;for(i=0;i<64;i++){o.lo[i]=255;o.hi[i]=0;}\n" \
    " legend(p,[['6cc5ea','Modem\\'s signal now'],['2b5a70','Its lowest to highest since this window opened'],['ffb43a','Line response, last measured'],['9aa9b3','Sent signal']]);\n" \
    " make('small','','Decibels below the strongest point of each curve, by frequency. The moving curves are the signals of the modems. The orange curve is the line, measured with test tones in the start-up or the last retrain.',p);\n" \
    " o.t=make('table','snr','',make('div','scroll','',p));\n" \
    " pop.stops=[x];x.focus();if(last)redraw();\n" \
    "}\n" \
    "function redraw(){\n" \
    " var s=d.getElementById('spectrum'),i,o=graph,j=last,rows,k;\n" \
    " s.hidden=!j.resp&&!j.rx;if(!s.hidden)plot(s.querySelector('canvas'),j,null);\n" \
    " if(!o)return;\n" \
    " plot(o.c,j,o);\n" \
    " k=j.resp?String(j.resp)+j.snr:'';if(k===o.k||!j.snr)return;\n" \
    " o.k=k;o.t.innerHTML='';rows=['Hz','dB','SNR'].map(function(n){var r=o.t.insertRow(-1);make('th','',n,r);return r;});\n" \
    " for(i=0;i<25;i++)if(j.resp[i]!==null){\n" \
    "  make('th','',String(150*i+150),rows[0]);make('td','',(j.resp[i]/10).toFixed(1),rows[1]);\n" \
    "  make('td','',j.snr[i]===null?'-':(j.snr[i]/10).toFixed(0),rows[2]);\n" \
    " }\n" \
    "}\n" \
    "function put(id,text){\n" \
    " var e=d.getElementById(id);\n" \
    " if(e&&e.textContent!==text)e.textContent=text;\n" \
    " return e;\n" \
    "}\n" \
    "function shut(){\n" \
    " var o=d.querySelector('.dw.open');\n" \
    " if(o){o.className='dw';o.firstChild.setAttribute('aria-expanded','false');}\n" \
    " return o;\n" \
    "}\n" \
    "function tip(w){\n" \
    " var t=w.lastChild,r;\n" \
    " w.className='dw open';w.firstChild.setAttribute('aria-expanded','true');t.style.left='0';t.style.top='';\n" \
    " r=t.getBoundingClientRect();if(r.bottom>d.documentElement.clientHeight-8)t.style.top=(r.top>r.height+34?-r.height-2:26+Math.max(8-r.top,d.documentElement.clientHeight-8-r.bottom))+'px';\n" \
    " t.style.left=Math.max(8-r.left,Math.min(-90,d.documentElement.clientWidth-8-r.right))+'px';\n" \
    "}\n" \
    "function rate(j){\n" \
    " [].forEach.call(d.querySelectorAll('.dw'),function(w){\n" \
    "  var k=w.id.slice(2),n=j.r[k]||'',b=w.firstChild,t=w.lastChild,p=w.getAttribute('data-t').split('|'),q=[],s=w.getAttribute('data-l')+': '+n,i,x;\n" \
    "  if(!b){\n" \
    "   b=make('button','db','',w);b.type='button';b.setAttribute('aria-expanded','false');make('i','','',b);\n" \
    "   t=make('span','tip','',w);t.setAttribute('role','note');make('b','tt','',t);make('span','tx',p[0],t);\n" \
    "   if(k==='line')make('span','tx','',t).id='why';\n" \
    "   for(i=1;i<4;i++)if(p[i]){x=make('span','lim','',t);make('i','dot '+rates[i-1],'',x);make('b','',rates[i-1].charAt(0).toUpperCase()+rates[i-1].slice(1),x);make('span','',p[i],x);}\n" \
    "  }\n" \
    "  if(k==='snr')p=(p[0]+'|'+j.l).split('|');\n" \
    "  if(!n&&w.className!=='dw')shut();\n" \
    "  w.hidden=!n;q=t.querySelectorAll('.lim');\n" \
    "  for(i=0;i<q.length;i++){\n" \
    "   x=rates[i]===n?'lim cur':'lim';if(q[i].className!==x)q[i].className=x;\n" \
    "   if(q[i].lastChild.textContent!==p[i+1])q[i].lastChild.textContent=p[i+1];\n" \
    "  }\n" \
    "  if(t.firstChild.textContent===s)return;\n" \
    "  t.firstChild.textContent=s;b.setAttribute('aria-label',s+', show limits');b.firstChild.className='dot '+n;\n" \
    " });\n" \
    " var w=j.r.limit&&d.getElementById('r-'+j.r.limit);put('why',w?'Held down now by: '+w.getAttribute('data-l')+'.':'');put('cause',w?w.getAttribute('data-l')+': '+j.r[j.r.limit]:'');\n" \
    "}\n" \
    "function live(){\n" \
    " var r=new XMLHttpRequest(),k,e,j=null;\n" \
    " if(d.hidden){setTimeout(live,1000);return;}\n" \
    " r.onloadend=function(){\n" \
    "  if(r.status===200)try{j=JSON.parse(r.responseText);}catch(x){}\n" \
    "  if(j){\n" \
    "   if(String(j.call)!==box.getAttribute('data-call')||j.line!==3){again(0);return;}\n" \
    "   for(k in j.v){e=put('v-'+k,j.v[k]);if(e)e.parentNode.parentNode.hidden=!j.v[k];}\n" \
    "   for(k in j.m)put('m-'+k,j.m[k]);\n" \
    "   rate(j);last=j;redraw();\n" \
    "  }\n" \
    "  setTimeout(live,j?1000:5000);\n" \
    " };\n" \
    " r.open('GET','/live.json?port='+box.getAttribute('data-live')+(graph?'&tx=1':''),true);r.timeout=8000;r.send();\n" \
    "}\n" \
    "function busy(){return pop||d.querySelector('.dw.open')||(box&&box.contains(d.activeElement));}\n" \
    "function reread(){\n" \
    " var r=new XMLHttpRequest();\n" \
    " if(d.hidden){again();return;}\n" \
    " r.onloadend=function(){\n" \
    "  var n=r.status===200&&new DOMParser().parseFromString(r.responseText,'text/html'),b=n&&n.getElementById('statusDetails'),q='td,.sl span,.lights,.statusgrid h2 span',i,x,y;\n" \
    "  if(!r.status){again();return;}\n" \
    "  x=d.querySelectorAll(q);y=n?n.querySelectorAll(q):[];\n" \
    "  if(!b||x.length!==y.length||b.getAttribute('data-live')!==box.getAttribute('data-live')||b.getAttribute('data-call')!==box.getAttribute('data-call')){\n" \
    "   if(busy())again();else window.location.reload();\n" \
    "   return;\n" \
    "  }\n" \
    "  for(i=0;i<x.length;i++)if(!x[i].querySelector('[id]')&&!x[i].contains(d.activeElement)&&x[i].innerHTML!==y[i].innerHTML)x[i].innerHTML=y[i].innerHTML;\n" \
    "  again();\n" \
    " };\n" \
    " r.open('GET',window.location.pathname,true);r.send();\n" \
    "}\n" \
    "function again(ms){\n" \
    " if(!box&&!d.getElementById('calls'))return;\n" \
    " clearTimeout(timer);\n" \
    " timer=setTimeout(function(){\n" \
    "  if(box&&window.DOMParser&&window.XMLHttpRequest)reread();\n" \
    "  else if(busy())again();else window.location.reload();\n" \
    " },ms===0?0:box?5000:15000);\n" \
    "}\n" \
    "again();\n" \
    "if(box&&box.getAttribute('data-live')&&window.XMLHttpRequest)live();\n" \
    "})();\n"

#define PAGE_ALONE_END "</main></div><footer>" PAGE_NAME " &middot; v90d " V90D_VERSION "</footer></div></body></html>\n"

#define PAGE_END \
    "</main></div>\n<footer><span>" PAGE_NAME " &middot; v90d " V90D_VERSION "</span><a href=\"/logout\">Logout</a></footer></div>\n</body></html>\n"

#endif
