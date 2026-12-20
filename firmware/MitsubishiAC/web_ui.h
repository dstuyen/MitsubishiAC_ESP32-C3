/*
  web_ui.h – Static CSS and JavaScript of the web UI served by MitsubishiAC.ino.
  The HTML itself is generated in MitsubishiAC.ino (handleRoot / handleChart),
  because it contains live values from the air conditioner.

  Heading colors follow the AC state via the <body> class:
    on  = AC running   -> green headings
    off = AC off       -> black headings
    na  = no connection to the AC -> grey headings
*/
#pragma once

static const char CSS[] = R"CSS(
body{font-family:sans-serif;max-width:480px;margin:auto;padding:12px;background:#f4f6f8;color:#222}
.c{background:#fff;border-radius:10px;padding:12px 16px;margin:10px 0;box-shadow:0 1px 3px #0002}
.t{font-size:18px;font-weight:bold;margin:4px 0 8px;color:#000}
body.on .t{color:#2e7d32}
body.na .t{color:#888}
summary{cursor:pointer;padding:2px 0}
summary .t{display:inline}
td{padding:3px 6px 3px 0;vertical-align:top}
input,select,button{font-size:16px;padding:5px;margin:3px 0}
button{background:#1565c0;color:#fff;border:0;border-radius:6px;padding:10px 16px}
button.bon{background:#2e7d32}button.boff{background:#c62828}button:disabled{background:#9e9e9e}
.btns{display:flex;justify-content:space-between;margin:10px 0}
.big{font-size:26px;font-weight:bold}
.warn{color:#e65100}.err{color:#c62828}
.log,.hex{font-family:monospace;font-size:12px;white-space:pre-wrap;word-break:break-all}
small,.q{color:#666;font-size:12px}
hr{border:0;border-top:1px solid #ddd;margin:12px 0}
img{width:100%;height:auto}
)CSS";

// Expects a global "var lock=<seconds>;" to be emitted before this script.
//  - Refreshes the status card every 15 s via /status (no full page reload)
//  - Counts down the 3-minute "power on" lock (compressor protection)
//  - Reloads the 24 h chart image every 5 minutes
static const char JS[] = R"JS(
function g(i){return document.getElementById(i)}
function setLock(){var b=g('bon');if(!b)return;
 if(lock>0){b.disabled=true;b.textContent='Bật (khóa '+lock+'s)';}else{b.disabled=false;b.textContent='Bật';}}
function upd(){fetch('/status').then(function(r){return r.json()}).then(function(s){
 document.body.className=s.st;document.title=s.title;
 ['big','mode','room','freq','err','upd','now','tmr','note'].forEach(function(k){var e=g(k);if(e)e.innerHTML=s[k];});
 lock=s.lock;setLock();}).catch(function(e){});}
setInterval(function(){if(lock>0){lock--;setLock();}},1000);
setInterval(upd,15000);
setInterval(function(){var c=g('chart');if(c)c.src='/chart.svg?t='+Date.now();},300000);
setLock();
)JS";
