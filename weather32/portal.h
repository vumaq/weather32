// Demo mode's settings page. The board runs its own open Wi-Fi network (PORTAL_SSID) and answers every
// web address with the page (so phones open it on joining), and keeps its Wi-Fi connection to the home
// network going as well when there is one, for the town search. Nothing listens outside demo mode.
//
//   GET  /                 the page
//   GET  /api/settings     everything but the Wi-Fi password (only whether one is saved)
//   POST /api/settings     change any of them (JSON); kept on the board
//   GET  /api/scan         nearby Wi-Fi networks (scanning takes a few seconds: ask again)
//   POST /api/wifi         {ssid, pass}: keep them and join
//   GET  /api/status       the Wi-Fi connection: none / connecting / connected / failed
//   GET  /api/places?q=    towns matching q (Open-Meteo's geocoding; needs the internet)
//   GET  /api/update       this version, and the latest release (checks GitHub when asked: ?check=1)
//   POST /api/update       install the latest release (then it restarts)
//   POST /api/restart      leave demo mode
#pragma once
#include <WebServer.h>
#include <DNSServer.h>
#include "zones.h"
#include "updater.h"

static const char *PORTAL_SSID = "weather32";
static const IPAddress PORTAL_IP(192, 168, 4, 1);

// in weather32.ino
void applySettings(bool forecastChanged);

