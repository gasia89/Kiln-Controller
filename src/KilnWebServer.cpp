#include "KilnWebServer.h"
#include "KilnClock.h"
#include "EspNowKilnService.h"
#include "FiringLogger.h"
#include "AdminPassword.h"
#include "FirmwareUpdater.h"
#include "FirmwareVersion.h"
#include "RemoteFirmwareUpdater.h"
#include "UploadGuard.h"
#include "SdTiming.h"
#include "DebugMode.h"
#include <esp_task_wdt.h>
#include <mbedtls/base64.h>
#include <ArduinoJson.h>
#include "DebugLog.h"

namespace {
bool convertInputToFahrenheit(const String& value, const String& unit, float& fahrenheit, bool rate) {
    if (value.isEmpty() || (unit != "F" && unit != "C")) {
        return false;
    }
    const float input = value.toFloat();
    fahrenheit = unit == "C" ? (rate ? input * 9.0F / 5.0F : input * 9.0F / 5.0F + 32.0F) : input;
    return isfinite(fahrenheit);
}

void copyArgument(WebServer& server, const char* name, char* destination, size_t capacity) {
    const String value = server.arg(name);
    strncpy(destination, value.c_str(), capacity - 1);
    destination[capacity - 1] = '\0';
}

void appendJsonString(String& json, const char* value) {
    String escaped(value == nullptr ? "" : value);
    escaped.replace("\\", "\\\\");
    escaped.replace("\"", "\\\"");
    escaped.replace("\n", "\\n");
    json += escaped;
}

const char* segmentTypeName(HeatingSegmentType type) {
    switch (type) {
    case HeatingSegmentType::Ramp: return "ramp";
    case HeatingSegmentType::Soak: return "soak";
    case HeatingSegmentType::Cooling: return "cooling";
    }
    return "unknown";
}

const char* profileValidationErrorName(HeatingProfileValidationError error) {
    switch (error) {
    case HeatingProfileValidationError::None: return "none";
    case HeatingProfileValidationError::EmptyName: return "profile name is required";
    case HeatingProfileValidationError::EmptySegmentName: return "segment name is required";
    case HeatingProfileValidationError::EmptyProfile: return "at least one segment is required";
    case HeatingProfileValidationError::TooManySegments: return "too many segments";
    case HeatingProfileValidationError::InvalidSegmentType: return "invalid segment type";
    case HeatingProfileValidationError::InvalidTarget: return "invalid target temperature";
    case HeatingProfileValidationError::InvalidRampRate: return "invalid ramp rate";
    case HeatingProfileValidationError::InvalidSoakDuration: return "invalid soak duration";
    case HeatingProfileValidationError::SoakMustFollowSegment: return "soak must follow another segment";
    case HeatingProfileValidationError::InvalidSegmentOrder: return "invalid segment duration";
    case HeatingProfileValidationError::ProfileTooLong: return "profile is too long";
    }
    return "invalid profile";
}

HeatingSegmentType segmentTypeFromName(const String& value) {
    if (value == "soak") return HeatingSegmentType::Soak;
    if (value == "cooling") return HeatingSegmentType::Cooling;
    return HeatingSegmentType::Ramp;
}
}

