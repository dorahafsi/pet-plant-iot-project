#pragma once

const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Plant Pet</title>
<style>body{font-family:sans-serif;max-width:640px;margin:20px auto;padding:0 10px}
table{border-collapse:collapse;width:100%}td,th{border:1px solid #ccc;padding:4px;font-size:13px}
input{width:80px}</style></head><body>
<h2>Plant Pet</h2>
<h3>Now: <span id="mood">-</span></h3><p id="vals"></p>
<h3>Config</h3>
<form id="f">
Soil min % <input name="soilMin"><br>Temp max C <input name="tempMax"><br>
Light min % <input name="lightMin"><br>Interval min <input name="intervalMin"><br><br>
<button>Save</button> <span id="msg"></span></form>
<h3>History (newest first)</h3>
<table id="h"><tr><th>time</th><th>soil</th><th>T</th><th>H</th><th>light</th><th>mood</th></tr></table>
<script>
async function load(){
    let s=await (await fetch('/api/status')).json();
    mood.textContent=s.mood;
    vals.textContent='soil '+s.soil+'% | '+s.temp+' C | hum '+s.hum+'% | light '+s.light+'%';
    let c=await (await fetch('/api/config')).json();
    for(let k in c) f.elements[k].value=c[k];
    let t=(await (await fetch('/api/history')).text()).trim();
    while(h.rows.length>1) h.deleteRow(1);
    if(t) t.split('\n').reverse().forEach(l=>{let c=l.split(',');
    c[0]=(+c[0]>1.7e9)?new Date(c[0]*1000).toLocaleString():'(no time) '+c[0];
    h.insertAdjacentHTML('beforeend','<tr><td>'+c.join('</td><td>')+'</td></tr>');});
}
f.onsubmit=async e=>{e.preventDefault();
    let r=await fetch('/api/config',{method:'POST',body:new URLSearchParams(new FormData(f))});
    msg.textContent=await r.text();};
load();
</script></body></html>
)rawliteral";