namespace portal {

WebServer server(80);
DNSServer dns;
bool on = false;
volatile int joinState = 0;  // 0 none, 1 connecting, 2 connected, 3 failed
uint32_t joinSince = 0;

const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>weather32 settings</title>
<style>
:root{--bg:#0e1726;--card:#17233a;--line:#26354f;--text:#e8eef8;--dim:#9fb0c8;--acc:#5fa8ff;--ok:#5fd38d;--bad:#ff7a6e}
*{box-sizing:border-box}[hidden]{display:none!important}body{margin:0;font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text)}
main{max-width:560px;margin:0 auto;padding:16px 14px 96px}h1{font-size:22px;margin:6px 0 2px}p.sub{margin:0 0 14px;color:var(--dim)}
section{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:14px;margin:12px 0}
h2{font-size:15px;letter-spacing:.04em;text-transform:uppercase;color:var(--dim);margin:0 0 10px}
label{display:block;margin:10px 0 4px;color:var(--dim);font-size:14px}
input,select,button{font:inherit;color:inherit}input[type=text],input[type=password],input[type=number],select{width:100%;padding:10px;border-radius:10px;border:1px solid var(--line);background:#0f1a2d}
select{appearance:none;-webkit-appearance:none;padding-right:40px;background-image:url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='12' height='8'%3E%3Cpath d='M1 1l5 5 5-5' fill='none' stroke='%239fb0c8' stroke-width='2'/%3E%3C/svg%3E");background-repeat:no-repeat;background-position:right 14px center}
.row{display:flex;gap:10px}.row>*{flex:1}.seg{display:flex;border:1px solid var(--line);border-radius:10px;overflow:hidden}
.seg button{flex:1;padding:9px 0;border:0;background:#0f1a2d;color:var(--dim)}.seg button.on{background:var(--acc);color:#04111f;font-weight:600}
.btn{padding:10px 14px;border-radius:10px;border:0;background:var(--acc);color:#04111f;font-weight:600}.btn.ghost{background:transparent;border:1px solid var(--line);color:var(--text)}
.list{margin-top:8px;border:1px solid var(--line);border-radius:10px;overflow:hidden}.list div{padding:10px;border-bottom:1px solid var(--line);cursor:pointer;display:flex;justify-content:space-between}
.list div:last-child{border-bottom:0}.list div:hover{background:#1d2c47}.muted{color:var(--dim);font-size:14px}
.switch{display:flex;justify-content:space-between;align-items:center;margin:10px 0}.switch input{width:22px;height:22px}
input[type=range]{width:100%}.status{font-size:14px;margin-top:8px}.ok{color:var(--ok)}.bad{color:var(--bad)}
footer{position:fixed;left:0;right:0;bottom:0;background:#0b1320ee;border-top:1px solid var(--line);padding:12px 14px}
footer .in{max-width:560px;margin:0 auto;display:flex;gap:10px;align-items:center}footer .msg{flex:1;color:var(--dim);font-size:14px}
</style></head><body><main>
<h1>weather32</h1><p class="sub">Settings are kept on the board. Power it off and on again to leave demo mode.</p>

<section><h2>Show</h2>
<label for="demoPick">What the screen shows in demo mode</label>
<select id="demoPick"><option value="-1">All (a new one every 8 seconds)</option></select>
<p class="muted">Takes effect straight away. Not saved: demo mode always starts with all of them.</p>
</section>

<section><h2>Wi-Fi</h2>
<div id="wifiNow" class="muted"></div>
<div class="row" style="margin-top:10px"><button class="btn ghost" id="scanBtn" type="button">Find networks</button></div>
<div id="nets" class="list" hidden></div>
<label for="ssid">Network</label><input type="text" id="ssid" autocomplete="off" autocapitalize="none">
<label for="pass">Password</label><input type="password" id="pass" autocomplete="off" placeholder="Not shown once saved: type it again to change it">
<div class="row" style="margin-top:12px"><button class="btn" id="joinBtn" type="button">Save and connect</button></div>
<div id="joinMsg" class="status"></div>
</section>

<section><h2>Location</h2>
<div id="placeNow"></div><div id="tzNow" class="muted"></div>
<label for="q">Find a town</label>
<div class="row"><input type="text" id="q" placeholder="e.g. Christchurch"><button class="btn ghost" id="findBtn" type="button" style="flex:0 0 auto">Search</button></div>
<div id="placeMsg" class="status muted"></div><div id="places" class="list" hidden></div>
<details style="margin-top:10px"><summary class="muted">Latitude and longitude</summary>
<div class="row"><div><label for="lat">Latitude</label><input type="text" id="lat" inputmode="decimal"></div>
<div><label for="lon">Longitude</label><input type="text" id="lon" inputmode="decimal"></div></div></details>
</section>

<section><h2>Units</h2>
<label>Temperature</label><div class="seg" id="temp"><button type="button" data-v="0">°C</button><button type="button" data-v="1">°F</button></div>
<label>Wind</label><div class="seg" id="wind"><button type="button" data-v="0">km/h</button><button type="button" data-v="1">mph</button><button type="button" data-v="2">m/s</button><button type="button" data-v="3">knots</button></div>
</section>

<section><h2>Screen</h2>
<label for="dayBright">Brightness by day <span id="dayBrightV" class="muted"></span></label><input type="range" id="dayBright" min="10" max="255">
<label for="dimMode">Dim at night</label>
<select id="dimMode"><option value="0">Never</option><option value="1">Between these hours</option><option value="2">Sunset to sunrise</option></select>
<div class="row" id="hours"><div><label for="dimStart">From</label><select id="dimStart"></select></div><div><label for="dimEnd">Until</label><select id="dimEnd"></select></div></div>
<div id="dimOpts"><label for="nightBright">Brightness at night <span id="nightBrightV" class="muted"></span></label><input type="range" id="nightBright" min="1" max="255">
<label for="fadeMinutes">Fade over (minutes)</label><input type="number" id="fadeMinutes" min="0" max="120">
<div class="switch"><span>Black and white when dim</span><input type="checkbox" id="mono"></div></div>
</section>

<section><h2>Sound</h2>
<div class="switch"><span>Sound on</span><input type="checkbox" id="sound"></div>
<label>Volume</label><div class="seg" id="volume"><button type="button" data-v="0">Low</button><button type="button" data-v="1">Medium</button><button type="button" data-v="2">High</button></div>
<div class="switch"><span>Keep playing at night</span><input type="checkbox" id="soundWhenDim"></div>
<div class="switch"><span>Chime on the hour</span><input type="checkbox" id="chime"></div>
<p class="muted">On the board: tap the screen for the next volume, hold it for a second to turn sound off or on.</p>
</section>

<section><h2>Firmware</h2>
<div>This board: <b id="fwNow"></b></div>
<div id="fwMsg" class="status muted"></div>
<div class="row" style="margin-top:10px;flex-direction:column"><button class="btn" id="fwInstall" type="button" hidden>Install</button>
<button class="btn ghost" id="fwCheck" type="button">Check for updates</button></div>
<p class="muted">Updates come from the weather32 releases on GitHub. Your settings are kept. Keep the board plugged in
while it installs; it restarts when it's done (plug it in again with the 3 second hold to come back to this page).</p>
</section>
</main>
<footer><div class="in"><div class="msg" id="msg"></div><button class="btn" id="saveBtn" type="button">Save</button></div></footer>
<script>
const $=id=>document.getElementById(id);let S={},chosen=null;
function hourName(h){return h==0?'12am':h<12?h+'am':h==12?'12pm':(h-12)+'pm'}
for(const id of['dimStart','dimEnd'])for(let h=0;h<24;h++)$(id).add(new Option(hourName(h),h));
function seg(id,v){for(const b of $(id).children)b.classList.toggle('on',b.dataset.v==v);$(id).dataset.v=v}
for(const id of['temp','wind','volume'])$(id).onclick=e=>{if(e.target.dataset.v!==undefined)seg(id,e.target.dataset.v)};
function showDim(){const m=$('dimMode').value;$('hours').hidden=m!='1';$('dimOpts').hidden=m=='0'}
$('dimMode').onchange=showDim;
for(const id of['dayBright','nightBright'])$(id).oninput=()=>$(id+'V').textContent=Math.round($(id).value/2.55)+'%';
function fill(){
  $('wifiNow').innerHTML=S.ssid?('Saved: <b>'+esc(S.ssid)+'</b>'+(S.passSaved?' (password saved)':'')):'No network saved yet';
  if(!$('ssid').value)$('ssid').value=S.ssid||'';
  $('placeNow').textContent=S.place;$('tzNow').textContent=S.tzName;$('lat').value=S.lat;$('lon').value=S.lon;
  seg('temp',S.fahrenheit?1:0);seg('wind',S.wind);seg('volume',S.volume);
  for(const id of['dayBright','nightBright']){$(id).value=S[id];$(id).oninput()}
  $('dimMode').value=S.dimMode;$('dimStart').value=S.dimStart;$('dimEnd').value=S.dimEnd;$('fadeMinutes').value=S.fadeMinutes;
  for(const id of['mono','sound','soundWhenDim','chime'])$(id).checked=S[id];showDim();
}
function esc(t){return String(t).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
async function load(){S=await(await fetch('/api/settings')).json();fill();status()}
$('scanBtn').onclick=async()=>{
  $('scanBtn').textContent='Looking...';$('nets').hidden=true;
  for(let i=0;i<20;i++){const r=await(await fetch('/api/scan')).json();
    if(!r.scanning){$('nets').innerHTML='';
      for(const n of r.networks){const d=document.createElement('div');d.innerHTML='<span>'+esc(n.ssid)+'</span><span class="muted">'+(n.rssi>-60?'strong':n.rssi>-72?'good':'weak')+(n.open?'':' · locked')+'</span>';
        d.onclick=()=>{$('ssid').value=n.ssid;$('pass').focus();$('nets').hidden=true};$('nets').append(d)}
      $('nets').hidden=!r.networks.length;if(!r.networks.length)$('joinMsg').textContent='No networks found';break}
    await new Promise(z=>setTimeout(z,700))}
  $('scanBtn').textContent='Find networks'};
$('joinBtn').onclick=async()=>{
  const ssid=$('ssid').value.trim();if(!ssid){$('joinMsg').textContent='Choose a network first';return}
  await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid,pass:$('pass').value})});
  $('pass').value='';S.ssid=ssid;S.passSaved=true;fill();status(true)};
let polling=false;
async function status(watch){const r=await(await fetch('/api/status')).json();const m=$('joinMsg');
  m.className='status '+(r.state=='connected'?'ok':r.state=='failed'?'bad':'muted');
  m.textContent=r.state=='connected'?'Connected to '+r.ssid:r.state=='connecting'?'Connecting to '+r.ssid+'...':r.state=='failed'?'Couldn\'t join '+r.ssid+': check the name and password':'';
  if((watch||r.state=='connecting')&&!polling&&r.state!='connected'&&r.state!='failed'){polling=true;setTimeout(()=>{polling=false;status(true)},1500)}}
$('findBtn').onclick=async()=>{
  const q=$('q').value.trim();if(!q)return;$('placeMsg').textContent='Searching...';$('places').hidden=true;
  const r=await fetch('/api/places?q='+encodeURIComponent(q));
  if(!r.ok){$('placeMsg').textContent=r.status==503?'Searching needs the internet: connect the board to Wi-Fi first (or type the latitude and longitude)':'Search failed';return}
  const list=await r.json();$('placeMsg').textContent=list.length?'Choose one:':'Nothing found';$('places').innerHTML='';
  for(const p of list){const d=document.createElement('div');d.innerHTML='<span>'+esc(p.name)+'</span><span class="muted">'+esc(p.timezone)+'</span>';
    d.onclick=()=>{chosen=p;$('placeNow').textContent=p.name;$('tzNow').textContent=p.timezone;$('lat').value=p.lat;$('lon').value=p.lon;$('places').hidden=true;$('placeMsg').textContent='Save to use it'};$('places').append(d)}
  $('places').hidden=!list.length};
$('q').onkeydown=e=>{if(e.key=='Enter')$('findBtn').onclick()};
$('saveBtn').onclick=async()=>{
  const b={fahrenheit:$('temp').dataset.v=='1',wind:+$('wind').dataset.v,dayBright:+$('dayBright').value,nightBright:+$('nightBright').value,
    dimMode:+$('dimMode').value,dimStart:+$('dimStart').value,dimEnd:+$('dimEnd').value,fadeMinutes:+$('fadeMinutes').value,
    mono:$('mono').checked,sound:$('sound').checked,volume:+$('volume').dataset.v,soundWhenDim:$('soundWhenDim').checked,chime:$('chime').checked};
  if(chosen){b.place=chosen.name;b.tzName=chosen.timezone}
  if($('lat').value!=S.lat||$('lon').value!=S.lon||chosen){b.lat=$('lat').value.trim();b.lon=$('lon').value.trim();if(!chosen)b.place=b.lat+', '+b.lon}
  const r=await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});
  $('msg').textContent=r.ok?'Saved':'Not saved: '+await r.text();if(r.ok){chosen=null;load()}
  setTimeout(()=>$('msg').textContent='',4000)};
let fwPoll=null;
async function fw(check){
  const r=await(await fetch('/api/update'+(check?'?check=1':''))).json();const m=$('fwMsg');
  $('fwNow').textContent='v'+r.version;$('fwInstall').hidden=r.state!='available';
  m.className='status '+(r.state=='available'||r.state=='done'?'ok':/failed/.test(r.state)?'bad':'muted');
  m.textContent={checking:'Checking...',up_to_date:'Up to date (latest is v'+r.latest+')',available:'v'+r.latest+' is available',
    no_release:'No releases on GitHub yet',offline:'Checking needs the internet: connect the board to Wi-Fi first',
    check_failed:'Couldn\'t check: '+r.error,installing:'Installing v'+r.latest+'... '+r.progress+'% (keep it plugged in)',
    install_failed:'Install failed: '+r.error+'. Nothing changed',done:'Installed. The board is restarting'}[r.state]||'';
  $('fwCheck').disabled=r.state=='installing'||r.state=='checking';
  clearTimeout(fwPoll);if(r.state=='checking'||r.state=='installing'||check)fwPoll=setTimeout(()=>fw(false),r.state=='checking'||check?800:1000)}
$('fwCheck').onclick=()=>fw(true);
$('fwInstall').onclick=async()=>{$('fwInstall').hidden=true;await fetch('/api/update',{method:'POST'});fw(false)};
(async()=>{const r=await(await fetch('/api/demo')).json();
  r.list.forEach((n,i)=>$('demoPick').add(new Option((i+1)+'. '+n,i)));$('demoPick').value=r.pick})();
$('demoPick').onchange=()=>fetch('/api/demo',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({pick:+$('demoPick').value})});
load();fw(true);
</script></body></html>)HTML";