namespace {
// First-start setup page (also at /setup): Wi-Fi, or running on the kiln's own network, plus clock and time zone.
const char kSetupPage[] PROGMEM = R"HTML(
<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Kiln Manager Setup</title><style>
body{font-family:system-ui,sans-serif;max-width:720px;margin:2rem auto;padding:0 1rem;background:#f4f1ea;color:#24231f}
main{background:white;padding:1.5rem;border:1px solid #d7d0c2;border-radius:8px}h1{margin-top:0}
label{display:block;margin-top:1rem;font-weight:600}input,select,button{font:inherit;padding:.55rem;margin-top:.35rem}
input,select{width:100%;box-sizing:border-box}button{cursor:pointer;margin-right:.4rem}
#networks{margin:1rem 0;padding:.8rem;background:#eee9df;min-height:2rem}
.network{display:block;width:100%;text-align:left;border:1px solid #d7d0c2;background:white}
</style></head><body><main><h1>Kiln Manager Setup</h1>
<p>Connect this device to a local Wi-Fi network. Setup access point: <strong id="setupSsid">loading</strong></p>
<button onclick="scan()">Scan for networks</button><div id="networks">No scan performed.</div>
<label>Selected SSID<input id="ssid" maxlength="32" autocomplete="off"></label>
<label>Wi-Fi password<input id="password" type="password" maxlength="63" autocomplete="off"></label>
<button onclick="connectWifi()">Connect</button><p id="message"></p>
<h2>Clock and time zone</h2><p>Filled in from this device. Once the kiln is on Wi-Fi, internet time replaces it.</p>
<label>Date<input id="cdate" type="date"></label><label>Time<input id="ctime" type="time"></label>
<label>Time zone<select id="czone"></select></label>
<h2>No Wi-Fi?</h2><p>The kiln can run on its own network instead: join <strong id="apName">its setup network</strong> to use the kiln's page. The remote works either way.</p>
<button onclick="useOffline()">Use without Wi-Fi</button>
</main><script src="/clock.js"></script><script>
let clockEdited=false;
function fillClock(){const p={};for(const x of new Intl.DateTimeFormat('en-CA',{timeZone:czone.value,hourCycle:'h23',year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit'}).formatToParts(new Date()))p[x.type]=x.value;cdate.value=p.year+'-'+p.month+'-'+p.day;ctime.value=(p.hour%24+'').padStart(2,'0')+':'+p.minute}
function clockEpoch(){if(!clockEdited)return Date.now();const [y,mo,d]=cdate.value.split('-').map(Number);const [h,mi]=ctime.value.split(':').map(Number);return zonedToEpoch(czone.value,y,mo,d,h,mi)}
function saveClock(){return sendClock({epochMs:clockEpoch(),zone:czone.value,setZone:'always',force:true})}
async function useOffline(){message.textContent='Setting up without Wi-Fi...';await saveClock();const r=await fetch('/api/wifi/offline',{method:'POST'});if(r.ok){location.href='/'}else{message.textContent='Could not switch to running without Wi-Fi'}}
fillZones(czone,browserZone());fillClock();cdate.oninput=ctime.oninput=()=>{clockEdited=true};czone.onchange=()=>{if(!clockEdited)fillClock()};setInterval(()=>{if(!clockEdited)fillClock()},10000);
async function status(){const s=await (await fetch('/api/wifi/status')).json();setupSsid.textContent=s.setupSsid+' ('+s.ip+')';apName.textContent=s.setupSsid;message.textContent=s.state}
async function scan(){message.textContent='Scanning...';await fetch('/api/wifi/scan',{method:'POST'});let timer=setInterval(async()=>{const r=await (await fetch('/api/wifi/scan')).json();if(!r.scanning){clearInterval(timer);networks.innerHTML=r.networks.map(n=>'<button class="network" onclick="ssid.value=decodeURIComponent(\''+encodeURIComponent(n.ssid)+ '\')">'+(n.ssid||'(hidden)')+' ('+n.rssi+' dBm)'+(n.open?'':' [secured]')+'</button>').join('')||'No networks found.';message.textContent='Scan complete'}},1000)}
async function connectWifi(){message.textContent='Connecting...';await saveClock();const body=new URLSearchParams({ssid:ssid.value,password:password.value});const response=await fetch('/api/wifi/connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});if(!response.ok){message.textContent='Invalid SSID or password format';return}let timer=setInterval(async()=>{try{const s=await (await fetch('/api/wifi/status')).json();message.textContent=s.state==='connected'?'Connected at '+s.ip:s.state==='recovery_ap'?'Connection failed; setup AP remains available at '+s.ip:s.state;if(s.state==='connected'||s.state==='recovery_ap'){clearInterval(timer)} }catch(error){message.textContent='Waiting for connection result...'}},1000)} status();
</script></body></html>)HTML";

const char kClockScript[] PROGMEM = R"JS(// Kiln clock helpers shared by the setup page and the main page (served as /clock.js).
// The kiln needs a POSIX TZ rule; browsers know IANA zones, so the rule is worked out here from the
// browser's own time zone data: the offsets and this year's daylight-saving changes.
function tzOffsetMin(zone,ms){const p={};for(const x of new Intl.DateTimeFormat('en-US',{timeZone:zone,hourCycle:'h23',year:'numeric',month:'numeric',day:'numeric',hour:'numeric',minute:'numeric',second:'numeric'}).formatToParts(new Date(ms)))p[x.type]=x.value;const s=Math.floor(ms/1000)*1000;return Math.round((Date.UTC(+p.year,p.month-1,+p.day,+p.hour%24,+p.minute,+p.second)-s)/60000)}
function tzAbbr(zone,ms,fallback){try{const n=new Intl.DateTimeFormat('en-US',{timeZone:zone,timeZoneName:'short'}).formatToParts(new Date(ms)).find(x=>x.type==='timeZoneName').value;return /^[A-Za-z]{3,5}$/.test(n)?n:fallback}catch(e){return fallback}}
function tzPosix(zone){
  const posixOffset=off=>{const a=Math.abs(off);return (off>0?'-':'')+Math.floor(a/60)+(a%60?':'+String(a%60).padStart(2,'0'):'')};
  const y=new Date().getUTCFullYear(),start=Date.UTC(y,0,1),end=Date.UTC(y+1,0,1),day=86400000;
  const changes=[];let prev=tzOffsetMin(zone,start);
  for(let t=start+day;t<=end;t+=day){const o=tzOffsetMin(zone,t);if(o!==prev){let lo=t-day,hi=t;while(hi-lo>60000){const mid=lo+Math.floor((hi-lo)/120000)*60000;if(tzOffsetMin(zone,mid)===prev)lo=mid;else hi=mid}changes.push({at:hi,from:prev,to:o});prev=o}}
  if(changes.length!==2||changes[0].from!==changes[1].to){const off=tzOffsetMin(zone,Date.now());return tzAbbr(zone,Date.now(),'LST')+posixOffset(off)}
  const on=changes.find(c=>c.to>c.from),off=changes.find(c=>c.to<c.from);if(!on||!off){const o=tzOffsetMin(zone,Date.now());return tzAbbr(zone,Date.now(),'LST')+posixOffset(o)}
  const rule=c=>{const d=new Date(c.at+c.from*60000),m=d.getUTCMonth()+1,dd=d.getUTCDate(),dim=new Date(Date.UTC(y,m,0)).getUTCDate(),w=dd+7>dim?5:Math.ceil(dd/7),h=d.getUTCHours(),mi=d.getUTCMinutes();return ',M'+m+'.'+w+'.'+d.getUTCDay()+'/'+h+(mi?':'+String(mi).padStart(2,'0'):'')};
  return tzAbbr(zone,on.at-day,'LST')+posixOffset(on.from)+tzAbbr(zone,on.at+day,'LDT')+posixOffset(on.to)+rule(on)+rule(off)}
function browserZone(){try{return Intl.DateTimeFormat().resolvedOptions().timeZone||'UTC'}catch(e){return 'UTC'}}
function zoneList(){let z=[];try{z=Intl.supportedValuesOf('timeZone')}catch(e){}const b=browserZone();if(!z.includes(b))z.unshift(b);if(!z.includes('UTC'))z.push('UTC');return z}
function fillZones(select,selected){select.innerHTML=zoneList().map(z=>'<option'+(z===selected?' selected':'')+'>'+z+'</option>').join('')}
// Milliseconds since 1970 for a wall-clock date and time in `zone`.
function zonedToEpoch(zone,y,mo,d,h,mi){const guess=Date.UTC(y,mo-1,d,h,mi);let t=guess-tzOffsetMin(zone,guess)*60000;t=guess-tzOffsetMin(zone,t)*60000;return t}
// Sends the time (ms) and/or time zone to the kiln. setZone: 'always' or 'ifUnset'.
async function sendClock(opts){const body=new URLSearchParams();if(opts.epochMs!==undefined)body.set('epochMs',String(Math.round(opts.epochMs)));if(opts.force)body.set('force','1');if(opts.zone){body.set('zone',opts.zone);body.set('tz',tzPosix(opts.zone));body.set('setZone',opts.setZone||'ifUnset')}try{const r=await fetch('/api/clock',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});return await r.json()}catch(e){return null}}
)JS";
}

KilnWebServer::KilnWebServer(KilnController& controller, WiFiProvisioningManager& wifi, SdCardHeatingProfileRepository& profiles)
    : controller_(controller), wifi_(wifi), profiles_(profiles) {}

void KilnWebServer::begin() {
    server_.on("/clock.js", HTTP_GET, [this]() {
        server_.sendHeader("Cache-Control", "no-cache");
        server_.send_P(200, "application/javascript", kClockScript);
    });
    server_.on("/setup", HTTP_GET, [this]() { server_.send_P(200, "text/html", kSetupPage); });
    server_.on("/", HTTP_GET, [this]() {
        if (wifi_.needsSetup()) {
            server_.send_P(200, "text/html", kSetupPage);
            return;
        }
        server_.send(200, "text/html", R"HTML(
<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Kiln Manager</title><style>
:root{color-scheme:light;--page:#f4f1ea;--surface:#fff;--text:#24231f;--muted:#6c675e;--border:#d7d0c2;--panel:#eee9df;--accent:#426b66}
:root.dark{color-scheme:dark;--page:#1c2425;--surface:#273031;--text:#edf1ed;--muted:#b6c0bc;--border:#465252;--panel:#33403f;--accent:#8fc5b8}
*{box-sizing:border-box}body{font-family:system-ui,sans-serif;max-width:760px;margin:1.5rem auto;padding:0 1rem;background:var(--page);color:var(--text);transition:background .2s,color .2s}
main{background:var(--surface);padding:1.5rem;border:1px solid var(--border);border-radius:10px}h1,h2,h3{margin-top:0}
label{display:block;margin-top:1rem;font-weight:600}input,select,button{font:inherit;padding:.55rem;margin-top:.35rem;color:inherit;background:var(--surface);border:1px solid var(--border)}
input,select{width:100%;box-sizing:border-box}button{cursor:pointer;margin-right:.4rem;border-radius:4px}.stop{background:#a92323;color:white;border:0;font-weight:700;padding:.75rem 1.2rem}.fault-banner{display:none;background:#a92323;color:#fff;padding:.8rem 1rem;border-radius:6px;margin:.8rem 0}.fault-banner button{background:#fff;color:#a92323;border:0;font-weight:700;padding:.4rem .8rem}.inhibit-banner{display:none;background:#b7791f;color:#fff;padding:.6rem 1rem;border-radius:6px;margin:.8rem 0}
#readings{margin:1rem 0;padding:.8rem 1rem;background:var(--panel);border-radius:6px;font-size:1.1rem;font-weight:600}
#debug-panel{margin-top:1.5rem}#debug-output{margin-top:.5rem;padding:.8rem;background:#1f2528;color:#d8e0df;min-height:10rem;max-height:22rem;overflow:auto;white-space:pre-wrap;font:12px monospace;border-radius:6px}
.app-header{display:flex;align-items:center;justify-content:space-between;margin:-.25rem 0 1rem}.menu-button{font-size:1.5rem;line-height:1;padding:.25rem .6rem;margin:0}
.drawer-backdrop{display:none;position:fixed;inset:0;background:#0008;z-index:9}.drawer{position:fixed;top:0;right:0;width:min(88vw,320px);height:100%;padding:1.5rem;background:var(--surface);box-shadow:-8px 0 24px #0003;transform:translateX(105%);transition:transform .2s;z-index:10}.drawer.open{transform:translateX(0)}.drawer-backdrop.open{display:block}.drawer h2{margin:0 0 1rem}.drawer-entry{display:block;width:100%;text-align:left;margin:0}
.settings{display:none;margin-top:1rem;padding-top:1rem;border-top:1px solid var(--border)}.settings.visible{display:block}.setting-row{display:flex;justify-content:space-between;align-items:center;gap:1rem;margin:1rem 0}.clock-banner{background:#fff3cd;color:#5c4400;padding:.6rem 1rem;border-radius:6px;margin:.5rem 0}#zoneSelect{max-width:14rem}.switch{position:relative;width:3rem;height:1.7rem;margin:0;flex:0 0 auto}.switch input{opacity:0;width:0;height:0}.slider{position:absolute;inset:0;border-radius:2rem;background:var(--border);cursor:pointer}.slider:before{content:'';position:absolute;width:1.2rem;height:1.2rem;left:.25rem;top:.25rem;border-radius:50%;background:var(--surface);transition:.2s}.switch input:checked+.slider{background:var(--accent)}.switch input:checked+.slider:before{transform:translateX(1.3rem)}
.tabs{display:flex;gap:.25rem;border-bottom:2px solid var(--border);margin:1.2rem 0 1.5rem}.tab-btn{background:none;border:none;border-bottom:3px solid transparent;padding:.6rem 1rem;font-weight:600;cursor:pointer;color:var(--muted);border-radius:0;margin:0}.tab-btn.active{border-bottom-color:var(--accent);color:var(--text)}.tab-panel{display:none}.tab-panel.active{display:block}
.filter-bar{display:flex;flex-wrap:wrap;gap:.4rem;margin-bottom:1rem}.filter-chip{background:var(--panel);border:1px solid var(--border);border-radius:1.5rem;padding:.3rem .8rem;font-size:.85rem;cursor:pointer;color:var(--text);margin:0;transition:.15s}.filter-chip.active{background:var(--accent);color:white;border-color:var(--accent)}
.profile-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(210px,1fr));gap:1rem;margin-top:1rem}
.profile-card{background:var(--surface);border:1px solid var(--border);border-radius:10px;padding:1rem;cursor:pointer;transition:transform .15s,box-shadow .15s;display:flex;flex-direction:column;justify-content:space-between;min-height:120px}.profile-card:hover{transform:translateY(-2px);box-shadow:0 4px 14px rgba(0,0,0,0.1);border-color:var(--accent)}.profile-card h3{margin:0 0 .4rem;font-size:1.05rem}.profile-card p{margin:.3rem 0;font-size:.85rem;color:var(--muted);line-height:1.3;flex:1}
.badge{display:inline-block;background:var(--panel);border:1px solid var(--border);border-radius:4px;padding:.15rem .45rem;font-size:.75rem;color:var(--muted);font-weight:600}
.modal-backdrop{display:none;position:fixed;inset:0;background:rgba(0,0,0,0.5);z-index:100;align-items:center;justify-content:center;padding:1rem}.modal-backdrop.open{display:flex}
.modal{background:var(--surface);border:1px solid var(--border);border-radius:12px;width:min(100%,560px);max-height:85vh;display:flex;flex-direction:column;box-shadow:0 8px 30px rgba(0,0,0,0.3);overflow:hidden}.modal-header{padding:1rem 1.25rem;border-bottom:1px solid var(--border);display:flex;justify-content:space-between;align-items:center}.modal-header h3{margin:0}.modal-close{background:none;border:none;font-size:1.5rem;cursor:pointer;color:var(--muted);padding:0;line-height:1;margin:0}.modal-body{padding:1.25rem;overflow-y:auto;flex:1}.modal-footer{padding:1rem 1.25rem;border-top:1px solid var(--border);display:flex;justify-content:flex-end;gap:.5rem;flex-wrap:wrap}
.step-table{width:100%;border-collapse:collapse;margin-top:.8rem;font-size:.88rem}.step-table th,.step-table td{padding:.45rem .6rem;text-align:left;border-bottom:1px solid var(--border)}.step-table th{color:var(--muted);font-weight:600}
.segment{border:1px solid var(--border);margin:.6rem 0;background:var(--surface);border-radius:6px}.segment-header{display:flex;justify-content:space-between;align-items:center;padding:.6rem;cursor:grab}.segment-body{padding:0 .6rem .6rem}.segment-remove{font-size:1.3rem;font-weight:700;cursor:pointer;line-height:1;padding:0 .2rem;color:var(--muted);transition:color .2s}.segment-remove:hover{color:#a92323}
</style></head><body><main><header class="app-header"><h1>Kiln Manager</h1><button class="menu-button" aria-label="Open menu" onclick="toggleMenu(true)">&#9776;</button></header><div id="clockBanner" class="clock-banner" hidden>The kiln's clock is not set. <button onclick="useDeviceTime()">Use this device's time</button></div>
<div id="drawerBackdrop" class="drawer-backdrop" onclick="toggleMenu(false)"></div><aside id="drawer" class="drawer" aria-label="Main menu"><h2>Menu</h2><button class="drawer-entry" onclick="showSettings()">Settings</button><section id="settings" class="settings"><h3>Settings</h3><div class="setting-row"><span>Light/Dark Mode</span><label class="switch"><input id="darkMode" type="checkbox" onchange="setTheme(this.checked)"><span class="slider"></span></label></div><div class="setting-row"><span>Debug mode (this kiln)</span><label class="switch"><input id="debugToggle" type="checkbox" onchange="setDebugMode(this.checked)"><span class="slider"></span></label></div><div class="setting-row"><span>SD Card</span><span id="sdStatus">Checking...</span></div><div class="setting-row" id="signalRow" hidden><span>Wi-Fi signal</span><span id="signalText"></span></div><div class="setting-row"><span>Clock</span><span><span id="clockText">Checking...</span> <button id="clockButton" onclick="useDeviceTime()" hidden>Use this device's time</button></span></div><div class="setting-row"><span>Time zone</span><select id="zoneSelect" onchange="changeZone(this.value)"></select></div><div class="setting-row" id="wifiRow" hidden><span>Wi-Fi</span><a href="/setup">Set up Wi-Fi</a></div><div class="setting-row"><span>Firmware</span><span><span id="fwVersion"></span> <a href="/firmware">Update</a></span></div><h3>Firing logs</h3><div id="firingLogs" class="firing-logs">Open Settings to load.</div><label for="units">Units<select id="units" onchange="setUnits(this.value)"><option value="celsius">Celsius</option><option value="fahrenheit">Fahrenheit</option></select></label></section></aside>

<div id="faultBanner" class="fault-banner"><strong>SAFETY FAULT &mdash; heating disabled.</strong> <span id="faultText"></span><div style="margin-top:.5rem"><button onclick="clearFaults()">Clear faults</button> <span id="faultMsg"></span></div></div>
<div id="inhibitBanner" class="inhibit-banner">Heating inhibited: not all thermocouples are reading.</div>
<div id="readings">Waiting for readings...</div>

<nav class="tabs">
  <button id="tabBtn-operations" class="tab-btn active" onclick="switchTab('operations')">Operations</button>
  <button id="tabBtn-profiles" class="tab-btn" onclick="switchTab('profiles')">Profile Manager</button>
  <button id="tabBtn-manual" class="tab-btn" onclick="switchTab('manual')">Manual Mode</button>
</nav>

<!-- Tab 1: Operations -->
<section id="tab-operations" class="tab-panel active">
  <h2>Firing Operations</h2>
  <div class="filter-bar" id="categoryFilters"></div>
  <div class="profile-grid" id="profileGrid">Loading profiles...</div>
</section>

<!-- Profile Modal -->
<div id="profileModal" class="modal-backdrop" onclick="if(event.target===this)closeProfileModal()">
  <div class="modal">
    <div class="modal-header">
      <h3 id="modalTitle">Profile Details</h3>
      <button class="modal-close" onclick="closeProfileModal()">&times;</button>
    </div>
    <div class="modal-body" id="modalBody">Loading...</div>
    <div class="modal-footer">
      <button id="modalEditBtn" onclick="editModalProfile()">Edit in Manager</button>
      <button id="modalStartBtn" onclick="startModalProfile()" style="background:var(--accent);color:white;border:none;font-weight:600;">Run Profile</button>
      <button onclick="closeProfileModal()">Close</button>
    </div>
  </div>
</div>

<!-- Tab 2: Profile Manager -->
<section id="tab-profiles" class="tab-panel">
  <h2>Profile Manager</h2>
  <label>Saved profile<select id="profileSelect" onchange="loadSelectedProfile()"><option value="">Create a new profile</option></select></label>
  <label>Name<input id="profileName" maxlength="47" value="New profile"></label>
  <label>Application<select id="profileApplication"><option>General</option><option>Pottery</option><option>Investment casting burnout</option><option>Metal heat treatment</option></select></label>
  <label>Description<input id="profileDescription" maxlength="127"></label>
  <div id="segments"></div>
  <button onclick="addSegment('ramp')">Ramp Up</button><button onclick="addSegment('cooling')">Ramp Down</button>
  <p><button onclick="saveProfile()">Save profile</button><button onclick="startSelectedProfile()">Start selected profile</button><button onclick="deleteSelectedProfile()">Delete selected</button><button onclick="exportProfile()">Export selected</button></p>
  <label>Import profile JSON<input id="profileFile" type="file" accept="application/json" onchange="importProfile()"></label>
  <p id="profileMessage"></p>
</section>

<!-- Tab 3: Manual Mode -->
<section id="tab-manual" class="tab-panel">
  <h2>Manual & Target Controls</h2>
  <label>Mode<select id="mode"><option value="manual">Manual Mode</option><option value="automatic">Automatic Target</option></select></label>
  <label id="targetLabel">Target Celsius<input id="target" type="number" min="0" step="1" value="0"></label>
  <button onclick="setMode()">Set mode</button><button onclick="setTarget()">Set target</button>
  <h3 style="margin-top:1.5rem">Heater</h3>
  <label>Power %<input id="p1" type="range" min="0" max="100" value="0" oninput="v1.textContent=this.value"></label><span id="v1">0</span>%
  <button onclick="setHeater(true)">Heater on</button><button onclick="setHeater(false)">Heater off</button>
  <p style="margin-top:1.2rem"><button class="stop" onclick="fetch('/api/stop',{method:'POST'})">EMERGENCY STOP</button></p>
  <section id="debug-panel" style="margin-top:2rem"><h2>IC serial output</h2><pre id="debug-output">Waiting for serial output...</pre></section>
</section>
</main><script src="/clock.js"></script><script>
let units=localStorage.getItem('kilnmanager.units')||'fahrenheit';const savedDark=localStorage.getItem('kilnmanager.dark')==='true';
let currentTab='operations';let loadedProfilesList=[];let activeFilterCategory='all';let selectedModalProfileId=0;

function unitName(){return units==='fahrenheit'?'Fahrenheit':'Celsius'} function toDisplay(fahrenheit){return units==='fahrenheit'?fahrenheit:(fahrenheit-32)*5/9} function toDisplayDelta(fahrenheit){return units==='fahrenheit'?fahrenheit:fahrenheit*5/9} function fromDisplay(value){return units==='fahrenheit'?value:value*9/5+32} function fromDisplayDelta(value){return units==='fahrenheit'?value:value*9/5}
function toggleMenu(open){drawer.classList.toggle('open',open);drawerBackdrop.classList.toggle('open',open)} function showSettings(){settings.classList.add('visible');loadFiringLogs()}
async function loadFiringLogs(){const el=document.getElementById('firingLogs');try{const r=await fetch('/api/firings');if(!r.ok){el.textContent='Unavailable (SD card)';return}const logs=await r.json();el.innerHTML=logs.length?logs.map(l=>'<div><a href="/api/firing?name='+encodeURIComponent(l.name)+'">'+l.name+'</a> '+(l.size/1024).toFixed(1)+' KB'+(l.active?' (recording)':'')+'</div>').join(''):'No firings logged yet.'}catch(e){el.textContent='Could not load'}}
function setTheme(dark){document.documentElement.classList.toggle('dark',dark);darkMode.checked=dark;localStorage.setItem('kilnmanager.dark',dark)}
async function setDebugMode(enabled){try{const r=await fetch('/api/debug/mode',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'enabled='+(enabled?1:0)});const j=await r.json();debugMode=j.debugMode===true}catch(e){}debugToggle.checked=debugMode;refreshDebugLog()}
function setUnits(value){units=value;localStorage.setItem('kilnmanager.units',units);updateUnitLabels();renderSegments();renderOperationsGrid();refresh()}
function updateUnitLabels(){targetLabel.firstChild.nodeValue='Target '+unitName()+' ';target.min=units==='fahrenheit'?'32':'0';target.max=units==='fahrenheit'?'2502':'1372'}
const post=(u)=>fetch(u,{method:'POST'});
function showSafety(s){const fb=document.getElementById('faultBanner'),ib=document.getElementById('inhibitBanner');const faulted=(s.faults||0)!==0;fb.style.display=faulted?'block':'none';if(faulted)document.getElementById('faultText').textContent=(s.faultNames||[]).join(', ');ib.style.display=(!faulted&&s.heatingPermitted===false)?'block':'none'}
async function clearFaults(){if(!confirm('Clear safety faults? Only do this after you have inspected the kiln, relays, and thermocouples and found the cause.'))return;const m=document.getElementById('faultMsg');try{const r=await fetch('/api/faults/clear',{method:'POST'});const j=await r.json();m.textContent=r.ok?'Faults cleared':'Not cleared: '+(j.error||'unknown')}catch(e){m.textContent='Request failed'}refresh()} function setMode(){post('/api/mode?mode='+mode.value)}
function setTarget(){post('/api/target?value='+encodeURIComponent(target.value)+'&unit='+(units==='fahrenheit'?'F':'C'))} function setHeater(on){post('/api/coils?enabled='+(on?1:0)+'&power='+p1.value)}

function switchTab(tabName){
  currentTab=tabName;
  document.querySelectorAll('.tab-btn').forEach(b=>b.classList.remove('active'));
  document.querySelectorAll('.tab-panel').forEach(p=>p.classList.remove('active'));
  const btn=document.getElementById('tabBtn-'+tabName);
  const panel=document.getElementById('tab-'+tabName);
  if(btn)btn.classList.add('active');
  if(panel)panel.classList.add('active');
  if(tabName==='manual'||debugToggle.checked)refreshDebugLog();
}

let profileId=0;let draft=[];let draggedIndex=-1;
function addSegment(type){const prevTarget=draft.length>0?draft[draft.length-1].targetFahrenheit:fromDisplay(0);const typeLabel=type==='cooling'?'Ramp Down ':'Ramp Up ';draft.push({name:typeLabel+(draft.length+1),type:type,targetFahrenheit:prevTarget,rateFahrenheitPerHour:180,durationMinutes:0});renderSegments()}
function segmentDurationLabel(s,i){const start=i>0?draft[i-1].targetFahrenheit:32;const rampHours=s.rateFahrenheitPerHour>0?Math.abs(s.targetFahrenheit-start)/s.rateFahrenheitPerHour:0;const totalHours=rampHours+(s.durationMinutes/60);const label=s.type==='cooling'?'Est. cooling: ':'Est. duration: ';const holdNote=s.durationMinutes>0?' ('+s.durationMinutes+' min hold)':'';return label+totalHours.toFixed(1)+' hrs'+holdNote}
function beginDrag(i){draggedIndex=i}
function dropSegment(i){if(draggedIndex<0||draggedIndex===i)return;const moved=draft.splice(draggedIndex,1)[0];draft.splice(i,0,moved);draggedIndex=-1;renderSegments()}
function renderSegments(){
  segments.innerHTML=draft.map((s,i)=>{
    const temperatureLabel='Target '+unitName();
    const rateLabel='Rate '+unitName()+'/hour';
    return '<div class="segment" ondragover="event.preventDefault()" ondrop="dropSegment('+i+')">' +
      '<div class="segment-header" draggable="true" ondragstart="beginDrag('+i+')">' +
        '<strong>'+s.name+'</strong>' +
        '<span class="segment-remove" onclick="removeSegment('+i+')" title="Remove step">&times;</span>' +
      '</div>' +
      '<div class="segment-body">' +
        '<label>Name<input data-i="'+i+'" data-field="name" maxlength="39" value="'+s.name+'"></label>' +
        '<label>Type<select data-i="'+i+'" data-field="type"><option value="ramp" '+(s.type==='ramp'?'selected':'')+'>Ramp Up</option><option value="cooling" '+(s.type==='cooling'?'selected':'')+'>Ramp Down</option></select></label>' +
        '<label>'+temperatureLabel+'<input data-i="'+i+'" data-field="targetFahrenheit" type="number" min="32" max="2502" step="1" value="'+toDisplay(s.targetFahrenheit).toFixed(1)+'"></label>' +
        '<label>'+rateLabel+'<input data-i="'+i+'" data-field="rateFahrenheitPerHour" type="number" min="1" max="1800" step="1" value="'+toDisplayDelta(s.rateFahrenheitPerHour).toFixed(1)+'"></label>' +
        '<label>Soak / Hold minutes<input data-i="'+i+'" data-field="durationMinutes" type="number" min="0" max="10080" step="1" value="'+s.durationMinutes+'"></label>' +
        '<div>'+segmentDurationLabel(s,i)+'</div>' +
      '</div>' +
    '</div>';
  }).join('');
  segments.querySelectorAll('[data-field]').forEach((input)=>input.onchange=()=>{
    const field=input.dataset.field;
    const value=input.type==='number'?Number(input.value):input.value;
    draft[input.dataset.i][field]=field==='targetFahrenheit'?fromDisplay(value):field==='rateFahrenheitPerHour'?fromDisplayDelta(value):value;
    renderSegments();
  });
}
function removeSegment(i){draft.splice(i,1);renderSegments()}

async function loadProfiles(){
  const response=await fetch('/api/profiles');
  const payload=await response.json();
  if(!response.ok||!Array.isArray(payload))throw new Error(payload.error||'Unable to load profiles');
  loadedProfilesList=payload;
  profileSelect.innerHTML='<option value="">Create a new profile</option>'+payload.map((p)=>'<option value="'+p.id+'">'+p.name+' ('+Math.round(p.durationSeconds/60)+' min)</option>').join('');
  renderCategoryFilters();
  renderOperationsGrid();
  return payload;
}

function renderCategoryFilters(){
  const categories=new Set(['all']);
  loadedProfilesList.forEach(p=>{if(p.application)categories.add(p.application)});
  categoryFilters.innerHTML=Array.from(categories).map(cat=>
    '<button class="filter-chip '+(activeFilterCategory===cat?'active':'')+'" onclick="setCategoryFilter(\''+cat+'\')">'+(cat==='all'?'All Categories':cat)+'</button>'
  ).join('');
}

function setCategoryFilter(cat){
  activeFilterCategory=cat;
  renderCategoryFilters();
  renderOperationsGrid();
}

function renderOperationsGrid(){
  const filtered=loadedProfilesList.filter(p=>activeFilterCategory==='all'||p.application===activeFilterCategory);
  if(filtered.length===0){
    profileGrid.innerHTML='<p style="color:var(--muted)">No profiles found in this category.</p>';
    return;
  }
  profileGrid.innerHTML=filtered.map(p=>
    '<div class="profile-card" onclick="openProfileModal('+p.id+')">' +
      '<div>' +
        '<h3>'+p.name+'</h3>' +
        '<p>'+(p.description||'No description provided.')+'</p>' +
      '</div>' +
      '<div>' +
        '<span class="badge">'+(p.application||'General')+'</span>' +
        '<span style="font-size:.8rem;color:var(--muted);float:right;margin-top:.4rem">'+(p.durationSeconds/3600).toFixed(1)+' hrs</span>' +
      '</div>' +
    '</div>'
  ).join('');
}

async function openProfileModal(id){
  selectedModalProfileId=id;
  profileModal.classList.add('open');
  modalTitle.textContent='Loading...';
  modalBody.innerHTML='<p>Fetching profile steps...</p>';
  try{
    const p=await(await fetch('/api/profile?id='+id)).json();
    modalTitle.textContent=p.name;
    const totalSec=p.durationSeconds!==undefined?p.durationSeconds:(p.segments||[]).reduce((acc,s,i)=>{const prev=i>0?p.segments[i-1].targetFahrenheit:32;const r=s.rateFahrenheitPerHour>0?Math.abs(s.targetFahrenheit-prev)/s.rateFahrenheitPerHour:0;return acc+(r*3600)+(s.durationMinutes*60)},0);
    let html='<p style="color:var(--muted);margin-bottom:.8rem"><span class="badge">'+(p.application||'General')+'</span> &bull; Total duration: '+(totalSec/3600).toFixed(1)+' hrs</p>';
    if(p.description)html+='<p style="font-size:.9rem;line-height:1.4;margin-bottom:1rem">'+p.description+'</p>';
    html+='<table class="step-table"><thead><tr><th>#</th><th>Step Name</th><th>Type</th><th>Target ('+unitName()+')</th><th>Rate</th><th>Hold</th></tr></thead><tbody>';
    let prevF=32;
    p.segments.forEach((s,i)=>{
      const typeLabel=s.type==='cooling'?'Ramp Down':s.type==='soak'?'Soak':'Ramp Up';
      const targetDisp=toDisplay(s.targetFahrenheit).toFixed(1);
      const rateDisp=toDisplayDelta(s.rateFahrenheitPerHour).toFixed(1);
      const holdDisp=s.durationMinutes>0?s.durationMinutes+' min':'-';
      html+='<tr><td>'+(i+1)+'</td><td>'+s.name+'</td><td>'+typeLabel+'</td><td>'+targetDisp+'</td><td>'+rateDisp+'/h</td><td>'+holdDisp+'</td></tr>';
      prevF=s.targetFahrenheit;
    });
    html+='</tbody></table>';
    modalBody.innerHTML=html;
  }catch(e){
    modalTitle.textContent='Error';
    modalBody.innerHTML='<p style="color:#a92323">Failed to load profile details.</p>';
  }
}

function closeProfileModal(){
  profileModal.classList.remove('open');
}

async function startModalProfile(){
  if(!selectedModalProfileId)return;
  closeProfileModal();
  const response=await fetch('/api/profile-run/start?id='+selectedModalProfileId,{method:'POST'});
  alert(response.ok?'Profile run started!':'Could not start profile run.');
}

async function editModalProfile(){
  if(!selectedModalProfileId)return;
  closeProfileModal();
  profileSelect.value=selectedModalProfileId;
  await loadSelectedProfile();
  switchTab('profiles');
}

async function loadSelectedProfile(){profileId=Number(profileSelect.value)||0;if(!profileId){profileName.value='New profile';profileDescription.value='';draft=[];renderSegments();return}const p=await (await fetch('/api/profile?id='+profileId)).json();profileName.value=p.name;profileApplication.value=p.application;profileDescription.value=p.description;draft=p.segments.map((s)=>({...s}));renderSegments()}
async function saveProfile(){const body=new URLSearchParams({id:profileId,name:profileName.value.trim(),application:profileApplication.value,description:profileDescription.value,segmentCount:draft.length});draft.forEach((s,i)=>{body.set('segment'+i+'_name',s.name.trim());body.set('segment'+i+'_type',s.type);body.set('segment'+i+'_value',toDisplay(s.targetFahrenheit));body.set('segment'+i+'_rate',toDisplayDelta(s.rateFahrenheitPerHour));body.set('segment'+i+'_unit',units==='fahrenheit'?'F':'C');body.set('segment'+i+'_durationMinutes',s.durationMinutes)});const response=await fetch('/api/profiles',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});const result=await response.json();if(!result.ok){profileMessage.textContent='Profile rejected: '+(result.error||'unknown error');return}profileId=result.id;try{const items=await loadProfiles();if(!items.some((p)=>Number(p.id)===profileId)){throw new Error('saved profile was not returned by the device')}profileSelect.value=profileId;profileMessage.textContent='Profile saved'}catch(error){profileMessage.textContent='Profile saved, but list refresh failed: '+error.message}}
async function startSelectedProfile(){if(!profileId){profileMessage.textContent='Select a saved profile first';return}const response=await fetch('/api/profile-run/start?id='+profileId,{method:'POST'});profileMessage.textContent=response.ok?'Profile started':'Profile cannot start'}
async function deleteSelectedProfile(){if(!profileId)return;await fetch('/api/profiles?id='+profileId,{method:'DELETE'});profileId=0;await loadProfiles();loadSelectedProfile()}
function exportProfile(){if(profileId)window.location='/api/profile/export?id='+profileId}
async function importProfile(){const file=profileFile.files[0];if(!file)return;const response=await fetch('/api/profiles/import',{method:'POST',headers:{'Content-Type':'application/json'},body:await file.text()});const result=await response.json();profileMessage.textContent=result.ok?'Profile imported':'Import rejected';if(result.ok){profileId=result.id;await loadProfiles();profileSelect.value=profileId;await loadSelectedProfile()}}
let clockSent=false,zonesFilled=false;
async function useDeviceTime(){await sendClock({epochMs:Date.now(),zone:browserZone(),setZone:'ifUnset',force:true});refresh()}
async function changeZone(z){await sendClock({zone:z,setZone:'always'});refresh()}
// Without internet time the kiln takes its clock (and, if it has none, its time zone) from whoever loads this page.
function updateClock(s){const c=s.clock;if(!c)return;if(!clockSent&&(!c.set||!c.zone)){clockSent=true;sendClock({epochMs:c.set?undefined:Date.now(),zone:browserZone(),setZone:'ifUnset'}).then(()=>setTimeout(refresh,300))}
clockBanner.hidden=c.set;clockText.textContent=c.set?c.local+(c.source==='network'?' (internet time)':' (from a browser)'):'Not set';clockButton.hidden=c.source==='network';
if(!zonesFilled){fillZones(zoneSelect,c.zone||browserZone());zonesFilled=true}else if(c.zone&&zoneSelect.value!==c.zone&&document.activeElement!==zoneSelect)zoneSelect.value=c.zone;
wifiRow.hidden=!(s.wifiState==='offline'||s.wifiState==='recovery_ap');
const dbm=s.wifiSignalDbm;signalRow.hidden=!dbm;if(dbm)signalText.textContent=dbm+' dBm ('+(dbm>=-55?'excellent':dbm>=-67?'good':dbm>=-75?'fair':'weak')+')'}
let debugMode=false; // this kiln's debug mode, from /api/status; the debug panel shows only while it is on
async function refresh(){try{const s=await (await fetch('/api/status')).json();debugMode=s.debugMode===true;debugToggle.checked=debugMode;updateClock(s);document.getElementById('readings').innerHTML=s.sensors.map((x,i)=>'Sensor '+(i+1)+': '+(x.valid?toDisplay(x.fahrenheit).toFixed(1)+' '+(units==='fahrenheit'?'F':'C'):'<span style="color:#a92323">Invalid ('+(x.fault||'error')+')</span>')).join('<br>')||'No sensors';target.value=toDisplay(s.targetFahrenheit).toFixed(1);mode.value=s.mode;showSafety(s);const fw=document.getElementById('fwVersion');if(fw&&s.firmwareVersion){fw.textContent=s.firmwareVersion+(s.firmwareUpdate==='rolled_back'?' (last update failed)':'');fw.style.color=s.firmwareUpdate==='rolled_back'?'#a92323':''}const sd=document.getElementById('sdStatus');if(sd){if(s.sdMounted){const sz=s.sdSizeMB>1024?(s.sdSizeMB/1024).toFixed(1)+' GB':s.sdSizeMB+' MB';sd.textContent='Detected ('+sz+')';sd.style.color='var(--accent)'}else{sd.textContent='Not detected';sd.style.color='var(--muted)'}}}catch(e){}}
async function refreshDebugLog(){const dpanel=document.getElementById('debug-panel');if(!debugMode){if(dpanel)dpanel.style.display='none';return}try{const response=await fetch('/api/debug/log');if(!response.ok)return;const dp=document.getElementById('debug-panel');if(dp)dp.style.display='block';const out=document.getElementById('debug-output');out.textContent=await response.text();out.scrollTop=out.scrollHeight}catch(e){}}
setTheme(savedDark);document.getElementById('units').value=units;updateUnitLabels();addSegment('ramp',false);loadProfiles();setInterval(refresh,2000);refresh();
setInterval(refreshDebugLog,1000);refreshDebugLog();
</script></body></html>)HTML");
    });
    server_.on("/api/status", HTTP_GET, [this]() { sendStatus(); });
    server_.on("/api/debug/log", HTTP_GET, [this]() { sendDebugLog(); });
    server_.on("/api/debug/sd-bench", HTTP_POST, [this]() { handleSdBench(); });
    server_.on("/api/debug/mode", HTTP_POST, [this]() { handleDebugMode(); });
    server_.on("/api/profiles", HTTP_GET, [this]() { sendProfiles(); });
    server_.on("/api/profiles", HTTP_POST, [this]() { handleProfileSave(); });
    server_.on("/api/profiles/import", HTTP_POST, [this]() { handleProfileImport(); });
    server_.on("/api/profiles", HTTP_DELETE, [this]() { handleProfileDelete(); });
    server_.on("/api/profile", HTTP_GET, [this]() { sendProfile(); });
    server_.on("/api/profile/export", HTTP_GET, [this]() { sendProfileExport(); });
    server_.on("/api/profile-run/start", HTTP_POST, [this]() { handleProfileStart(); });
    server_.on("/api/profile-run/pause", HTTP_POST, [this]() { handleProfilePause(); });
    server_.on("/api/profile-run/resume", HTTP_POST, [this]() { handleProfileResume(); });
    server_.on("/api/mode", HTTP_POST, [this]() { handleMode(); });
    server_.on("/api/target", HTTP_POST, [this]() { handleTarget(); });
    server_.on("/api/coils", HTTP_POST, [this]() { handleCoils(); });
    server_.on("/api/stop", HTTP_POST, [this]() { handleStop(); });
    server_.on("/api/wifi/status", HTTP_GET, [this]() { sendWiFiStatus(); });
    server_.on("/api/wifi/scan", HTTP_GET, [this]() { sendWiFiScan(); });
    server_.on("/api/wifi/scan", HTTP_POST, [this]() { handleWiFiScan(); });
    server_.on("/api/wifi/connect", HTTP_POST, [this]() { handleWiFiConnect(); });
    server_.on("/api/wifi/reset", HTTP_POST, [this]() { handleWiFiReset(); });
    server_.on("/api/wifi/offline", HTTP_POST, [this]() { handleWiFiOffline(); });
    server_.on("/api/clock", HTTP_POST, [this]() { handleClock(); });
    server_.on("/api/espnow/unpair", HTTP_POST, [this]() { handleEspNowUnpair(); });
    server_.on("/api/faults/clear", HTTP_POST, [this]() { handleClearFaults(); });
    server_.on("/api/firings", HTTP_GET, [this]() { sendFiringLogs(); });
    server_.on("/api/firing", HTTP_GET, [this]() { sendFiringLog(); });
    server_.on("/firmware", HTTP_GET, [this]() { sendFirmwarePage(); });
    server_.on("/api/firmware/status", HTTP_GET, [this]() { sendFirmwareStatus(); });
    server_.on("/api/admin/password", HTTP_POST, [this]() { handleAdminPassword(); });
    server_.on("/api/firmware", HTTP_POST, [this]() { handleFirmwareUploadDone(); }, [this]() { handleFirmwareUploadChunk(); });
    server_.on("/api/remote-firmware/status", HTTP_GET, [this]() { sendRemoteFirmwareStatus(); });
    server_.on("/api/remote-firmware", HTTP_POST, [this]() { handleRemoteFirmwareUploadDone(); }, [this]() { handleRemoteFirmwareUploadChunk(); });
    server_.on("/api/remote-firmware/send", HTTP_POST, [this]() { handleRemoteFirmwareSend(); });
    server_.on("/api/remote-firmware/cancel", HTTP_POST, [this]() { handleRemoteFirmwareCancel(); });
    const char* headerKeys[] = {"Authorization"};
    server_.collectHeaders(headerKeys, 1);
    server_.begin();
}

void KilnWebServer::handleClient() { server_.handleClient(); }

// Debug routes answer only while debug mode is on (DebugMode), so they cost nothing otherwise.
bool KilnWebServer::refuseUnlessDebugMode() {
    if (DebugMode::enabled()) {
        return false;
    }
    server_.send(403, "application/json", "{\"error\":\"Debug mode is off. Turn it on in Settings.\"}");
    return true;
}

// POST /api/debug/mode enabled=1|0: this kiln's debug mode (saved; also settable from the paired remote).
void KilnWebServer::handleDebugMode() {
    if (!server_.hasArg("enabled")) {
        server_.send(400, "application/json", "{\"error\":\"enabled=1 or enabled=0 required\"}");
        return;
    }
    const String value = server_.arg("enabled");
    DebugMode::set(value == "1" || value == "true");
    if (DebugMode::enabled()) {
        SdTiming::reset();
    }
    server_.send(200, "application/json", String("{\"debugMode\":") + (DebugMode::enabled() ? "true" : "false") + "}");
}

// Measures how long SD writes block the loop. mode=append: open, append `size` bytes, close (as the
// debug and firing logs do); mode=stream: one open, many writes (as a firmware upload does).
// Writes `kb` KB to /bench/bench.txt, then deletes it. Only with the kiln idle and cool, because the
// loop does nothing else meanwhile; the watchdog is lengthened as for uploads.
void KilnWebServer::handleSdBench() {
    if (refuseUnlessDebugMode()) {
        return;
    }
    if (firmwareUpdater_ != nullptr && firmwareUpdater_->blockReason() != FirmwareUpdateBlock::None) {
        server_.send(409, "application/json", String("{\"error\":\"") + firmwareUpdateBlockMessage(firmwareUpdater_->blockReason()) + "\"}");
        return;
    }
    if (!profiles_.checkMounted()) {
        server_.send(503, "application/json", "{\"error\":\"No SD card\"}");
        return;
    }
    const bool stream = server_.arg("mode") == "stream";
    const uint32_t kb = constrain(server_.hasArg("kb") ? server_.arg("kb").toInt() : 2048, 1, 16384);
    const uint32_t size = constrain(server_.hasArg("size") ? server_.arg("size").toInt() : (stream ? 1436 : 64), 1, 4096);
    const uint32_t total = kb * 1024U;
    static const uint32_t edges[] = {10, 50, 250, 1000, 4000, 8000};
    uint32_t buckets[7] = {};
    uint32_t slowest[5] = {}, slowestAt[5] = {};
    uint8_t* buffer = static_cast<uint8_t*>(malloc(size));
    if (buffer == nullptr) {
        server_.send(500, "application/json", "{\"error\":\"Out of memory\"}");
        return;
    }
    for (uint32_t i = 0; i < size; ++i) buffer[i] = (i % 64 == 63) ? '\n' : static_cast<uint8_t>('a' + i % 26);

    UploadGuard::begin(-1); // 60 s watchdog while the loop is busy here
    if (!SD.exists("/bench")) SD.mkdir("/bench");
    uint32_t t = millis();
    SD.remove("/bench/bench.txt");
    const uint32_t removeBeforeMs = millis() - t;
    File file;
    if (stream) file = SD.open("/bench/bench.txt", FILE_WRITE);
    const uint32_t start = millis();
    uint32_t written = 0, ops = 0, maxMs = 0, failures = 0;
    while (written < total) {
        const uint32_t n = min(size, total - written);
        t = millis();
        bool ok;
        if (stream) {
            ok = file && file.write(buffer, n) == n;
        } else {
            File f = SD.open("/bench/bench.txt", FILE_APPEND);
            ok = f && f.write(buffer, n) == n;
            if (f) f.close();
        }
        const uint32_t ms = millis() - t;
        esp_task_wdt_reset();
        if (!ok && ++failures > 3) break;
        written += n;
        ++ops;
        maxMs = max(maxMs, ms);
        size_t b = 0;
        while (b < 6 && ms >= edges[b]) ++b;
        ++buckets[b];
        for (int k = 0; k < 5; ++k) {
            if (ms > slowest[k]) {
                for (int m = 4; m > k; --m) { slowest[m] = slowest[m - 1]; slowestAt[m] = slowestAt[m - 1]; }
                slowest[k] = ms;
                slowestAt[k] = written;
                break;
            }
        }
    }
    t = millis();
    if (file) file.close();
    const uint32_t closeMs = millis() - t;
    const uint32_t elapsed = millis() - start;
    t = millis();
    SD.remove("/bench/bench.txt");
    const uint32_t removeAfterMs = millis() - t;
    UploadGuard::end();
    free(buffer);

    String json = String("{\"mode\":\"") + (stream ? "stream" : "append") + "\",\"bytes\":" + String(written) +
                  ",\"writeSize\":" + String(size) + ",\"operations\":" + String(ops) + ",\"failures\":" + String(failures) +
                  ",\"elapsedMs\":" + String(elapsed) + ",\"kBps\":" + String(elapsed ? written / elapsed : 0) +
                  ",\"maxMs\":" + String(maxMs) + ",\"closeMs\":" + String(closeMs) +
                  ",\"removeBeforeMs\":" + String(removeBeforeMs) + ",\"removeAfterMs\":" + String(removeAfterMs) +
                  ",\"histogram\":{\"lt10\":" + String(buckets[0]) + ",\"lt50\":" + String(buckets[1]) + ",\"lt250\":" + String(buckets[2]) +
                  ",\"lt1000\":" + String(buckets[3]) + ",\"lt4000\":" + String(buckets[4]) + ",\"lt8000\":" + String(buckets[5]) +
                  ",\"ge8000\":" + String(buckets[6]) + "},\"slowest\":[";
    for (int k = 0; k < 5 && slowest[k] > 0; ++k) {
        if (k) json += ",";
        json += "{\"ms\":" + String(slowest[k]) + ",\"atByte\":" + String(slowestAt[k]) + "}";
    }
    json += "]}";
    debugLog.print("SD bench: ");
    debugLog.println(json);
    server_.send(200, "application/json", json);
}

void KilnWebServer::sendDebugLog() {
    if (refuseUnlessDebugMode()) {
        return;
    }
    // ?files=1 lists the hourly SD logs; ?file=log_NNNNNN.txt downloads one.
    if (server_.hasArg("files")) {
        server_.send(200, "application/json", debugLog.listSdLogFiles());
        return;
    }
    if (server_.hasArg("file")) {
        File file = debugLog.openSdLogFile(server_.arg("file"));
        if (!file) {
            server_.send(404, "text/plain", "No such log file");
            return;
        }
        server_.streamFile(file, "text/plain");
        file.close();
        return;
    }
    if (server_.hasArg("source") && server_.arg("source") == "sd") {
        server_.send(200, "text/plain", debugLog.readSdLog());
    } else {
        server_.send(200, "text/plain", debugLog.text());
    }
}

void KilnWebServer::sendStatus() {
    const char* mode = controller_.mode() == KilnController::Mode::Automatic ? "automatic" : controller_.mode() == KilnController::Mode::Profile ? "profile" : "manual";
    const float targetFahrenheit = controller_.targetFahrenheit();
    const bool sdMounted = profiles_.checkMounted();
    const unsigned long sdSizeMB = sdMounted ? static_cast<unsigned long>(profiles_.cardSize() / (1024 * 1024)) : 0;

    String json = "{\"mode\":\"" + String(mode) +
                  "\",\"targetFahrenheit\":" + String(targetFahrenheit, 1) +
                  ",\"profileState\":" + String(static_cast<int>(controller_.profileState())) +
                  ",\"wifiState\":\"" + wifi_.stateName() +
                  "\",\"ip\":\"" + wifi_.ipAddress() +
                  "\",\"wifiSignalDbm\":" + String(wifi_.signalDbm()) +
                  ",\"clock\":" + KilnClock::statusJson() +
                  ",\"firmwareVersion\":\"" KILN_FIRMWARE_VERSION
                  "\",\"sdMounted\":" + String(sdMounted ? "true" : "false") +
                  ",\"sdSizeMB\":" + String(sdSizeMB) +
                  ",\"sdLogEnabled\":" + String(debugLog.isSdLoggingEnabled() ? "true" : "false") +
                  ",\"logRetentionHours\":" + String(debugLog.retentionHours()) +
                  ",\"debugMode\":" + String(DebugMode::enabled() ? "true" : "false");
    if (DebugMode::enabled()) {
        json += ",\"sdTiming\":" + SdTiming::summaryJson();
    }
    if (espNow_ != nullptr) {
        json += ",\"espNowPaired\":" + String(espNow_->isPaired() ? "true" : "false") +
                ",\"espNowRemote\":\"" + espNow_->pairedRemoteMacString() +
                "\",\"espNowLinkActive\":" + String(espNow_->remoteLinkActive(millis()) ? "true" : "false");
    }
    float controlTemperature = 0.0F;
    const bool hasControlTemperature = controller_.controlTemperature(controlTemperature);
    json += ",\"outputPercent\":" + String(controller_.outputPercent(), 1) +
            ",\"controlTemperatureFahrenheit\":" + (hasControlTemperature ? String(controlTemperature, 1) : String("null")) +
            ",\"pid\":{\"p\":" + String(controller_.pid().proportionalTerm(), 1) +
            ",\"i\":" + String(controller_.pid().integralTerm(), 1) +
            ",\"d\":" + String(controller_.pid().derivativeTerm(), 1) + "}";
    if (controller_.mode() == KilnController::Mode::Profile) {
        const auto& executor = controller_.profileExecutor();
        const SegmentPhase phase = executor.phase(millis());
        json += ",\"profileSegment\":" + String(static_cast<unsigned>(executor.segmentIndex())) +
                ",\"profilePhase\":\"" + String(phase == SegmentPhase::Ramping ? "ramping" : phase == SegmentPhase::Holding ? "holding" : "waiting") +
                "\",\"profileHoldForced\":" + String(executor.holdStartedWithoutReachingTarget() ? "true" : "false");
    }
    if (firingLogger_ != nullptr) {
        json += ",\"firingLog\":\"" + firingLogger_->activeFileName() + "\"";
    }
    if (firmwareUpdater_ != nullptr) {
        json += ",\"firmwareUpdate\":\"" + String(firmwareUpdateResultName(firmwareUpdater_->lastResult())) + "\"";
    }
    const uint32_t faults = controller_.faults();
    json += ",\"faults\":" + String(faults) +
            ",\"heatingPermitted\":" + String(controller_.heatingPermitted() ? "true" : "false") +
            ",\"sensorsHealthy\":" + String(controller_.safety().sensorsHealthy() ? "true" : "false") +
            ",\"maxTemperatureFahrenheit\":" + String(controller_.safety().config().maxTemperatureFahrenheit, 0) +
            ",\"faultNames\":[";
    bool firstFault = true;
    for (uint32_t bit = 1; bit != 0; bit <<= 1) {
        if ((faults & bit) == 0) continue;
        if (!firstFault) json += ",";
        firstFault = false;
        json += "\"";
        appendJsonString(json, safetyFaultName(static_cast<SafetyFault>(bit)));
        json += "\"";
    }
    json += "]";
    json += ",\"sensors\":[";
    for (size_t index = 0; index < controller_.sensorCount(); ++index) {
        if (index > 0) json += ",";
        const auto& reading = controller_.sample(index);
        json += "{\"valid\":" + String(reading.valid ? "true" : "false") +
                ",\"fahrenheit\":" + String(reading.fahrenheit, 1) +
                ",\"fault\":\"" + String(thermocoupleFaultReasonName(reading.fault)) + "\"}";
    }
    json += "]}";
    server_.send(200, "application/json", json);
}

void KilnWebServer::sendProfiles() {
    constexpr size_t kMaxListProfiles = 32;
    static HeatingProfile profiles[kMaxListProfiles];
    size_t count = 0;
    const HeatingProfileRepositoryError result = profiles_.list(profiles, kMaxListProfiles, count);
    if (result != HeatingProfileRepositoryError::None) {
        server_.send(500, "application/json", "{\"ok\":false,\"error\":\"profile storage\"}");
        return;
    }
    String json = "[";
    for (size_t index = 0; index < count; ++index) {
        if (index > 0) json += ",";
        json += "{\"id\":" + String(profiles[index].id) + ",\"name\":\"";
        appendJsonString(json, profiles[index].name);
        json += "\",\"application\":\"";
        appendJsonString(json, profiles[index].application);
        json += "\",\"description\":\"";
        appendJsonString(json, profiles[index].description);
        json += "\",\"durationSeconds\":" + String(profiles[index].totalDurationSeconds(), 0) + "}";
    }
    json += "]";
    server_.send(200, "application/json", json);
}

void KilnWebServer::sendProfile() {
    HeatingProfile profile;
    const HeatingProfileRepositoryError result = profiles_.load(server_.arg("id").toInt(), profile);
    if (result != HeatingProfileRepositoryError::None) {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"profile not found\"}");
        return;
    }
    String json = "{\"id\":" + String(profile.id) + ",\"name\":\"";
    appendJsonString(json, profile.name);
    json += "\",\"application\":\"";
    appendJsonString(json, profile.application);
    json += "\",\"description\":\"";
    appendJsonString(json, profile.description);
    json += "\",\"durationSeconds\":" + String(profile.totalDurationSeconds(), 0);
    json += ",\"segments\":[";
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        if (index > 0) json += ",";
        const HeatingSegment& segment = profile.segments[index];
        json += "{\"name\":\"";
        appendJsonString(json, segment.name);
        json += "\",\"type\":\"" + String(segmentTypeName(segment.type)) + "\",\"targetFahrenheit\":" + String(segment.targetFahrenheit, 1) + ",\"rateFahrenheitPerHour\":" + String(segment.rateFahrenheitPerHour, 1) + ",\"durationMinutes\":" + String(segment.durationMinutes) + "}";
    }
    json += "]}";
    server_.send(200, "application/json", json);
}

void KilnWebServer::sendProfileExport() {
    HeatingProfile profile;
    if (profiles_.load(server_.arg("id").toInt(), profile) != HeatingProfileRepositoryError::None) {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"profile not found\"}");
        return;
    }
    JsonDocument document;
    document["format"] = "kilnmanager-profile";
    document["version"] = 1;
    JsonObject exported = document["profile"].to<JsonObject>();
    exported["name"] = profile.name;
    exported["application"] = profile.application;
    exported["description"] = profile.description;
    JsonArray segments = exported["segments"].to<JsonArray>();
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        const HeatingSegment& segment = profile.segments[index];
        JsonObject value = segments.add<JsonObject>();
        value["name"] = segment.name;
        value["type"] = segmentTypeName(segment.type);
        value["value"] = segment.targetFahrenheit;
        value["rate"] = segment.rateFahrenheitPerHour;
        value["unit"] = "F";
        value["durationMinutes"] = segment.durationMinutes;
    }
    String json;
    serializeJson(document, json);
    server_.sendHeader("Content-Disposition", "attachment; filename=kilnmanager-profile.json");
    server_.send(200, "application/json", json);
}

void KilnWebServer::handleProfileSave() {
    HeatingProfile profile;
    profile.id = server_.arg("id").toInt();
    copyArgument(server_, "name", profile.name, sizeof(profile.name));
    copyArgument(server_, "application", profile.application, sizeof(profile.application));
    copyArgument(server_, "description", profile.description, sizeof(profile.description));
    profile.segmentCount = min(static_cast<size_t>(server_.arg("segmentCount").toInt()), HeatingProfileLimits::kMaxSegments);
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        const String prefix = "segment" + String(index) + "_";
        copyArgument(server_, (prefix + "name").c_str(), profile.segments[index].name, sizeof(profile.segments[index].name));
        profile.segments[index].type = segmentTypeFromName(server_.arg(prefix + "type"));
        if (!convertInputToFahrenheit(server_.arg(prefix + "value"), server_.arg(prefix + "unit"), profile.segments[index].targetFahrenheit, false) ||
            !convertInputToFahrenheit(server_.arg(prefix + "rate"), server_.arg(prefix + "unit"), profile.segments[index].rateFahrenheitPerHour, true)) {
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"value and unit are required\"}");
            return;
        }
        profile.segments[index].durationMinutes = server_.arg(prefix + "durationMinutes").toInt();
    }
    const HeatingProfileRepositoryError result = profiles_.save(profile, profile.id != 0);
    if (result != HeatingProfileRepositoryError::None) {
        if (result == HeatingProfileRepositoryError::InvalidProfile) {
            const HeatingProfileValidationResult validation = profile.validate();
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"" + String(profileValidationErrorName(validation.error)) + "\"}");
        } else {
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"profile storage\"}");
        }
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true,\"id\":" + String(profile.id) + "}");
}

