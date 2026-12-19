#include "KilnWebServer.h"
#include "EspNowKilnService.h"
#include "FiringLogger.h"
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

KilnWebServer::KilnWebServer(KilnController& controller, WiFiProvisioningManager& wifi, SdCardHeatingProfileRepository& profiles)
    : controller_(controller), wifi_(wifi), profiles_(profiles) {}

void KilnWebServer::begin() {
    server_.on("/", HTTP_GET, [this]() {
        if (wifi_.isSetupMode()) {
            server_.send(200, "text/html", R"HTML(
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
</main><script>
async function status(){const s=await (await fetch('/api/wifi/status')).json();setupSsid.textContent=s.setupSsid+' ('+s.ip+')';message.textContent=s.state}
async function scan(){message.textContent='Scanning...';await fetch('/api/wifi/scan',{method:'POST'});let timer=setInterval(async()=>{const r=await (await fetch('/api/wifi/scan')).json();if(!r.scanning){clearInterval(timer);networks.innerHTML=r.networks.map(n=>'<button class="network" onclick="ssid.value=decodeURIComponent(\''+encodeURIComponent(n.ssid)+ '\')">'+(n.ssid||'(hidden)')+' ('+n.rssi+' dBm)'+(n.open?'':' [secured]')+'</button>').join('')||'No networks found.';message.textContent='Scan complete'}},1000)}
async function connectWifi(){message.textContent='Connecting...';const body=new URLSearchParams({ssid:ssid.value,password:password.value});const response=await fetch('/api/wifi/connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});if(!response.ok){message.textContent='Invalid SSID or password format';return}let timer=setInterval(async()=>{try{const s=await (await fetch('/api/wifi/status')).json();message.textContent=s.state==='connected'?'Connected at '+s.ip:s.state==='recovery_ap'?'Connection failed; setup AP remains available at '+s.ip:s.state;if(s.state==='connected'||s.state==='recovery_ap'){clearInterval(timer)} }catch(error){message.textContent='Waiting for connection result...'}},1000)} status();
</script></body></html>)HTML");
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
.settings{display:none;margin-top:1rem;padding-top:1rem;border-top:1px solid var(--border)}.settings.visible{display:block}.setting-row{display:flex;justify-content:space-between;align-items:center;gap:1rem;margin:1rem 0}.switch{position:relative;width:3rem;height:1.7rem;margin:0;flex:0 0 auto}.switch input{opacity:0;width:0;height:0}.slider{position:absolute;inset:0;border-radius:2rem;background:var(--border);cursor:pointer}.slider:before{content:'';position:absolute;width:1.2rem;height:1.2rem;left:.25rem;top:.25rem;border-radius:50%;background:var(--surface);transition:.2s}.switch input:checked+.slider{background:var(--accent)}.switch input:checked+.slider:before{transform:translateX(1.3rem)}
.tabs{display:flex;gap:.25rem;border-bottom:2px solid var(--border);margin:1.2rem 0 1.5rem}.tab-btn{background:none;border:none;border-bottom:3px solid transparent;padding:.6rem 1rem;font-weight:600;cursor:pointer;color:var(--muted);border-radius:0;margin:0}.tab-btn.active{border-bottom-color:var(--accent);color:var(--text)}.tab-panel{display:none}.tab-panel.active{display:block}
.filter-bar{display:flex;flex-wrap:wrap;gap:.4rem;margin-bottom:1rem}.filter-chip{background:var(--panel);border:1px solid var(--border);border-radius:1.5rem;padding:.3rem .8rem;font-size:.85rem;cursor:pointer;color:var(--text);margin:0;transition:.15s}.filter-chip.active{background:var(--accent);color:white;border-color:var(--accent)}
.profile-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(210px,1fr));gap:1rem;margin-top:1rem}
.profile-card{background:var(--surface);border:1px solid var(--border);border-radius:10px;padding:1rem;cursor:pointer;transition:transform .15s,box-shadow .15s;display:flex;flex-direction:column;justify-content:space-between;min-height:120px}.profile-card:hover{transform:translateY(-2px);box-shadow:0 4px 14px rgba(0,0,0,0.1);border-color:var(--accent)}.profile-card h3{margin:0 0 .4rem;font-size:1.05rem}.profile-card p{margin:.3rem 0;font-size:.85rem;color:var(--muted);line-height:1.3;flex:1}
.badge{display:inline-block;background:var(--panel);border:1px solid var(--border);border-radius:4px;padding:.15rem .45rem;font-size:.75rem;color:var(--muted);font-weight:600}
.modal-backdrop{display:none;position:fixed;inset:0;background:rgba(0,0,0,0.5);z-index:100;align-items:center;justify-content:center;padding:1rem}.modal-backdrop.open{display:flex}
.modal{background:var(--surface);border:1px solid var(--border);border-radius:12px;width:min(100%,560px);max-height:85vh;display:flex;flex-direction:column;box-shadow:0 8px 30px rgba(0,0,0,0.3);overflow:hidden}.modal-header{padding:1rem 1.25rem;border-bottom:1px solid var(--border);display:flex;justify-content:space-between;align-items:center}.modal-header h3{margin:0}.modal-close{background:none;border:none;font-size:1.5rem;cursor:pointer;color:var(--muted);padding:0;line-height:1;margin:0}.modal-body{padding:1.25rem;overflow-y:auto;flex:1}.modal-footer{padding:1rem 1.25rem;border-top:1px solid var(--border);display:flex;justify-content:flex-end;gap:.5rem;flex-wrap:wrap}
.step-table{width:100%;border-collapse:collapse;margin-top:.8rem;font-size:.88rem}.step-table th,.step-table td{padding:.45rem .6rem;text-align:left;border-bottom:1px solid var(--border)}.step-table th{color:var(--muted);font-weight:600}
.segment{border:1px solid var(--border);margin:.6rem 0;background:var(--surface);border-radius:6px}.segment-header{display:flex;justify-content:space-between;align-items:center;padding:.6rem;cursor:grab}.segment-body{padding:0 .6rem .6rem}.segment-remove{font-size:1.3rem;font-weight:700;cursor:pointer;line-height:1;padding:0 .2rem;color:var(--muted);transition:color .2s}.segment-remove:hover{color:#a92323}
</style></head><body><main><header class="app-header"><h1>Kiln Manager</h1><button class="menu-button" aria-label="Open menu" onclick="toggleMenu(true)">&#9776;</button></header>
<div id="drawerBackdrop" class="drawer-backdrop" onclick="toggleMenu(false)"></div><aside id="drawer" class="drawer" aria-label="Main menu"><h2>Menu</h2><button class="drawer-entry" onclick="showSettings()">Settings</button><section id="settings" class="settings"><h3>Settings</h3><div class="setting-row"><span>Light/Dark Mode</span><label class="switch"><input id="darkMode" type="checkbox" onchange="setTheme(this.checked)"><span class="slider"></span></label></div><div class="setting-row"><span>Debug Menu</span><label class="switch"><input id="debugToggle" type="checkbox" onchange="setDebugMenu(this.checked)"><span class="slider"></span></label></div><div class="setting-row"><span>SD Card</span><span id="sdStatus">Checking...</span></div><h3>Firing logs</h3><div id="firingLogs" class="firing-logs">Open Settings to load.</div><label for="units">Units<select id="units" onchange="setUnits(this.value)"><option value="celsius">Celsius</option><option value="fahrenheit">Fahrenheit</option></select></label></section></aside>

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
  <h3 style="margin-top:1.5rem">Paired Heater SSRs</h3>
  <label>Shared power %<input id="p1" type="range" min="0" max="100" value="0" oninput="v1.textContent=this.value"></label><span id="v1">0</span>%
  <button onclick="setCoil(1,true)">Enable both SSRs</button><button onclick="setCoil(1,false)">Disable both SSRs</button>
  <p style="margin-top:1.2rem"><button class="stop" onclick="fetch('/api/stop',{method:'POST'})">EMERGENCY STOP</button></p>
  <section id="debug-panel" style="margin-top:2rem"><h2>IC serial output</h2><pre id="debug-output">Waiting for serial output...</pre></section>
</section>
</main><script>
let units=localStorage.getItem('kilnmanager.units')||'fahrenheit';const savedDark=localStorage.getItem('kilnmanager.dark')==='true';const savedDebug=localStorage.getItem('kilnmanager.debug')==='true';
let currentTab='operations';let loadedProfilesList=[];let activeFilterCategory='all';let selectedModalProfileId=0;

function unitName(){return units==='fahrenheit'?'Fahrenheit':'Celsius'} function toDisplay(fahrenheit){return units==='fahrenheit'?fahrenheit:(fahrenheit-32)*5/9} function toDisplayDelta(fahrenheit){return units==='fahrenheit'?fahrenheit:fahrenheit*5/9} function fromDisplay(value){return units==='fahrenheit'?value:value*9/5+32} function fromDisplayDelta(value){return units==='fahrenheit'?value:value*9/5}
function toggleMenu(open){drawer.classList.toggle('open',open);drawerBackdrop.classList.toggle('open',open)} function showSettings(){settings.classList.add('visible');loadFiringLogs()}
async function loadFiringLogs(){const el=document.getElementById('firingLogs');try{const r=await fetch('/api/firings');if(!r.ok){el.textContent='Unavailable (SD card)';return}const logs=await r.json();el.innerHTML=logs.length?logs.map(l=>'<div><a href="/api/firing?name='+encodeURIComponent(l.name)+'">'+l.name+'</a> '+(l.size/1024).toFixed(1)+' KB'+(l.active?' (recording)':'')+'</div>').join(''):'No firings logged yet.'}catch(e){el.textContent='Could not load'}}
function setTheme(dark){document.documentElement.classList.toggle('dark',dark);darkMode.checked=dark;localStorage.setItem('kilnmanager.dark',dark)}
function setDebugMenu(enabled){debugToggle.checked=enabled;localStorage.setItem('kilnmanager.debug',enabled);if(enabled||currentTab==='manual')refreshDebugLog()}
function setUnits(value){units=value;localStorage.setItem('kilnmanager.units',units);updateUnitLabels();renderSegments();renderOperationsGrid();refresh()}
function updateUnitLabels(){targetLabel.firstChild.nodeValue='Target '+unitName()+' ';target.min=units==='fahrenheit'?'32':'0';target.max=units==='fahrenheit'?'2502':'1372'}
const post=(u)=>fetch(u,{method:'POST'});
function showSafety(s){const fb=document.getElementById('faultBanner'),ib=document.getElementById('inhibitBanner');const faulted=(s.faults||0)!==0;fb.style.display=faulted?'block':'none';if(faulted)document.getElementById('faultText').textContent=(s.faultNames||[]).join(', ');ib.style.display=(!faulted&&s.heatingPermitted===false)?'block':'none'}
async function clearFaults(){if(!confirm('Clear safety faults? Only do this after you have inspected the kiln, relays, and thermocouples and found the cause.'))return;const m=document.getElementById('faultMsg');try{const r=await fetch('/api/faults/clear',{method:'POST'});const j=await r.json();m.textContent=r.ok?'Faults cleared':'Not cleared: '+(j.error||'unknown')}catch(e){m.textContent='Request failed'}refresh()} function setMode(){post('/api/mode?mode='+mode.value)}
function setTarget(){post('/api/target?value='+encodeURIComponent(target.value)+'&unit='+(units==='fahrenheit'?'F':'C'))} function setCoil(c,on){post('/api/coils?coil='+c+'&enabled='+(on?1:0)+'&power='+document.getElementById('p'+c).value)}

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
async function refresh(){try{const s=await (await fetch('/api/status')).json();document.getElementById('readings').innerHTML=s.sensors.map((x,i)=>'Sensor '+(i+1)+': '+(x.valid?toDisplay(x.fahrenheit).toFixed(1)+' '+(units==='fahrenheit'?'F':'C'):'<span style="color:#a92323">Invalid ('+(x.fault||'error')+')</span>')).join('<br>')||'No sensors';target.value=toDisplay(s.targetFahrenheit).toFixed(1);mode.value=s.mode;showSafety(s);const sd=document.getElementById('sdStatus');if(sd){if(s.sdMounted){const sz=s.sdSizeMB>1024?(s.sdSizeMB/1024).toFixed(1)+' GB':s.sdSizeMB+' MB';sd.textContent='Detected ('+sz+')';sd.style.color='var(--accent)'}else{sd.textContent='Not detected';sd.style.color='var(--muted)'}}}catch(e){}}
async function refreshDebugLog(){if(!debugToggle.checked&&currentTab!=='manual')return;try{const response=await fetch('/api/debug/log');if(!response.ok)return;const dp=document.getElementById('debug-panel');if(dp)dp.style.display='block';debugOutput.textContent=await response.text();debugOutput.scrollTop=debugOutput.scrollHeight}catch(e){}}
setTheme(savedDark);setDebugMenu(savedDebug);document.getElementById('units').value=units;updateUnitLabels();addSegment('ramp',false);loadProfiles();setInterval(refresh,2000);refresh();
setInterval(refreshDebugLog,1000);refreshDebugLog();
</script></body></html>)HTML");
    });
    server_.on("/api/status", HTTP_GET, [this]() { sendStatus(); });
#if KILN_DEBUG
    server_.on("/api/debug/log", HTTP_GET, [this]() { sendDebugLog(); });
#endif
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
    server_.on("/api/espnow/unpair", HTTP_POST, [this]() { handleEspNowUnpair(); });
    server_.on("/api/faults/clear", HTTP_POST, [this]() { handleClearFaults(); });
    server_.on("/api/firings", HTTP_GET, [this]() { sendFiringLogs(); });
    server_.on("/api/firing", HTTP_GET, [this]() { sendFiringLog(); });
    server_.begin();
}

void KilnWebServer::handleClient() { server_.handleClient(); }

#if KILN_DEBUG
void KilnWebServer::sendDebugLog() {
    if (server_.hasArg("source") && server_.arg("source") == "sd") {
        server_.send(200, "text/plain", debugLog.readSdLog());
    } else {
        server_.send(200, "text/plain", debugLog.text());
    }
}
#endif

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
                  "\",\"sdMounted\":" + String(sdMounted ? "true" : "false") +
                  ",\"sdSizeMB\":" + String(sdSizeMB) +
                  ",\"sdLogEnabled\":" + String(debugLog.isSdLoggingEnabled() ? "true" : "false") +
                  ",\"logRetentionHours\":" + String(debugLog.retentionHours());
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
    const size_t coil = server_.arg("coil").toInt() - 1;
    if (!controller_.setManualCoil(coil, server_.arg("enabled").toInt() != 0, server_.arg("power").toFloat())) {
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
    String json = "{\"state\":\"" + String(wifi_.stateName()) + "\",\"ip\":\"" + wifi_.ipAddress() + "\",\"setupSsid\":\"" + wifi_.setupSsid() + "\",\"setupMode\":" + String(wifi_.isSetupMode() ? "true" : "false") + "}";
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

void KilnWebServer::handleWiFiReset() {
    wifi_.clearCredentials();
    server_.send(200, "application/json", "{\"ok\":true}");
}