const char *ruleFor(const char *name) {  // the POSIX rule for an IANA zone name, or nullptr
  int lo = 0, hi = N_ZONES - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2, c = strcmp(name, ZONES[mid].name);
    if (!c) return ZONES[mid].rule;
    if (c < 0) hi = mid - 1;
    else lo = mid + 1;
  }
  return nullptr;
}

void sendJson(int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", out);
}

void handleSettingsGet() {
  JsonDocument d;
  d["ssid"] = cfg.ssid;
  d["passSaved"] = cfg.pass[0] != 0;  // never the password itself
  d["place"] = cfg.place;
  d["lat"] = cfg.lat;
  d["lon"] = cfg.lon;
  d["tzName"] = cfg.tzName;
  d["fahrenheit"] = cfg.fahrenheit;
  d["wind"] = cfg.wind;
  d["dayBright"] = cfg.dayBright;
  d["nightBright"] = cfg.nightBright;
  d["dimMode"] = cfg.dimMode;
  d["dimStart"] = cfg.dimStart;
  d["dimEnd"] = cfg.dimEnd;
  d["fadeMinutes"] = cfg.fadeMinutes;
  d["mono"] = cfg.mono;
  d["sound"] = cfg.sound;
  d["volume"] = cfg.volume;
  d["soundWhenDim"] = cfg.soundWhenDim;
  d["chime"] = cfg.chime;
  sendJson(200, d);
}

