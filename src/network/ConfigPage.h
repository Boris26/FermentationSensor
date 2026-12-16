#pragma once

// Self-contained page: deliberately no CDN, fonts, analytics, or framework.
static const char CONFIG_PAGE[] = R"HTML(<!doctype html><html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>FermentationSensor</title><style>
body{font:15px system-ui;margin:auto;max-width:760px;padding:16px;background:#f4f6f5;color:#183029}fieldset{border:0;background:white;margin:12px 0;padding:16px;border-radius:8px}label{display:grid;grid-template-columns:1fr 12em;gap:8px;margin:8px}input{padding:7px}button{padding:10px;margin:5px}small{color:#a33}.statusgrid{display:grid;grid-template-columns:11em 1fr;gap:7px 12px}.sensorgrid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,320px),1fr));gap:16px;margin:12px 0}.sensorgrid section{border-top:1px solid #dce5e0}.sensorgrid .statusgrid{grid-template-columns:minmax(8em,1fr) minmax(0,1.18fr);overflow-wrap:anywhere}.statusgrid code{overflow-wrap:anywhere}.ok{color:#176b42;font-weight:600}.bad{color:#a33;font-weight:600}.muted{color:#66736e}#errors{margin-top:12px;padding:10px;border-radius:6px;background:#f4f6f5}#errors.bad{background:#fff1f1}#saveStatus{padding:10px}@media(max-width:540px){label{grid-template-columns:1fr}.statusgrid{grid-template-columns:1fr}}
.sensor-heading{display:flex;align-items:center;gap:8px}
.sensor-indicator{flex:none;width:10px;height:10px;border-radius:50%;background:#9ca3af}
.sensor-indicator--ready{background:#16a34a}
.sensor-indicator--warning{background:#f59e0b}
.sensor-indicator--offline{background:#dc2626}
</style></head><body><h1>FermentationSensor</h1><fieldset><legend>Gerät</legend><label>Name<input id="deviceName" maxlength="63"></label><p>UUID: <code id="deviceId"></code></p><p>Firmwareversion: <code id="firmwareVersion"></code></p><p>Build: <code id="buildIdentity"></code></p><p>Framework: <code id="buildFramework"></code></p><p>IP-Adresse: <code id="ip"></code></p></fieldset>
<fieldset><legend>Live-Status</legend>
<div class="statusgrid"><span>Messung</span><strong id="measurementState">–</strong><span>Backend</span><strong id="backendState">–</strong><span>Bier-Zuordnung</span><code id="assignedBeerId">–</code><span>WLAN</span><span id="wifiState">–</span><span>Drucksensor (I²C 0x00)</span><strong id="pressureState">–</strong><span>Druck</span><span id="pressureValue">–</span></div>
<div class="sensorgrid">
<section><h3 class="sensor-heading"><span id="ambientIndicator" class="sensor-indicator" role="img" title="Sensorstatus wird geladen" aria-label="Sensorstatus wird geladen"></span>Außen (AMBIENT)</h3><div id="ambientHealth" class="statusgrid"></div></section>
<section><h3 class="sensor-heading"><span id="beerIndicator" class="sensor-indicator" role="img" title="Sensorstatus wird geladen" aria-label="Sensorstatus wird geladen"></span>Bier (BEER)</h3><div id="beerHealth" class="statusgrid"></div></section>
</div>
<div class="statusgrid"><span>Konvertierung</span><span id="temperatureConversion">–</span><span>ROMs im Scan-Cache</span><code id="detectedDevices">–</code><span>Letzter Bus-Scan</span><span id="lastBusScan">–</span></div>
<div id="errors" role="status" hidden></div><button type="button" id="statusReload">Status aktualisieren</button><button type="button" id="temperatureScan">Sensoren erneut suchen</button><button type="button" id="temperatureReset">Sensorzuordnungen zurücksetzen</button><small id="statusUpdated"></small></fieldset>
<form id="form"><fieldset><legend>Diagnose</legend><label>Ereignisdiagnose<input type="checkbox" id="events"></label><label>Druck-Rohdaten<input type="checkbox" id="rawPressure"></label><small>Druck-Rohdaten erscheinen auf DEBUG.</small></fieldset>
<fieldset><legend>Zentrales Logging</legend><label>Remote Logging aktiv<input type="checkbox" id="remoteLoggingEnabled"></label><label>VictoriaLogs URL<input type="text" id="remoteLoggingUrl" maxlength="191"></label><label>Mindest-Log-Level<select id="logLevel" disabled><option>ERROR</option><option>WARN</option><option selected>INFO</option><option>DEBUG</option></select></label><button type="button" id="saveLogLevel" disabled>Log-Level übernehmen</button><span id="logLevelStatus" role="status"></span></fieldset>
<fieldset><legend>Druckmessung</legend><div id="pressure"></div></fieldset><fieldset><legend>Aggregation</legend><label>Fensterdauer (ms)<input type="number" id="windowMs"></label></fieldset><fieldset><legend>Temperatur</legend>
<label>Messintervall (s)<input type="number" id="temperatureSampleIntervalSeconds" min="5" max="3600" step="1" required></label>
<label>Stützwertintervall (min)<input type="number" id="temperatureSupportIntervalMinutes" min="1" max="10080" step="1" required></label>
<label>Änderungsschwelle (°C)<input type="number" step="any" id="sendDeltaC"></label></fieldset>
<fieldset><legend>Lokale Heizregelung (Shadow)</legend><label>Hysterese (K)<input type="number" step="0.1" id="temperatureHysteresisC"></label><label>Mindest-Einschaltzeit (s)<input type="number" id="minimumHeatingOnTimeSeconds"></label><label>Mindest-Ausschaltzeit (s)<input type="number" id="minimumHeatingOffTimeSeconds"></label><label>Max. Messwertalter (ms)<input type="number" id="temperatureMeasurementMaxAgeMs"></label><label>Max. Steuerzustandsalter (ms)<input type="number" id="temperatureControlStateMaxAgeMs"></label><small>Simulierte Heizanforderung. Keine reale Heizungsansteuerung.</small></fieldset>
<button id="saveConfig" disabled>Speichern</button><button type="button" id="reload">Werte neu laden</button><button type="button" id="defaults">Defaults anzeigen/zurücksetzen</button></form><div id="saveStatus"></div><script>
const fields={sampleIntervalMs:'Sampling Intervall (ms)',calibrationMs:'Kalibrierungsdauer (ms)',minTriggerDeltaPa:'Mindest-Trigger (Pa)',noiseFactor:'Noise Factor',releaseFactor:'Release Factor',minDurationMs:'Min. Bubble-Dauer (ms)',maxDurationMs:'Max. Bubble-Dauer (ms)',refractoryMs:'Refractory (ms)',baselineTrackingAlpha:'Baseline Tracking Alpha'};for(const [id,n] of Object.entries(fields))pressure.insertAdjacentHTML('beforeend',`<label>${n}<input type="number" step="any" id="${id}"></label>`);
const defaults={version:1,diagnostics:{events:true,rawPressure:false},remoteLogging:{enabled:true,url:'http://192.168.178.72:9428/insert/jsonline'},pressure:{sampleIntervalMs:100,calibrationMs:300000,minTriggerDeltaPa:.5,noiseFactor:5,releaseFactor:.4,minDurationMs:100,maxDurationMs:3000,refractoryMs:500,baselineTrackingAlpha:.001},aggregation:{windowMs:60000},temperature:{sampleIntervalSeconds:30,supportIntervalMinutes:300,sendDeltaC:1,temperatureHysteresisC:.5,minimumHeatingOnTimeSeconds:30,minimumHeatingOffTimeSeconds:30,temperatureMeasurementMaxAgeMs:180000,temperatureControlStateMaxAgeMs:60000}};
function fill(c){events.checked=c.diagnostics.events;rawPressure.checked=c.diagnostics.rawPressure;remoteLoggingEnabled.checked=c.remoteLogging.enabled;remoteLoggingUrl.value=c.remoteLogging.url;for(const k in fields)document.getElementById(k).value=c.pressure[k];windowMs.value=c.aggregation.windowMs;temperatureSampleIntervalSeconds.value=c.temperature.sampleIntervalSeconds;temperatureSupportIntervalMinutes.value=c.temperature.supportIntervalMinutes;sendDeltaC.value=c.temperature.sendDeltaC;temperatureHysteresisC.value=c.temperature.temperatureHysteresisC;minimumHeatingOnTimeSeconds.value=c.temperature.minimumHeatingOnTimeSeconds;minimumHeatingOffTimeSeconds.value=c.temperature.minimumHeatingOffTimeSeconds;temperatureMeasurementMaxAgeMs.value=c.temperature.temperatureMeasurementMaxAgeMs;temperatureControlStateMaxAgeMs.value=c.temperature.temperatureControlStateMaxAgeMs}function payload(){let p={};for(const k in fields)p[k]=Number(document.getElementById(k).value);return{version:1,diagnostics:{events:events.checked,rawPressure:rawPressure.checked},remoteLoggingEnabled:remoteLoggingEnabled.checked,remoteLoggingUrl:remoteLoggingUrl.value,pressure:p,aggregation:{windowMs:Number(windowMs.value)},temperature:{sampleIntervalSeconds:Number(temperatureSampleIntervalSeconds.value),supportIntervalMinutes:Number(temperatureSupportIntervalMinutes.value),sendDeltaC:Number(sendDeltaC.value),temperatureHysteresisC:Number(temperatureHysteresisC.value),minimumHeatingOnTimeSeconds:Number(minimumHeatingOnTimeSeconds.value),minimumHeatingOffTimeSeconds:Number(minimumHeatingOffTimeSeconds.value),temperatureMeasurementMaxAgeMs:Number(temperatureMeasurementMaxAgeMs.value),temperatureControlStateMaxAgeMs:Number(temperatureControlStateMaxAgeMs.value)}}}
function health(el,good,text){el.textContent=text;el.className=good?'ok':'bad'}
const connectionLabels={UNKNOWN:'Unbekannt',NOT_CONFIGURED:'Nicht konfiguriert',CONNECTED:'Erreichbar',DISCONNECTED:'Nicht erreichbar'};
const measurementLabels={UNKNOWN:'Unbekannt',VALID:'Gültig',CONVERSION_ERROR:'Konvertierungsfehler',READ_ERROR:'Lesefehler',CRC_ERROR:'CRC-Fehler',INVALID_VALUE:'Ungültiger Wert',STALE:'Veraltet'};
function sinceBoot(ms){return ms==null?'–':ms+' ms seit Start'}
function degrees(c){return c==null?'–':c.toFixed(2)+' °C'}
function renderTemperature(container,indicator,id,state){
    const measurement=measurementLabels[state.measurementState];
    let connection=connectionLabels[state.connectionState];
    if(state.reachabilityEvidence==='CONFIRMED')connection+=' (bestätigt)';
    if(state.reachabilityEvidence==='CACHED')connection+=' (letzte Bestätigung im Cache)';
    let indicatorClass='sensor-indicator';
    let description=state.connectionState==='UNKNOWN'?'Erreichbarkeit unbekannt':connection;
    if(state.connectionState==='DISCONNECTED'){
        indicatorClass+=' sensor-indicator--offline';
    }else if(state.connectionState==='CONNECTED'){
        if(state.measurementState==='UNKNOWN'){
            description+=' · Erste Messung steht aus';
        }else if(state.measurementState==='VALID'){
            indicatorClass+=' sensor-indicator--ready';
            description+=' · Messwert gültig und aktuell';
        }else{
            indicatorClass+=' sensor-indicator--warning';
            description+=' · '+measurement;
            if(state.lastError)description+=' ('+state.lastError+')';
        }
    }
    indicator.className=indicatorClass;
    indicator.title=description;
    indicator.setAttribute('aria-label',description);
    const rows=[
        ['Gespeicherte ROM',id||'–'],
        ['Erreichbarkeit',connection],
        ['Messwertstatus',measurement],
        ['Aktueller Messwert',degrees(state.currentC)],
        ['Letzter gültiger Messwert',degrees(state.lastValidC)],
        ['Alter des letzten gültigen Werts',state.measurementAgeMs==null?'–':(state.measurementAgeMs/1000).toFixed(1)+' s'],
        ['Fehlercode',state.assignmentError||state.lastError||'–'],
        ['Messfehler (in Folge / gesamt)',state.consecutiveFailures+' / '+state.totalFailures],
        ['ROM-Prüfungen fehlgeschlagen (in Folge / gesamt)',state.consecutiveReachabilityFailures+' / '+state.totalReachabilityFailures],
        ['Letzter Messversuch',sinceBoot(state.lastAttemptMs)],
        ['Letzte ROM-Prüfung',sinceBoot(state.lastReachabilityCheckMs)],
        ['Letzte bestätigte Erreichbarkeit',sinceBoot(state.lastConfirmedReachabilityMs)]
    ];
    container.replaceChildren(...rows.flatMap(([label,value])=>{
        const name=document.createElement('span'), entry=document.createElement('span');
        name.textContent=label;entry.textContent=value;
        return [name,entry];
    }));
}
async function loadStatus(){
    try{
        const r=await fetch('/api/status',{cache:'no-store'});
        if(!r.ok)throw Error(await r.text());
        const s=await r.json(), t=s.temperature;
        measurementState.textContent=s.measurementState;
        firmwareVersion.textContent=s.firmwareVersion||'–';
        buildIdentity.textContent=s.build?s.build.commit+' (dirty: '+s.build.dirty+')':'unbekannt';
        buildFramework.textContent=s.build?'Arduino '+s.build.arduino+' / ESP-IDF '+s.build.idf+' / '+s.build.framework:'unbekannt';
        health(backendState,s.gateway.connected&&s.gateway.registered,s.gateway.registered?'verbunden / registriert':s.gateway.connected?'verbunden / nicht registriert':'getrennt');
        assignedBeerId.textContent=s.gateway.beerId||'–';
        wifiState.textContent=s.wifi.rssi+' dBm';
        renderTemperature(ambientHealth,ambientIndicator,t.ambientId,t.ambientHealth);
        renderTemperature(beerHealth,beerIndicator,t.beerId,t.beerHealth);
        temperatureConversion.textContent=t.conversionInProgress?'läuft':'inaktiv';
        detectedDevices.textContent=t.devices.map(d=>d.address+' ['+d.role+']').join(', ')||'–';
        lastBusScan.textContent=t.busScanState==='UNKNOWN'?'–':sinceBoot(t.lastBusScanMs)+(t.busScanState==='HISTORICAL'?' (veraltet)':'');
        const pressureWaiting=s.pressure.available&&!s.pressure.attempted;
        health(pressureState,pressureWaiting||s.pressure.ready,pressureWaiting?'wartet auf Messung':s.pressure.ready?'OK':s.pressure.error||'FEHLER');
        pressureValue.textContent=s.pressure.ready?s.pressure.pa.toFixed(2)+' Pa':'–';
        errors.hidden=true;
        statusUpdated.textContent='Stand: '+new Date().toLocaleTimeString();
    }catch(e){errors.hidden=false;errors.className='bad';errors.textContent='Status konnte nicht geladen werden: '+e.message}
}
async function temperatureAction(path,confirmText){if(confirmText&&!confirm(confirmText))return;saveStatus.textContent='Sensoraktion wird ausgeführt…';try{let r=await fetch(path,{method:'POST'}),t=await r.text();if(!r.ok)throw Error(t);saveStatus.textContent='Sensoraktion erfolgreich.';await loadStatus()}catch(e){saveStatus.textContent='Fehler: '+e.message}}
let savedLogLevel;
function setConfigBusy(busy){
    reload.disabled=busy;
    saveConfig.disabled=logLevel.disabled=saveLogLevel.disabled=busy||!savedLogLevel;
}
function showActiveLogLevel(level){
    savedLogLevel=level;
    logLevelStatus.textContent='Aktiv: '+level;
}
async function load(){
    setConfigBusy(true);
    try{
        const r=await fetch('/api/config',{cache:'no-store'});
        if(!r.ok)throw Error(await r.text());
        const c=await r.json();
        fill(c);
        logLevel.value=c.remoteLogging.level;
        showActiveLogLevel(c.remoteLogging.level);
        const d=await(await fetch('/api/device')).json();
        deviceId.textContent=d.deviceId;deviceName.value=d.deviceName;ip.textContent=location.hostname;
        await loadStatus();
    }catch(e){saveStatus.textContent='Fehler: '+e.message}
    finally{setConfigBusy(false)}
}
saveLogLevel.onclick=async()=>{
    const level=logLevel.value;
    setConfigBusy(true);
    logLevelStatus.textContent='Speichere…';
    try{
        const r=await fetch('/api/log-level',{method:'PUT',headers:{'Content-Type':'application/json'},body:JSON.stringify({level})});
        if(!r.ok)throw Error((await r.json()).error);
        showActiveLogLevel(level);
    }catch(e){logLevelStatus.textContent='Fehler: '+e.message}
    finally{setConfigBusy(false)}
};
reload.onclick=load;statusReload.onclick=loadStatus;temperatureScan.onclick=()=>temperatureAction('/api/temperature/scan');temperatureReset.onclick=()=>temperatureAction('/api/temperature/reset','Gespeicherte Sensorzuordnungen wirklich löschen und neu lernen?');defaults.onclick=()=>fill(defaults);
form.onsubmit=async e=>{
    e.preventDefault();
    if(saveConfig.disabled)return;
    const config=payload();
    if(logLevel.value!==savedLogLevel)config.logLevel=logLevel.value;
    setConfigBusy(true);
    saveStatus.textContent='Speichere…';
    try{
        const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(config)});
        if(!r.ok)throw Error(await r.text());
        if(config.logLevel)showActiveLogLevel(config.logLevel);
        const n=await fetch('/api/device/name',{method:'PUT',headers:{'Content-Type':'application/json'},body:JSON.stringify({name:deviceName.value})});
        if(!n.ok)throw Error(await n.text());
        saveStatus.textContent='Erfolgreich gespeichert.';
    }catch(e){saveStatus.textContent='Fehler: '+e.message}
    finally{setConfigBusy(false)}
};
load();setInterval(loadStatus,5000);
</script></body></html>)HTML";