void KilnWebServer::handleProfileImport() {
    JsonDocument document;
    const DeserializationError parseError = deserializeJson(document, server_.arg("plain"));
    const char* format = document["format"] | "";
    const int version = document["version"] | 0;
    if (parseError || strcmp(format, "kilnmanager-profile") != 0 || version != 1) {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid profile document\"}");
        return;
    }

    JsonObject source = document["profile"].as<JsonObject>();
    JsonArray sourceSegments = source["segments"].as<JsonArray>();
    if (source.isNull() || sourceSegments.isNull() || sourceSegments.size() > HeatingProfileLimits::kMaxSegments) {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid profile document\"}");
        return;
    }

    HeatingProfile profile;
    strncpy(profile.name, source["name"] | "", sizeof(profile.name) - 1);
    strncpy(profile.application, source["application"] | "General", sizeof(profile.application) - 1);
    strncpy(profile.description, source["description"] | "", sizeof(profile.description) - 1);
    profile.name[sizeof(profile.name) - 1] = '\0';
    profile.application[sizeof(profile.application) - 1] = '\0';
    profile.description[sizeof(profile.description) - 1] = '\0';
    profile.segmentCount = sourceSegments.size();
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        JsonObject sourceSegment = sourceSegments[index].as<JsonObject>();
        profile.segments[index].type = segmentTypeFromName(String(sourceSegment["type"] | "ramp"));
        String defaultName = String(segmentTypeName(profile.segments[index].type)) + " " + String(index + 1);
        strncpy(profile.segments[index].name, sourceSegment["name"] | defaultName.c_str(), sizeof(profile.segments[index].name) - 1);
        profile.segments[index].name[sizeof(profile.segments[index].name) - 1] = '\0';
        const String unit = sourceSegment["unit"] | "";
        if (!convertInputToFahrenheit(String(sourceSegment["value"] | 0.0F), unit, profile.segments[index].targetFahrenheit, false) ||
            !convertInputToFahrenheit(String(sourceSegment["rate"] | 0.0F), unit, profile.segments[index].rateFahrenheitPerHour, true)) {
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"value, rate, and unit are required\"}");
            return;
        }
        profile.segments[index].durationMinutes = sourceSegment["durationMinutes"] | 0U;
    }
    const HeatingProfileRepositoryError result = profiles_.save(profile, false);
    if (result != HeatingProfileRepositoryError::None) {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"profile rejected\"}");
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true,\"id\":" + String(profile.id) + "}");
}