bool validCoord(const char *s, float lim) {
  char *end;
  float v = strtof(s, &end);
  return *s && !*end && !isnan(v) && fabsf(v) <= lim;
}

void handleSettingsPost() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) {
    server.send(400, "text/plain", "not JSON");
    return;
  }
  Settings s = cfg;
  bool forecast = false;
  if (in["lat"].is<const char *>() || in["lon"].is<const char *>()) {
    const char *la = in["lat"] | cfg.lat, *lo = in["lon"] | cfg.lon;
    if (!validCoord(la, 90) || !validCoord(lo, 180)) {
      server.send(400, "text/plain", "latitude -90 to 90 and longitude -180 to 180, as decimal numbers");
      return;
    }
    forecast |= strcmp(la, s.lat) || strcmp(lo, s.lon);
    strlcpy(s.lat, la, sizeof s.lat);
    strlcpy(s.lon, lo, sizeof s.lon);
  }
  if (in["place"].is<const char *>()) strlcpy(s.place, in["place"], sizeof s.place);
  if (in["tzName"].is<const char *>()) {
    const char *rule = ruleFor(in["tzName"]);
    if (rule) {
      strlcpy(s.tzName, in["tzName"], sizeof s.tzName);
      strlcpy(s.tz, rule, sizeof s.tz);
    }
  }
  if (in["fahrenheit"].is<bool>()) forecast |= s.fahrenheit != (s.fahrenheit = in["fahrenheit"]);
  if (in["wind"].is<int>()) forecast |= s.wind != (s.wind = constrain((int)in["wind"], 0, 3));
  if (in["dayBright"].is<int>()) s.dayBright = constrain((int)in["dayBright"], 10, 255);
  if (in["nightBright"].is<int>()) s.nightBright = constrain((int)in["nightBright"], 1, 255);
  if (in["dimMode"].is<int>()) s.dimMode = constrain((int)in["dimMode"], 0, 2);
  if (in["dimStart"].is<int>()) s.dimStart = constrain((int)in["dimStart"], 0, 23);
  if (in["dimEnd"].is<int>()) s.dimEnd = constrain((int)in["dimEnd"], 0, 23);
  if (in["fadeMinutes"].is<int>()) s.fadeMinutes = constrain((int)in["fadeMinutes"], 0, 120);
  if (in["mono"].is<bool>()) s.mono = in["mono"];
  if (in["sound"].is<bool>()) s.sound = in["sound"];
  if (in["volume"].is<int>()) s.volume = constrain((int)in["volume"], 0, 2);
  if (in["soundWhenDim"].is<bool>()) s.soundWhenDim = in["soundWhenDim"];
  if (in["chime"].is<bool>()) s.chime = in["chime"];
  cfg = s;
  saveSoon(500);
  applySettings(forecast);
  server.send(200, "text/plain", "ok");
}

void handleScan() {
  int n = WiFi.scanComplete();
  JsonDocument d;
  if (n == WIFI_SCAN_FAILED) {
    WiFi.scanNetworks(true);  // in the background
    d["scanning"] = true;
  } else if (n == WIFI_SCAN_RUNNING) {
    d["scanning"] = true;
  } else {
    d["scanning"] = false;
    JsonArray a = d["networks"].to<JsonArray>();
    // strongest first, each name once
    for (int pass = 0; pass < n && a.size() < 20; pass++) {
      int best = -1;
      for (int i = 0; i < n; i++) {
        String s = WiFi.SSID(i);
        if (!s.length()) continue;
        bool seen = false;
        for (JsonObject o : a) seen |= s == (const char *)o["ssid"];
        if (!seen && (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best))) best = i;
      }
      if (best < 0) break;
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = WiFi.SSID(best);
      o["rssi"] = WiFi.RSSI(best);
      o["open"] = WiFi.encryptionType(best) == WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();  // the next ask starts a new scan
  }
  sendJson(200, d);
}

void join() {
  WiFi.disconnect(false);
  if (!cfg.ssid[0]) {
    joinState = 0;
    return;
  }
  WiFi.begin(cfg.ssid, cfg.pass);
  joinState = 1;
  joinSince = millis();
}