void KilnWebServer::handleProfileDelete() {
    const HeatingProfileRepositoryError result = profiles_.remove(server_.arg("id").toInt());
    server_.send(result == HeatingProfileRepositoryError::None ? 200 : 404, "application/json", result == HeatingProfileRepositoryError::None ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"profile not found\"}");
}

void KilnWebServer::handleProfileStart() {
    HeatingProfile profile;
    const bool loaded = profiles_.load(server_.arg("id").toInt(), profile) == HeatingProfileRepositoryError::None;
    if (!loaded) {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"profile not found\"}");
        return;
    }
    if (!controller_.heatingPermitted()) {
        server_.send(409, "application/json", "{\"ok\":false,\"error\":\"safety fault or thermocouple not ready\"}");
        return;
    }
    const bool started = controller_.startProfile(profile, millis());
    server_.send(started ? 202 : 400, "application/json", started ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"profile cannot start (check targets against the safety maximum)\"}");
}

void KilnWebServer::handleProfilePause() {
    controller_.pauseProfile(millis());
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleProfileResume() {
    controller_.resumeProfile(millis());
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleMode() {
    const String mode = server_.arg("mode");
    controller_.setMode(mode == "automatic" ? KilnController::Mode::Automatic : KilnController::Mode::Manual);
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleTarget() {
    float targetFahrenheit = 0.0F;
    if (!convertInputToFahrenheit(server_.arg("value"), server_.arg("unit"), targetFahrenheit, false)) {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"value and unit are required\"}");
        return;
    }
    if (!controller_.setTargetFahrenheit(targetFahrenheit)) {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"target exceeds safety maximum\"}");
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleCoils() {
    if (!controller_.setManualPower(server_.arg("enabled").toInt() != 0, server_.arg("power").toFloat())) {
        server_.send(409, "application/json", "{\"ok\":false,\"error\":\"heating not permitted (safety fault or thermocouple not ready)\"}");
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleStop() {
    controller_.stop();
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::sendWiFiStatus() {
    String json = "{\"state\":\"" + String(wifi_.stateName()) + "\",\"ip\":\"" + wifi_.ipAddress() + "\",\"setupSsid\":\"" + wifi_.setupSsid() + "\",\"setupMode\":" + String(wifi_.isSetupMode() ? "true" : "false") + ",\"signalDbm\":" + String(wifi_.signalDbm()) + "}";
    server_.send(200, "application/json", json);
}

void KilnWebServer::sendWiFiScan() {
    server_.send(200, "application/json", "{\"scanning\":" + String(wifi_.scanInProgress() ? "true" : "false") + ",\"networks\":" + wifi_.scanResultsJson() + "}");
}

void KilnWebServer::handleWiFiScan() {
    const bool accepted = wifi_.startScan();
    server_.send(accepted ? 202 : 409, "application/json", accepted ? "{\"ok\":true}" : "{\"ok\":false}");
}

void KilnWebServer::handleWiFiConnect() {
    const bool accepted = wifi_.connect(server_.arg("ssid"), server_.arg("password"));
    server_.send(accepted ? 202 : 400, "application/json", accepted ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"invalid credentials\"}");
}

void KilnWebServer::handleClearFaults() {
    const SafetyClearResult result = controller_.clearFaults();
    const bool ok = result == SafetyClearResult::Cleared || result == SafetyClearResult::NothingToClear;
    String json = ok ? "{\"ok\":true,\"result\":\"" : "{\"ok\":false,\"error\":\"";
    appendJsonString(json, safetyClearResultName(result));
    json += "\"}";
    server_.send(ok ? 200 : 409, "application/json", json);
}

void KilnWebServer::setFiringLogger(FiringLogger* firingLogger) { firingLogger_ = firingLogger; }

void KilnWebServer::sendFiringLogs() {
    if (firingLogger_ == nullptr || !firingLogger_->enabled()) {
        server_.send(503, "application/json", "{\"ok\":false,\"error\":\"firing logs unavailable (SD card)\"}");
        return;
    }
    server_.send(200, "application/json", firingLogger_->listJson());
}

void KilnWebServer::sendFiringLog() {
    const String name = server_.arg("name");
    File file = firingLogger_ != nullptr ? firingLogger_->openForRead(name) : File();
    if (!file) {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"firing log not found\"}");
        return;
    }
    // name is validated as firing_NNNNN.csv by openForRead
    server_.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
    server_.streamFile(file, "text/csv");
    file.close();
}

void KilnWebServer::setEspNowService(EspNowKilnService* espNow) { espNow_ = espNow; }

void KilnWebServer::handleEspNowUnpair() {
    if (espNow_ == nullptr) {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"espnow unavailable\"}");
        return;
    }
    espNow_->unpair();
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleWiFiOffline() {
    const bool ok = wifi_.useOffline();
    server_.send(ok ? 200 : 409, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"only from setup\"}");
}

// POST /api/clock: epochMs (browser time, ms since 1970 UTC), force=1, zone (IANA name), tz (POSIX rule),
// setZone=always|ifUnset. The time is applied only without internet time, and only if the clock is
// unset unless force=1 (setup page, "Use this device's time"). Page loads send it automatically.
void KilnWebServer::handleClock() {
    bool timeApplied = false;
    bool zoneApplied = false;
    if (server_.hasArg("zone") && server_.hasArg("tz")) {
        const bool always = server_.arg("setZone") == "always";
        if (always || KilnClock::zoneName().isEmpty()) {
            zoneApplied = KilnClock::setZone(server_.arg("zone"), server_.arg("tz"));
        }
    }
    if (server_.hasArg("epochMs") && (server_.arg("force") == "1" || !KilnClock::isSet())) {
        timeApplied = KilnClock::setFromDevice(strtoull(server_.arg("epochMs").c_str(), nullptr, 10));
    }
    server_.send(200, "application/json", String("{\"ok\":true,\"timeApplied\":") + (timeApplied ? "true" : "false") +
                 ",\"zoneApplied\":" + (zoneApplied ? "true" : "false") + ",\"clock\":" + KilnClock::statusJson() + "}");
}

void KilnWebServer::handleWiFiReset() {
    wifi_.clearCredentials();
    server_.send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------------------------
// Firmware updates (admin password protected)
// ---------------------------------------------------------------------------------------------

namespace {
constexpr char kAdminRealm[] = "KilnManager admin";
}

void KilnWebServer::setFirmwareUpdater(FirmwareUpdater* updater, AdminPassword* adminPassword) {
    firmwareUpdater_ = updater;
    adminPassword_ = adminPassword;
}

// HTTP Basic authentication against the admin password; the user name is ignored.
bool KilnWebServer::isAuthorized() {
    if (adminPassword_ == nullptr || !adminPassword_->isSet() || !server_.hasHeader("Authorization")) {
        return false;
    }
    const String header = server_.header("Authorization");
    if (!header.startsWith("Basic ")) {
        return false;
    }
    if (lastAuthFailureMs_ != 0 && millis() - lastAuthFailureMs_ < 1000) {
        return false; // slow down password guessing
    }
    const String encoded = header.substring(6);
    unsigned char decoded[200];
    size_t decodedLength = 0;
    if (encoded.length() > 260 ||
        mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &decodedLength, reinterpret_cast<const unsigned char*>(encoded.c_str()), encoded.length()) != 0) {
        lastAuthFailureMs_ = millis();
        return false;
    }
    decoded[decodedLength] = '\0';
    const char* colon = strchr(reinterpret_cast<const char*>(decoded), ':');
    const bool ok = colon != nullptr && adminPassword_->verify(String(colon + 1));
    memset(decoded, 0, sizeof(decoded));
    if (!ok) {
        lastAuthFailureMs_ = millis();
    }
    return ok;
}

void KilnWebServer::sendFirmwareStatus() {
    String json = "{\"version\":\"" KILN_FIRMWARE_VERSION "\"";
    if (firmwareUpdater_ != nullptr) {
        json += ",\"slot\":\"";
        appendJsonString(json, firmwareUpdater_->runningSlot());
        json += "\",\"onTrial\":" + String(firmwareUpdater_->pendingVerification() ? "true" : "false");
        if (firmwareUpdater_->pendingVerification()) {
            // Trial timing (ms since boot) so the page can show validation progress.
            const BootValidationConfig& trial = firmwareUpdater_->trialConfig();
            json += ",\"trial\":{\"elapsedMs\":" + String(millis()) + ",\"healthyAfterMs\":" + String(trial.healthyAfterMs) +
                    ",\"deadlineMs\":" + String(trial.deadlineMs) + ",\"wifiConnected\":" +
                    String(wifi_.state() == WiFiProvisioningManager::State::Connected ? "true" : "false") + "}";
        }
        json += ",\"blocked\":\"";
        appendJsonString(json, firmwareUpdateBlockMessage(firmwareUpdater_->blockReason()));
        json += "\",\"lastUpdate\":{\"result\":\"";
        appendJsonString(json, firmwareUpdateResultName(firmwareUpdater_->lastResult()));
        json += "\",\"from\":\"";
        appendJsonString(json, firmwareUpdater_->lastFromVersion().c_str());
        json += "\",\"to\":\"";
        appendJsonString(json, firmwareUpdater_->lastToVersion().c_str());
        json += "\",\"reason\":\"";
        appendJsonString(json, firmwareUpdater_->lastFailureReason().c_str());
        json += "\"}";
    }
    json += ",\"passwordSet\":" + String(adminPassword_ != nullptr && adminPassword_->isSet() ? "true" : "false") + "}";
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(200, "application/json", json);
}

// First use: anyone on the network may set the password (like pairing, trust on first use).
// Afterwards changing it needs the current password.
void KilnWebServer::handleAdminPassword() {
    if (adminPassword_ == nullptr) {
        server_.send(503, "application/json", "{\"error\":\"Unavailable\"}");
        return;
    }
    if (adminPassword_->isSet() && !isAuthorized()) {
        server_.requestAuthentication(BASIC_AUTH, kAdminRealm, "{\"error\":\"Admin password required\"}");
        return;
    }
    String error;
    if (!adminPassword_->set(server_.arg("password"), error)) {
        String json = "{\"error\":\"";
        appendJsonString(json, error.c_str());
        json += "\"}";
        server_.send(400, "application/json", json);
        return;
    }
    debugLog.println("Admin password set.");
    server_.send(200, "application/json", "{\"ok\":true}");
}

void KilnWebServer::handleFirmwareUploadChunk() {
    HTTPUpload& upload = server_.upload();
    esp_task_wdt_reset(); // the whole upload runs inside one loop() pass
    switch (upload.status) {
    case UPLOAD_FILE_START:
        uploadInstallStarted_ = false;
        uploadInstalled_ = false;
        uploadError_ = "";
        uploadStartedMs_ = millis();
        if (firmwareUpdater_ == nullptr) {
            uploadError_ = "Firmware updates are not available.";
        } else if (!isAuthorized()) {
            uploadError_ = "Admin password required.";
        } else if (firmwareUpdater_->beginInstall(uploadError_)) {
            uploadInstallStarted_ = true;
            UploadGuard::begin(server_.client().fd());
        }
        if (!uploadInstallStarted_) {
            // Refuse the rest of the body instead of reading (and blocking the control loop) for it.
            debugLog.print("Firmware upload refused: ");
            debugLog.println(uploadError_);
            server_.client().stop();
        }
        break;
    case UPLOAD_FILE_WRITE:
        UploadGuard::noteData();
        if (uploadInstallStarted_ && uploadError_.length() == 0) {
            firmwareUpdater_->writeChunk(upload.buf, upload.currentSize, uploadError_);
        }
        break;
    case UPLOAD_FILE_END:
        if (uploadInstallStarted_ && uploadError_.length() == 0) {
            uploadInstalled_ = firmwareUpdater_->finishInstall(uploadError_);
        }
        UploadGuard::end();
        break;
    case UPLOAD_FILE_ABORTED:
        UploadGuard::end();
        if (firmwareUpdater_ != nullptr) {
            firmwareUpdater_->abortInstall();
        }
        if (uploadError_.length() == 0) {
            uploadError_ = UploadGuard::stalled() ? "The upload stopped: nothing arrived for 20 seconds." : "The upload was interrupted.";
        }
        debugLog.print("Firmware upload aborted: ");
        debugLog.println(uploadError_);
        break;
    }
}

void KilnWebServer::handleFirmwareUploadDone() {
    UploadGuard::end(); // in case the body ended without END/ABORTED
    if (uploadInstalled_) {
        server_.send(200, "application/json", "{\"ok\":true,\"restarting\":true}");
        delay(500); // let the response leave before restarting
        debugLog.flush();
        ESP.restart();
        return;
    }
    if (firmwareUpdater_ != nullptr) {
        firmwareUpdater_->abortInstall();
    }
    if (uploadError_.length() == 0) {
        uploadError_ = "No firmware file was received.";
    }
    // A long upload kept the control loop (and the thermocouple reads) waiting; restart into the current
    // firmware rather than resume with stale readings. The kiln was idle, so nothing is interrupted.
    const bool restart = uploadInstallStarted_ && millis() - uploadStartedMs_ > 5000;
    String json = "{\"error\":\"";
    appendJsonString(json, uploadError_.c_str());
    json += "\",\"restarting\":" + String(restart ? "true" : "false") + "}";
    server_.send(400, "application/json", json);
    uploadInstallStarted_ = false;
    if (restart) {
        delay(500);
        debugLog.flush();
        ESP.restart();
    }
}

void KilnWebServer::sendFirmwarePage() {
    if (adminPassword_ != nullptr && adminPassword_->isSet() && !isAuthorized()) {
        server_.requestAuthentication(BASIC_AUTH, kAdminRealm, "Admin password required. Any user name works.");
        return;
    }
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(200, "text/html", R"HTML(
<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Kiln Manager Firmware</title><style>
body{font-family:system-ui,sans-serif;max-width:640px;margin:2rem auto;padding:0 1rem;background:#f4f1ea;color:#24231f}
main{background:white;padding:1.5rem;border:1px solid #d7d0c2;border-radius:8px}h1{margin-top:0}h2{font-size:1.1rem;margin-top:1.6rem}
label{display:block;margin-top:.8rem;font-weight:600}input,button{font:inherit;padding:.55rem;margin-top:.35rem}
input[type=password]{width:100%;box-sizing:border-box}button{cursor:pointer}.note{color:#6b665b;font-size:.92rem}
#blocked{color:#a92323;font-weight:600}.notice{padding:.8rem 1rem;border-radius:6px;margin:1rem 0}
.notice.bad{background:#fbe9e7;border:1px solid #e0a39a;color:#7a1d12}.notice.good{background:#e9f4ea;border:1px solid #a7cfa9;color:#1f4d22}
.notice.info{background:#eef2f8;border:1px solid #b5c3d9;color:#25364f}
.stages{list-style:none;padding:0;margin:1.2rem 0}.stages li{display:flex;gap:.75rem;align-items:flex-start;margin:.8rem 0;color:#8a8477}
.stages li.active,.stages li.done,.stages li.failed{color:#24231f}.stages li>div{flex:1}
.stages .icon{flex:0 0 1.15rem;height:1.15rem;margin-top:.15rem;border-radius:50%;border:2px solid #cfc8b8;box-sizing:border-box;position:relative}
.stages li.active .icon{border-color:#e3dccd;border-top-color:#b5541c;animation:spin .9s linear infinite}
.stages li.done .icon{border:none;background:#2e7d32}.stages li.failed .icon{border:none;background:#a92323}
.stages li.done .icon:after,.stages li.failed .icon:after{position:absolute;inset:0;text-align:center;line-height:1.15rem;color:#fff;font-size:.75rem;font-weight:700}
.stages li.done .icon:after{content:'\2713'}.stages li.failed .icon:after{content:'\2715'}
.stages .label{font-weight:600;display:block}.stages .detail{display:block;font-size:.9rem;color:#6b665b;margin-top:.1rem}
.stages progress{width:100%;margin-top:.35rem}@keyframes spin{to{transform:rotate(360deg)}}#msg{font-weight:600;min-height:1.4rem}progress{width:100%;margin-top:.6rem}
</style></head><body><main><h1>Firmware</h1>
<p>Running version <strong id="version">...</strong> <span class="note" id="slot"></span></p>
<div id="lastUpdate" class="notice" hidden></div>
<section id="create" hidden><h2>Create an admin password</h2>
<p class="note">Firmware updates need an admin password. Choose one now (8 to 64 characters) and keep it somewhere safe.
If it is lost, it can only be reset over USB.</p>
<label>Password<input id="newPassword" type="password" autocomplete="new-password"></label>
<label>Repeat password<input id="newPassword2" type="password" autocomplete="new-password"></label>
<button onclick="savePassword()">Save password</button></section>
<section id="update" hidden><h2>Install an update</h2>
<p class="note">Choose a KilnManager controller firmware file (.bin). The kiln must be idle and below 150 F.
The controller restarts into the new firmware and keeps it once it is back on Wi-Fi for a minute; otherwise it
returns to the current version on its own.</p>
<p id="blocked"></p>
<input id="file" type="file" accept=".bin"><br><button id="install" onclick="upload()">Install</button>
<ol id="stages" class="stages" hidden>
<li id="st-upload"><span class="icon"></span><div><span class="label">Uploading firmware</span><span class="detail"></span><progress max="100" value="0" hidden></progress></div></li>
<li id="st-restart"><span class="icon"></span><div><span class="label">Restarting and reconnecting to Wi-Fi</span><span class="detail"></span></div></li>
<li id="st-validate"><span class="icon"></span><div><span class="label">Running firmware validation</span><span class="detail"></span><progress max="100" value="0" hidden></progress></div></li>
</ol></section>
<p id="msg"></p>
<section id="remote" hidden><h2>Update the remote</h2>
<p>Remote firmware <strong id="rVersion">...</strong> <span class="note" id="rLink"></span></p>
<div id="rNotice" class="notice" hidden></div>
<p class="note">Choose a KilnManager remote firmware file (.bin). It is stored on the controller's SD card and sent to the
paired remote over its wireless link, which takes a few minutes. Keep the remote switched on and near the kiln. The remote
keeps the new firmware once it is talking to the kiln again; otherwise it returns to its current version on its own.</p>
<p id="rBlocked" style="color:#a92323;font-weight:600"></p>
<p class="note" id="rStaged"></p>
<input id="rFile" type="file" accept=".bin"><br><button id="rInstall" onclick="remoteInstall()">Install on remote</button>
<button id="rCancel" onclick="remoteCancel()" hidden>Cancel</button>
<ol id="rStages" class="stages" hidden>
<li id="st-rupload"><span class="icon"></span><div><span class="label">Uploading to the controller</span><span class="detail"></span><progress max="100" value="0" hidden></progress></div></li>
<li id="st-rsend"><span class="icon"></span><div><span class="label">Sending to the remote</span><span class="detail"></span><progress max="100" value="0" hidden></progress></div></li>
<li id="st-rrestart"><span class="icon"></span><div><span class="label">Remote restarting and reconnecting to the kiln</span><span class="detail"></span></div></li>
<li id="st-rvalidate"><span class="icon"></span><div><span class="label">Running firmware validation</span><span class="detail"></span><progress max="100" value="0" hidden></progress></div></li>
</ol><p id="rMsg" style="font-weight:600"></p></section>
<section id="change" hidden><h2>Change admin password</h2>
<label>New password<input id="changePassword" type="password" autocomplete="new-password"></label>
<button onclick="changePassword()">Change password</button></section>
<p class="note"><a href="/">Back to Kiln Manager</a></p>
</main><script>
const $=id=>document.getElementById(id);const sleep=ms=>new Promise(r=>setTimeout(r,ms));
async function status(){return (await fetch('/api/firmware/status',{cache:'no-store'})).json()}
function esc(t){return String(t).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
function describe(s){const u=s.lastUpdate||{};const to=u.to?'version '+esc(u.to):'the new firmware';
// A record that does not match the running version is stale (the firmware was since changed over USB).
if((u.result==='succeeded'&&u.to&&u.to!==s.version)||(u.result==='rolled_back'&&u.from&&u.from!==s.version))return null;
if(u.result==='rolled_back')return['bad','<strong>The last update did not install.</strong> Updating to '+to+' failed: '+esc(u.reason||'it was not confirmed working')+'. The controller went back to version '+esc(s.version)+', which is running now. Nothing else changed, and you can try the update again.'];
if(u.result==='on_trial')return['info','Version '+esc(s.version)+' was just installed and is on trial. It is kept once it has been on Wi-Fi for a minute; if anything goes wrong first, the controller goes back to version '+esc(u.from||'the previous one')+'.'];
if(u.result==='succeeded')return['good','The last update installed and was confirmed: version '+esc(u.from||'?')+' to '+esc(u.to||s.version)+'.'];
return null}
function showNotice(s){const n=describe(s);const el=$('lastUpdate');if(!n){el.hidden=true;return}el.className='notice '+n[0];el.innerHTML=n[1];el.hidden=false}
async function load(){const s=await status();$('version').textContent=s.version;$('slot').textContent='('+s.slot+(s.onTrial?', on trial':'')+')';showNotice(s);
if(!s.passwordSet){$('create').hidden=false;return}$('update').hidden=false;$('change').hidden=false;loadRemote();
$('blocked').textContent=s.blocked||'';$('install').disabled=!!s.blocked||s.onTrial;if(s.onTrial&&!following)follow(s)}
async function postPassword(value){const r=await fetch('/api/admin/password',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({password:value})});
let j={};try{j=await r.json()}catch(e){}return r.ok?'':(j.error||('Error '+r.status))}
async function savePassword(){if($('newPassword').value!==$('newPassword2').value){$('msg').textContent='The passwords do not match.';return}
const e=await postPassword($('newPassword').value);if(e){$('msg').textContent=e;return}$('msg').textContent='Saved. Your browser will now ask for it (any user name).';await sleep(1200);location.reload()}
async function changePassword(){const e=await postPassword($('changePassword').value);$('msg').textContent=e||'Password changed. Your browser may ask for the new one.'}
// --- Install progress: three stages, each pending / active / done / failed ---
let following=false;
function stage(id,state,detail,percent){const li=$('st-'+id);li.className=state;if(detail!==undefined)li.querySelector('.detail').textContent=detail;
const bar=li.querySelector('progress');if(bar){bar.hidden=percent===undefined;if(percent!==undefined)bar.value=percent}}
function resetStages(){$('stages').hidden=false;for(const id of ['upload','restart','validate'])stage(id,'',' ')}
function upload(){const f=$('file').files[0];if(!f){$('msg').textContent='Choose a firmware file first.';return}
const fd=new FormData();fd.append('firmware',f,f.name);const x=new XMLHttpRequest();x.open('POST','/api/firmware');
$('install').disabled=true;$('msg').textContent='';resetStages();stage('upload','active','Sending '+f.name,0);
x.upload.onprogress=e=>{if(e.lengthComputable){const pct=Math.round(e.loaded*100/e.total);stage('upload','active',pct<100?pct+'% sent':'Checking and installing...',pct)}};
x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}
if(x.status===200){stage('upload','done','Installed',100);follow(null)}
else{stage('upload','failed',(j.error||('Error '+x.status))+(j.restarting?' The controller is restarting with its current firmware.':' The current firmware is unchanged.'));$('install').disabled=false}};
x.onerror=async()=>{let why='';try{const s=await status();why=s.blocked||''}catch(e){}stage('upload','failed',(why||'The upload was refused or interrupted.')+' The current firmware is unchanged.');$('install').disabled=false};
x.send(fd)}
// Follows the restart and the trial until the new firmware is kept or rolled back. The trial deadline is
// 5 minutes, so give up a little after that. Called after an install, or on page load during a trial.
async function follow(initial){following=true;$('install').disabled=true;$('stages').hidden=false;
if(initial){stage('upload','done','Installed');stage('restart','done','Back on Wi-Fi')}
else{stage('restart','active','The controller is restarting into the new firmware...');await sleep(4000)}
let validating=!!initial;const start=Date.now();let s=initial;
while(Date.now()-start<420000){
if(!s){try{s=await status()}catch(e){s=null}}
if(!s){if(validating)stage('validate','active','The controller restarted during validation. Waiting for it to come back...');
else stage('restart','active','Waiting for the controller to come back on Wi-Fi...');await sleep(2000);continue}
const r=(s.lastUpdate||{}).result;$('version').textContent=s.version;$('slot').textContent='('+s.slot+(s.onTrial?', on trial':'')+')';
if(r==='rolled_back'){stage('restart','done');stage('validate','failed','Did not pass: '+((s.lastUpdate||{}).reason||'not confirmed working')+'. Back on version '+s.version+'.');finish(s,false);return}
if(r==='succeeded'&&!s.onTrial){stage('restart','done');stage('validate','done','Passed. Version '+s.version+' is installed.',100);finish(s,true);return}
if(s.onTrial&&s.trial){validating=true;stage('restart','done','Back on Wi-Fi as version '+s.version);const t=s.trial;
const pct=Math.min(100,Math.round(t.elapsedMs*100/t.healthyAfterMs));const left=Math.ceil((t.healthyAfterMs-t.elapsedMs)/1000);
stage('validate','active',left>0?'Checking that the new firmware runs and stays on Wi-Fi: about '+left+' s left':(t.wifiConnected?'Confirming...':'Waiting for the controller to reconnect to Wi-Fi...'),pct)}
s=null;await sleep(1000)}
stage(validating?'validate':'restart','failed','No answer yet. Reload this page in a few minutes to see the result.');following=false}
function finish(s,ok){following=false;showNotice(s);$('msg').textContent=ok?'Update complete.':'Update failed. See the message above.';load()}
// --- Remote firmware: stored on the SD card, sent over ESP-NOW, then the remote's own trial ---
let rFollowing=false;
async function rStatus(){return (await fetch('/api/remote-firmware/status',{cache:'no-store'})).json()}
function rDescribe(r){if(!r.known)return null;const to=r.to?'version '+esc(r.to):'the new firmware';
if((r.result==='succeeded'&&r.to&&r.to!==r.version)||(r.result==='rolled_back'&&r.from&&r.from!==r.version))return null;
if(r.result==='rolled_back')return['bad','<strong>The last remote update did not install.</strong> Updating to '+to+' failed: '+esc(r.reason||'it was not confirmed working')+'. The remote went back to version '+esc(r.version)+', which is running now. You can try again.'];
if(r.result==='on_trial')return['info','Version '+esc(r.version)+' was just installed on the remote and is on trial.'];
if(r.result==='succeeded')return['good','The last remote update installed and was confirmed: version '+esc(r.from||'?')+' to '+esc(r.to||r.version)+'.'];
return null}
function rShow(s){const r=s.remote||{};
$('rVersion').textContent=!r.paired?'(no remote paired)':r.known?r.version:'unknown';
$('rLink').textContent=r.paired?(r.linkActive?'(connected)':'(not connected)'):'';
const n=rDescribe(r);const el=$('rNotice');if(n){el.className='notice '+n[0];el.innerHTML=n[1];el.hidden=false}else el.hidden=true;
$('rStaged').textContent=s.staged?'Stored on the controller: version '+s.staged.version+'. Choose no file to send this one.':'';
$('rBlocked').textContent=s.blocked||''}
async function loadRemote(){let s;try{s=await rStatus()}catch(e){return}$('remote').hidden=false;rShow(s);
const t=s.transfer||{};$('rInstall').disabled=rFollowing;
if(!rFollowing&&(t.phase==='sending'||(t.phase==='installed'&&t.installedAgoSec<360)))rFollow(true)}
function rReset(){$('rStages').hidden=false;for(const id of ['rupload','rsend','rrestart','rvalidate'])stage(id,'',' ')}
function rDone(ok,text){rFollowing=false;$('rCancel').hidden=true;$('rInstall').disabled=false;$('rMsg').textContent=text;loadRemote()}
async function remoteInstall(){const f=$('rFile').files[0];$('rMsg').textContent='';
let s;try{s=await rStatus()}catch(e){$('rMsg').textContent='The controller did not answer.';return}
if(!f&&!s.staged){$('rMsg').textContent='Choose a remote firmware file first.';return}
$('rInstall').disabled=true;rReset();
if(f){const err=await rUpload(f);if(err){stage('rupload','failed',err+' Nothing was changed.');$('rInstall').disabled=false;return}}
else stage('rupload','done','Using the stored version '+s.staged.version);
const r=await fetch('/api/remote-firmware/send',{method:'POST'});let j={};try{j=await r.json()}catch(e){}
if(!r.ok){stage('rsend','failed',(j.error||('Error '+r.status))+' The remote is unchanged.');$('rInstall').disabled=false;return}
rFollow(false)}
function rUpload(f){return new Promise(resolve=>{const fd=new FormData();fd.append('firmware',f,f.name);const x=new XMLHttpRequest();
x.open('POST','/api/remote-firmware');stage('rupload','active','Sending '+f.name,0);
x.upload.onprogress=e=>{if(e.lengthComputable){const pct=Math.round(e.loaded*100/e.total);stage('rupload','active',pct<100?pct+'% sent':'Checking and storing...',pct)}};
x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}if(x.status===200){stage('rupload','done','Stored on the SD card',100);resolve('')}else resolve(j.error||('Error '+x.status))};
x.onerror=async()=>{let why='';try{why=(await rStatus()).blocked||''}catch(e){}resolve(why||'The upload was refused or interrupted.')};x.send(fd)})}
async function remoteCancel(){await fetch('/api/remote-firmware/cancel',{method:'POST'})}
// Follows sending, the remote's restart and its trial (healthy after 30 s, deadline 3 min).
async function rFollow(resumed){rFollowing=true;$('rInstall').disabled=true;$('rStages').hidden=false;
if(resumed)stage('rupload','done','Stored on the SD card');const start=Date.now();let target='';
while(Date.now()-start<600000){let s;try{s=await rStatus()}catch(e){await sleep(2000);continue}
const t=s.transfer||{},r=s.remote||{};if(t.version)target=t.version;rShow(s);
if(t.phase==='sending'){$('rCancel').hidden=false;stage('rsend','active',t.progress<100?t.progress+'% sent':'Remote is checking the firmware...',t.progress)}
else if(t.phase==='failed'){stage('rsend','failed',t.error+'. The remote is unchanged.');rDone(false,'Remote update failed.');return}
else if(t.phase==='installed'){$('rCancel').hidden=true;stage('rsend','done','Sent and installed',100);
const ready=t.installedAgoSec>=5&&r.known&&r.linkActive;
if(ready&&r.result==='rolled_back'){stage('rrestart','done');stage('rvalidate','failed','Did not pass: '+(r.reason||'not confirmed working')+'. Back on version '+r.version+'.');rDone(false,'Remote update failed. See the message above.');return}
if(ready&&r.version===target&&r.trialHealthySec>0){stage('rrestart','done','Back with the kiln as version '+r.version);
const left=r.trialHealthySec-r.trialElapsedSec;stage('rvalidate','active',left>0?'Checking that the new firmware runs and stays connected: about '+left+' s left':'Confirming...',Math.min(100,Math.round(r.trialElapsedSec*100/r.trialHealthySec)))}
else if(ready&&r.version===target&&r.result==='succeeded'){stage('rrestart','done');stage('rvalidate','done','Passed. Version '+r.version+' is installed on the remote.',100);rDone(true,'Remote update complete.');return}
else stage('rrestart','active',t.installedAgoSec<5?'The remote is restarting into the new firmware...':'Waiting for the remote to reconnect to the kiln...')}
else{rDone(false,'');return}
await sleep(1000)}
stage('rvalidate','failed','No answer yet. Reload this page in a few minutes to see the result.');rDone(false,'')}
load();
</script></body></html>)HTML");
}

// ---------------------------------------------------------------------------------------------
// Remote firmware (stored on the SD card, sent to the paired remote over ESP-NOW)
// ---------------------------------------------------------------------------------------------

void KilnWebServer::sendRemoteFirmwareStatus() {
    server_.sendHeader("Cache-Control", "no-store");
    if (remoteFirmware_ == nullptr) {
        server_.send(200, "application/json", "{\"storage\":false,\"staged\":null,\"remote\":{\"paired\":false},\"transfer\":{\"phase\":\"idle\"},\"blocked\":\"Remote updates need the SD card, which is not available.\"}");
        return;
    }
    server_.send(200, "application/json", remoteFirmware_->statusJson(millis()));
}

void KilnWebServer::handleRemoteFirmwareUploadChunk() {
    HTTPUpload& upload = server_.upload();
    esp_task_wdt_reset(); // the whole upload runs inside one loop() pass
    switch (upload.status) {
    case UPLOAD_FILE_START:
        remoteUploadStarted_ = false;
        remoteUploadStored_ = false;
        remoteUploadError_ = "";
        if (remoteFirmware_ == nullptr || !remoteFirmware_->storageAvailable()) {
            remoteUploadError_ = "Remote updates need the SD card, which is not available.";
        } else if (!isAuthorized()) {
            remoteUploadError_ = "Admin password required.";
        } else if (remoteFirmware_->beginStage(remoteUploadError_)) {
            remoteUploadStarted_ = true;
            UploadGuard::begin(server_.client().fd());
        }
        if (!remoteUploadStarted_) {
            debugLog.print("Remote firmware upload refused: ");
            debugLog.println(remoteUploadError_);
            server_.client().stop(); // do not read (and block the control loop for) the rest
        }
        break;
    case UPLOAD_FILE_WRITE:
        UploadGuard::noteData();
        if (remoteUploadStarted_ && remoteUploadError_.length() == 0) {
            remoteFirmware_->writeStage(upload.buf, upload.currentSize, remoteUploadError_);
        }
        break;
    case UPLOAD_FILE_END:
        if (remoteUploadStarted_ && remoteUploadError_.length() == 0) {
            remoteUploadStored_ = remoteFirmware_->finishStage(remoteUploadError_);
        }
        UploadGuard::end();
        break;
    case UPLOAD_FILE_ABORTED:
        UploadGuard::end();
        if (remoteFirmware_ != nullptr) {
            remoteFirmware_->abortStage();
        }
        if (remoteUploadError_.length() == 0) {
            remoteUploadError_ = UploadGuard::stalled() ? "The upload stopped: nothing arrived for 20 seconds." : "The upload was interrupted.";
        }
        break;
    }
}

void KilnWebServer::handleRemoteFirmwareUploadDone() {
    UploadGuard::end(); // in case the body ended without END/ABORTED
    if (!remoteUploadStored_ && remoteFirmware_ != nullptr) {
        remoteFirmware_->abortStage();
    }
    if (remoteUploadStored_) {
        server_.send(200, "application/json", "{\"ok\":true}");
    } else {
        if (remoteUploadError_.length() == 0) {
            remoteUploadError_ = "No firmware file was received.";
        }
        debugLog.print("Remote firmware upload failed: ");
        debugLog.println(remoteUploadError_);
        String json = "{\"error\":\"";
        appendJsonString(json, remoteUploadError_.c_str());
        json += "\"}";
        server_.send(400, "application/json", json);
    }
    remoteUploadStarted_ = false;
}

void KilnWebServer::handleRemoteFirmwareSend() {
    if (!isAuthorized()) {
        server_.requestAuthentication(BASIC_AUTH, kAdminRealm, "{\"error\":\"Admin password required\"}");
        return;
    }
    String error;
    if (remoteFirmware_ == nullptr) {
        error = "Remote updates need the SD card, which is not available.";
    } else if (remoteFirmware_->startSend(millis(), error)) {
        server_.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    debugLog.print("Remote firmware send refused: ");
    debugLog.println(error);
    String json = "{\"error\":\"";
    appendJsonString(json, error.c_str());
    json += "\"}";
    server_.send(409, "application/json", json);
}

void KilnWebServer::handleRemoteFirmwareCancel() {
    if (!isAuthorized()) {
        server_.requestAuthentication(BASIC_AUTH, kAdminRealm, "{\"error\":\"Admin password required\"}");
        return;
    }
    if (remoteFirmware_ != nullptr) {
        remoteFirmware_->cancel();
    }
    server_.send(200, "application/json", "{\"ok\":true}");
}