void handleWifi() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain")) || !in["ssid"].is<const char *>()) {
    server.send(400, "text/plain", "need ssid");
    return;
  }
  strlcpy(cfg.ssid, in["ssid"], sizeof cfg.ssid);
  strlcpy(cfg.pass, in["pass"] | "", sizeof cfg.pass);
  saveSoon(500);
  server.send(200, "text/plain", "ok");
  join();
}

void handleStatus() {
  JsonDocument d;
  static const char *names[] = {"none", "connecting", "connected", "failed"};
  d["state"] = names[joinState];
  d["ssid"] = cfg.ssid;
  sendJson(200, d);
}

void handlePlaces() {
  if (WiFi.status() != WL_CONNECTED) {
    server.send(503, "text/plain", "no internet");
    return;
  }
  String q = server.arg("q");
  q.trim();
  if (!q.length() || q.length() > 60) {
    server.send(400, "text/plain", "q");
    return;
  }
  String enc;
  for (char c : q) {
    if (isalnum((uint8_t)c) || c == '-' || c == '.') enc += c;
    else {
      char b[4];
      snprintf(b, sizeof b, "%%%02X", (uint8_t)c);
      enc += b;
    }
  }
  NetworkClientSecure client;
  client.setInsecure();  // a public place-name lookup; nothing private is sent
  client.setHandshakeTimeout(10);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  if (!http.begin(client, "https://geocoding-api.open-meteo.com/v1/search?count=8&language=en&format=json&name=" + enc)) {
    server.send(502, "text/plain", "lookup failed");
    return;
  }
  int code = http.GET();
  if (code != 200) {
    http.end();
    server.send(502, "text/plain", "lookup failed");
    return;
  }
  JsonDocument src;
  DeserializationError err = deserializeJson(src, http.getString());
  http.end();
  JsonDocument out;
  JsonArray a = out.to<JsonArray>();
  if (!err)
    for (JsonObject r : src["results"].as<JsonArray>()) {
      const char *tz = r["timezone"] | "";
      if (!ruleFor(tz)) continue;  // a zone the board doesn't know
      JsonObject o = a.add<JsonObject>();
      String name = r["name"] | "";
      for (const char *k : {"admin1", "country"})
        if (r[k].is<const char *>() && strlen(r[k]) && name.indexOf((const char *)r[k]) < 0) name += String(", ") + (const char *)r[k];
      o["name"] = name;
      char la[16], lo[16];
      snprintf(la, sizeof la, "%.4f", (float)(r["latitude"] | 0.0));
      snprintf(lo, sizeof lo, "%.4f", (float)(r["longitude"] | 0.0));
      o["lat"] = la;
      o["lon"] = lo;
      o["timezone"] = tz;
    }
  sendJson(200, out);
}

void handleUpdateGet() {
  using namespace updater;
  static const char *names[] = {"idle", "checking", "up_to_date", "available", "no_release", "offline",
                                "check_failed", "installing", "install_failed", "done"};
  if (server.hasArg("check") && state != CHECKING && state != INSTALLING && state != DONE) {
    state = CHECKING;
    wantCheck = true;
  }
  JsonDocument d;
  d["version"] = FW_VERSION;
  d["state"] = names[state];
  d["latest"] = latest;
  d["progress"] = progress;
  d["error"] = error;
  sendJson(200, d);
}

void handleUpdatePost() {
  if (updater::state != updater::AVAILABLE) {
    server.send(409, "text/plain", "no update to install");
    return;
  }
  updater::state = updater::INSTALLING;
  updater::progress = 0;
  updater::wantInstall = true;
  server.send(200, "text/plain", "ok");
}

// the conditions demo mode shows (DEMO[] in weather32.ino): all in turn, or just one
void handleDemoGet() {
  static const char *TOD[3] = {"night", "day", "dusk"};
  JsonDocument d;
  d["pick"] = demoPick;
  JsonArray a = d["list"].to<JsonArray>();
  for (int i = 0; i < N_DEMO; i++) a.add(String(describe(DEMO[i][0])) + ", " + TOD[DEMO[i][1]]);
  sendJson(200, d);
}

void handleDemoPost() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain")) || !in["pick"].is<int>()) {
    server.send(400, "text/plain", "bad request");
    return;
  }
  int p = in["pick"];
  demoPick = p >= 0 && p < N_DEMO ? p : -1;
  server.send(200, "text/plain", "ok");
}

void handleOther() {  // any other address (phones checking for a captive portal): the page
  server.sendHeader("Location", String("http://") + PORTAL_IP.toString() + "/", true);
  server.send(302, "text/plain", "");
}

void begin() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(PORTAL_IP, PORTAL_IP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(PORTAL_SSID);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", PORTAL_IP);
  server.on("/", HTTP_GET, [] {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", PAGE);
  });
  server.on("/api/settings", HTTP_GET, handleSettingsGet);
  server.on("/api/settings", HTTP_POST, handleSettingsPost);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/wifi", HTTP_POST, handleWifi);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/places", HTTP_GET, handlePlaces);
  server.on("/api/update", HTTP_GET, handleUpdateGet);
  server.on("/api/update", HTTP_POST, handleUpdatePost);
  server.on("/api/demo", HTTP_GET, handleDemoGet);
  server.on("/api/demo", HTTP_POST, handleDemoPost);
  server.on("/api/restart", HTTP_POST, [] {
    server.send(200, "text/plain", "ok");
    delay(300);
    ESP.restart();
  });
  server.onNotFound(handleOther);
  server.begin();
  on = true;
  USBSerial.printf("portal: Wi-Fi \"%s\", http://%s/\n", PORTAL_SSID, PORTAL_IP.toString().c_str());
}

// called often from the network task while in demo mode
void poll() {
  if (!on) return;
  dns.processNextRequest();
  server.handleClient();
  // joining the home network: give up after 20 s (and stop retrying, which would make the board's own
  // network hop channels and drop phones)
  if (joinState == 1) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) joinState = 2;
    else if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL || millis() - joinSince > 20000) {
      joinState = 3;
      WiFi.disconnect(false);
    }
  } else if (joinState == 2 && WiFi.status() != WL_CONNECTED) {
    joinState = 3;
  }
}

}  // namespace portal
