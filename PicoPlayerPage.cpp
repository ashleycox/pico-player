#include "PicoPlayerCommon.h"

// HTML page generation and browser-facing text escaping.

namespace {

// Appends the browser microphone pipeline. AudioWorklet is the primary path for
// Safari, with ScriptProcessor kept only as a compatibility fallback.
void appendMicScript(String &h) {
  h += F("function pcm16(input,rate){const ratio=rate/16000;if(!input||!input.length||ratio<=0)return null;let pos=micRemainder;if(pos>=input.length){micRemainder=pos-input.length;return null}const count=Math.floor((input.length-1-pos)/ratio)+1;if(count<=0){micRemainder=pos-input.length;return null}const out=new Int16Array(count);for(let i=0;i<count;i++,pos+=ratio){let s=input[Math.floor(pos)]||0;s=Math.max(-1,Math.min(1,s));out[i]=s<0?s*32768:s*32767}micRemainder=pos-input.length;return out.buffer}");
  h += F("function wsUrl(){return 'wss://'+location.hostname+':'+(statusState.micPort||4443)+'/mic-stream'}function micCancelled(t){return t!==micStartToken||!micActive}");
  h += F("function unlockMicContext(){const AC=window.AudioContext||window.webkitAudioContext;if(!AC)throw Error('Microphone audio is not supported');micCtx=new AC();try{const g=micCtx.createGain(),s=micCtx.createBufferSource();g.gain.value=0;s.buffer=micCtx.createBuffer(1,1,22050);s.connect(g);g.connect(micCtx.destination);s.start(0);setTimeout(()=>{try{s.disconnect();g.disconnect()}catch(e){}},80)}catch(e){}const p=micCtx.state==='suspended'?micCtx.resume():Promise.resolve();return p.catch(()=>{})}");
  h += F("function sendMicSamples(input){if(!micActive||!micWs||micWs.readyState!==1||!micCtx)return;const packet=pcm16(input,micCtx.sampleRate);if(packet&&packet.byteLength&&micWs.bufferedAmount<4096){micWs.send(packet);micPacketsSent++;if(micPacketsSent===1){clearTimeout(micMonitor);note('Streaming audio')}}}");
  h += F("async function openMicSocket(token){micWs=new WebSocket(wsUrl());micWs.binaryType='arraybuffer';await new Promise((ok,fail)=>{const t=setTimeout(()=>fail(Error('Microphone stream timed out')),5000);micWs.onopen=()=>{clearTimeout(t);ok()};micWs.onerror=()=>{clearTimeout(t);fail(Error('Microphone stream failed'))}});if(micCancelled(token))return false;micWs.onclose=()=>{if(micActive)stopMic(true,micPacketsSent?'Microphone stream stopped':'No audio data from browser')};return true}");
  h += F("async function attachWorkletMic(){if(!micCtx.audioWorklet||!window.AudioWorkletNode)return false;try{await micCtx.audioWorklet.addModule('/mic-worklet.js');micNode=new AudioWorkletNode(micCtx,'pico-player-mic',{numberOfInputs:1,numberOfOutputs:1,outputChannelCount:[1]});micNode.port.onmessage=e=>sendMicSamples(e.data);micMode='worklet';return true}catch(e){micNode=null;micMode='';return false}}");
  h += F("function attachScriptMic(){micNode=micCtx.createScriptProcessor(1024,1,1);micNode.onaudioprocess=e=>sendMicSamples(e.inputBuffer.getChannelData(0));micMode='script'}");
  h += F("async function attachMicGraph(){micSource=micCtx.createMediaStreamSource(micStream);micGain=micCtx.createGain();micGain.gain.value=0;micGain.connect(micCtx.destination);if(!(await attachWorkletMic()))attachScriptMic();micSource.connect(micNode);micNode.connect(micGain)}");
  h += F("function armMicMonitor(){clearTimeout(micMonitor);micMonitor=setTimeout(()=>{if(micActive&&micPacketsSent===0)note('No audio data from browser')},2800)}");
  h += F("async function startMic(){if(micActive||micStarting)return;if(!statusState.micEnabled){note('Microphone is disabled');return}if(location.protocol!=='https:'||!window.isSecureContext||!navigator.mediaDevices){note('Open HTTPS to use microphone');return}micActive=true;micStarting=true;micMode='';micPacketsSent=0;micRemainder=0;const token=++micStartToken;syncMic();note('Starting microphone');try{const resumePromise=unlockMicContext();micStream=await navigator.mediaDevices.getUserMedia({audio:{channelCount:1,echoCancellation:false,noiseSuppression:false,autoGainControl:false}});if(micCancelled(token)){stopMic(false);return}note('Microphone connected');await resumePromise;if(micCtx&&micCtx.state==='suspended')await micCtx.resume();if(micCancelled(token)){stopMic(false);return}if(!(await openMicSocket(token))){stopMic(false);return}await attachMicGraph();if(micCancelled(token)){stopMic(false);return}micStarting=false;armMicMonitor()}catch(e){if(micCancelled(token)){stopMic(false);return}const msg=e&&e.message?e.message:'Microphone failed';stopMic(true,msg)}}");
  h += F("function stopMic(showReady=true,text='Microphone stream stopped'){if(!micActive&&!micStarting&&!micWs&&!micStream&&!micCtx)return;micActive=false;micStarting=false;micStartToken++;clearTimeout(micMonitor);try{if(micNode&&micNode.port)micNode.port.onmessage=null}catch(e){}try{if(micNode)micNode.disconnect()}catch(e){}try{if(micSource)micSource.disconnect()}catch(e){}try{if(micGain)micGain.disconnect()}catch(e){}");
  h += F("if(micStream)micStream.getTracks().forEach(t=>t.stop());if(micWs){const ws=micWs;micWs=null;ws.onopen=null;ws.onerror=null;ws.onclose=null;if(ws.readyState===0||ws.readyState===1)ws.close()}if(micCtx){const ctx=micCtx;micCtx=null;try{ctx.close().catch(()=>{})}catch(e){}}micStream=null;micSource=null;micNode=null;micGain=null;micMode='';micRemainder=0;syncMic();if(showReady)note(text)}");
  h += F("function setupMicButton(){const b=$('#mic');if(!b)return;b.addEventListener('contextmenu',e=>e.preventDefault());if(statusState.holdToTalk){if(window.PointerEvent){b.addEventListener('pointerdown',e=>{e.preventDefault();if(b.setPointerCapture)b.setPointerCapture(e.pointerId);startMic()});['pointerup','pointercancel'].forEach(type=>b.addEventListener(type,e=>{e.preventDefault();if(b.releasePointerCapture)try{b.releasePointerCapture(e.pointerId)}catch(err){}stopMic()}))}else{const down=e=>{e.preventDefault();startMic()},up=e=>{e.preventDefault();stopMic()};if('ontouchstart'in window){b.addEventListener('touchstart',down,{passive:false});b.addEventListener('touchend',up,{passive:false});b.addEventListener('touchcancel',up,{passive:false})}else{b.addEventListener('mousedown',down);b.addEventListener('mouseup',up);b.addEventListener('mouseleave',up)}}}else b.addEventListener('click',e=>{e.preventDefault();micActive?stopMic():startMic()})}setupMicButton();window.addEventListener('pagehide',()=>stopMic(false));");
}

}

// Builds the single-page browser interface served by the Pico.
String buildPage() {
  String h;
  h.reserve(36000);
  h += F("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">");
  h += F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
  h += F("<meta name=\"theme-color\" content=\"#0f766e\">");
  h += F("<meta name=\"apple-mobile-web-app-title\" content=\"Pico Player\">");
  h += F("<meta name=\"apple-mobile-web-app-capable\" content=\"yes\">");
  h += F("<meta name=\"apple-mobile-web-app-status-bar-style\" content=\"black-translucent\">");
  h += F("<link rel=\"icon\" type=\"image/svg+xml\" href=\"/favicon.svg\">");
  h += F("<link rel=\"alternate icon\" type=\"image/png\" href=\"/apple-touch-icon.png\">");
  h += F("<link rel=\"apple-touch-icon\" sizes=\"180x180\" href=\"/apple-touch-icon.png\">");
  h += F("<link rel=\"manifest\" href=\"/manifest.webmanifest\">");
  h += F("<title>Pico Player</title><style>");
  h += F(":root{color-scheme:light dark;--bg:#eaf6f3;--panel:#ffffff;--text:#13262f;--muted:#52656d;--line:#c9dad6;--accent:#0f766e;--accent2:#ef7d4f;--danger:#c24135;--button:#fff6ea;--button2:#e9fbf7;--shadow:0 16px 34px rgba(13,87,80,.16)}");
  h += F("@media(prefers-color-scheme:dark){:root{--bg:#101617;--panel:#1b2325;--text:#f4fbfa;--muted:#aab8ba;--line:#334144;--accent:#2dd4bf;--accent2:#ff9b71;--danger:#ff8a80;--button:#2a241f;--button2:#172d2c;--shadow:0 16px 34px rgba(0,0,0,.38)}}");
  h += F("*{box-sizing:border-box}body{margin:0;background:linear-gradient(160deg,#dff5ef 0%,var(--bg) 42%,#f7fbfa 100%);color:var(--text);font-family:-apple-system,BlinkMacSystemFont,\"Segoe UI\",sans-serif;min-height:100vh}main{max-width:920px;margin:0 auto;padding:18px 18px 30px}h1{font-size:2.05rem;margin:0 0 5px;letter-spacing:0}h2{font-size:1.15rem;margin:0}.top{display:flex;gap:12px;align-items:center;justify-content:space-between;margin:2px 0 18px}.brand{display:flex;gap:14px;align-items:center}.logo{width:66px;height:66px;border-radius:18px;flex:0 0 auto;box-shadow:var(--shadow)}.chips{display:flex;gap:8px;flex-wrap:wrap;justify-content:flex-end}.chip{border:1px solid rgba(15,118,110,.18);border-radius:999px;padding:7px 11px;color:var(--accent);font-size:.9rem;font-weight:750;background:rgba(255,255,255,.68)}section{padding:16px 0}.remote{background:linear-gradient(180deg,rgba(255,255,255,.96),rgba(255,255,255,.86));border:1px solid rgba(15,118,110,.2);border-radius:8px;padding:16px;box-shadow:var(--shadow);backdrop-filter:blur(8px)}.remote-head{display:flex;gap:12px;justify-content:space-between;align-items:flex-start;margin-bottom:14px}.status{color:var(--muted);font-size:1rem;min-height:1.4em}.repeat{display:grid;grid-template-columns:auto repeat(4,minmax(0,1fr));gap:8px;align-items:center;margin-bottom:14px}.repeat-title{color:var(--muted);font-weight:800}.seg input{position:absolute;opacity:0;pointer-events:none}.seg span{display:block;text-align:center;border:1px solid var(--line);border-radius:8px;padding:12px 8px;background:#f8fbfa;font-weight:850}.seg input:checked+span{background:var(--accent);border-color:var(--accent);color:#fff;box-shadow:0 7px 18px rgba(15,118,110,.22)}.sound-grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:12px}.sound{position:relative;overflow:hidden;min-height:118px;border:1px solid rgba(239,125,79,.28);border-radius:8px;background:linear-gradient(135deg,var(--button) 0%,#fff 56%,var(--button2) 100%);color:#2f281d;font-size:1.34rem;font-weight:900;padding:18px 18px 16px;text-align:left;cursor:pointer;box-shadow:0 10px 24px rgba(91,78,50,.11)}.sound:before{content:\"\";position:absolute;inset:0 0 auto 0;height:5px;background:linear-gradient(90deg,var(--accent2),var(--accent))}.sound:after{content:\"\";position:absolute;right:16px;bottom:15px;width:24px;height:24px;border-radius:50%;border:6px solid rgba(15,118,110,.14)}.sound small{display:block;margin-top:10px;color:var(--muted);font-size:.88rem;font-weight:750}.sound:active,.primary:active,.secondary:active,.danger:active{transform:translateY(1px)}.stop{border:0;background:linear-gradient(180deg,#d94c3f,var(--danger));color:#fff;border-radius:8px;font-size:1.15rem;font-weight:900;padding:15px 18px;min-width:124px;cursor:pointer;box-shadow:0 10px 20px rgba(194,65,53,.22)}.settings-shell details{background:rgba(255,255,255,.72);border:1px solid var(--line);border-radius:8px;padding:0;box-shadow:0 8px 24px rgba(13,87,80,.07)}.settings-shell summary{cursor:pointer;list-style:none;padding:16px;font-weight:900}.settings-shell summary::-webkit-details-marker{display:none}.settings-body{border-top:1px solid var(--line);padding:16px}.panel{display:grid;gap:14px}.row{display:grid;grid-template-columns:1fr 1fr;gap:12px}.field{display:grid;gap:6px}label{font-weight:750}.hint{color:var(--muted);font-size:.95rem}.notice{border:1px solid var(--line);border-left:4px solid var(--accent);background:var(--panel);padding:12px;border-radius:8px;margin:12px 0}input,select{width:100%;border:1px solid var(--line);border-radius:8px;background:var(--panel);color:var(--text);font:inherit;padding:12px}input[type=range]{padding:0;accent-color:var(--accent)}input[type=checkbox]{width:auto;accent-color:var(--accent)}.check{display:flex;align-items:center;gap:10px}.actions,.presets{display:flex;gap:10px;flex-wrap:wrap}.primary,.secondary,.danger{border:0;border-radius:8px;font:inherit;font-weight:850;padding:12px 16px;cursor:pointer}.primary{background:linear-gradient(180deg,#159081,var(--accent));color:#fff}.secondary{background:#f7fbfa;border:1px solid var(--line);color:var(--text)}.danger{background:transparent;color:var(--danger);border:1px solid currentColor}.static-fields{display:none}.static-on .static-fields{display:grid}.divider{height:1px;background:var(--line);margin:18px 0}@media(prefers-color-scheme:dark){body{background:linear-gradient(160deg,#0c2424 0%,var(--bg) 55%,#16191a 100%)}.remote{background:linear-gradient(180deg,rgba(27,35,37,.96),rgba(27,35,37,.84))}.chip,.seg span,.secondary,.settings-shell details{background:rgba(27,35,37,.72)}.sound{color:var(--text);background:linear-gradient(135deg,var(--button),#20282a 58%,var(--button2))}}@media(max-width:700px){main{padding:14px}.top{display:block}.brand{margin-bottom:12px}.chips{justify-content:flex-start}.remote{padding:14px}.remote-head{align-items:stretch}.stop{min-width:108px}.repeat{grid-template-columns:repeat(4,1fr)}.repeat-title{grid-column:1/-1}.sound-grid,.row{grid-template-columns:1fr}.sound{min-height:104px;font-size:1.22rem}}");
  h += F(".sound-grid{grid-template-columns:repeat(auto-fit,minmax(150px,1fr))}.sound.playing{background:linear-gradient(135deg,#ffe7dc 0%,#fff 55%,#dcf7f2 100%);border-color:var(--accent);box-shadow:0 12px 28px rgba(15,118,110,.2)}.sound.playing:before{background:linear-gradient(90deg,var(--danger),var(--accent2))}.empty{border:1px dashed var(--line);border-radius:8px;padding:18px;color:var(--muted);background:rgba(255,255,255,.42)}.meter{height:12px;border:1px solid var(--line);border-radius:999px;overflow:hidden;background:var(--panel)}.meter span{display:block;height:100%;width:0;background:linear-gradient(90deg,var(--accent),var(--accent2))}.file-list{display:grid;gap:8px}.file-row{display:flex;gap:10px;align-items:center;justify-content:space-between;border:1px solid var(--line);border-radius:8px;padding:10px 12px;background:var(--panel)}.file-title{font-weight:850;overflow-wrap:anywhere}.file-meta{color:var(--muted);font-size:.9rem;margin-top:3px}progress{width:100%;height:12px;accent-color:var(--accent)}progress[hidden],.upload-progress[hidden]{display:none}.network-status{border:1px solid var(--line);border-radius:8px;background:var(--panel);padding:10px 12px;color:var(--muted)}@media(max-width:700px){.file-row{align-items:stretch;flex-direction:column}.file-row .danger{width:100%}}");
  h += F(".head-actions{display:flex;gap:10px;align-items:center}.mic{width:58px;height:58px;display:grid;place-items:center;border:1px solid rgba(15,118,110,.24);border-radius:50%;background:var(--panel);color:var(--accent);cursor:pointer;box-shadow:0 10px 20px rgba(13,87,80,.12);touch-action:none}.mic svg{width:28px;height:28px;display:block}.mic.streaming{background:var(--accent);color:#fff;border-color:var(--accent);box-shadow:0 0 0 5px rgba(15,118,110,.16),0 12px 24px rgba(15,118,110,.24)}.mic:disabled{opacity:.55;cursor:not-allowed}.setup-steps{margin:0;padding-left:20px;color:var(--muted)}.setup-steps li{margin:7px 0}.inline-link{color:var(--accent);font-weight:850}.mic-settings{border:1px solid var(--line);border-radius:8px;background:var(--panel);padding:12px}.secure-link{font-weight:850;color:var(--accent);overflow-wrap:anywhere}@media(max-width:700px){.head-actions{align-items:flex-start}.mic{width:54px;height:54px;flex:0 0 54px}}");
  h += F("</style></head><body><main><div class=\"top\"><div class=\"brand\"><img class=\"logo\" src=\"/icon.svg\" width=\"58\" height=\"58\" alt=\"Pico Player audio icon\"><div><h1>Pico Player</h1><div id=\"now\" class=\"status\" aria-live=\"polite\">Starting</div></div></div></div>");

  if (bootMessage.length() > 0) {
    h += F("<div class=\"notice\">");
    h += htmlEscape(bootMessage);
    h += F("</div>");
  }
  if (!fsReady) {
    h += F("<div class=\"notice\">Audio storage is not available.</div>");
  }

  if (!setupMode) {
    h += F("<section class=\"remote\"><div class=\"remote-head\"><h2>Sound library</h2><div class=\"head-actions\">");
    if (config.micEnabled) {
      h += F("<button id=\"mic\" class=\"mic\" type=\"button\" aria-label=\"Microphone\"><svg viewBox=\"0 0 24 24\" aria-hidden=\"true\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2.4\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M12 3a3 3 0 0 0-3 3v6a3 3 0 0 0 6 0V6a3 3 0 0 0-3-3Z\"/><path d=\"M19 10v2a7 7 0 0 1-14 0v-2\"/><path d=\"M12 19v3\"/></svg></button>");
    }
    h += F("<button id=\"stop\" class=\"stop\">Stop</button></div></div>");
    h += F("<div id=\"soundGrid\" class=\"sound-grid\"><div class=\"empty\">No sounds uploaded</div></div></section>");
  }

  h += F("<section class=\"settings-shell\"><details");
  h += setupMode ? F(" open") : F("");
  h += F("><summary>Settings</summary><div class=\"settings-body\"><div id=\"actionStatus\" class=\"status\" aria-live=\"polite\"></div><form id=\"settings\" class=\"panel\"><div class=\"field\"><label for=\"volume\">Volume <span id=\"volumeValue\">");
  h += String(config.volume);
  h += F("</span>%</label><input id=\"volume\" name=\"volume\" type=\"range\" min=\"0\" max=\"100\" value=\"");
  h += String(config.volume);
  h += F("\"></div><div class=\"presets\"><button class=\"secondary\" type=\"button\" data-volume=\"35\">Quiet</button><button class=\"secondary\" type=\"button\" data-volume=\"70\">Normal</button><button class=\"secondary\" type=\"button\" data-volume=\"100\">Loud</button><button id=\"testSpeaker\" class=\"secondary\" type=\"button\">Test speaker</button></div><label class=\"check\"><input type=\"checkbox\" name=\"loop\" value=\"1\"");
  h += config.loopFile ? F(" checked") : F("");
  h += F(">Loop file</label><div class=\"mic-settings panel\"><label class=\"check\"><input id=\"micEnable\" type=\"checkbox\" name=\"mic\" value=\"1\"");
  h += config.micEnabled ? F(" checked") : F("");
  h += F(">Enable microphone over HTTPS</label><label class=\"check\"><input id=\"holdTalk\" type=\"checkbox\" name=\"hold\" value=\"1\"");
  h += config.holdToTalk ? F(" checked") : F("");
  h += F(">Hold to talk</label><div class=\"hint\">Install <a class=\"inline-link\" href=\"/pico-player-root.mobileconfig\">Pico Player Local Certificate</a>, then enable full trust in iOS Certificate Trust Settings. Open <a id=\"secureLink\" class=\"secure-link\" href=\"https://pico-player.local/\">https://pico-player.local</a> for microphone access.</div></div><div class=\"repeat\" role=\"radiogroup\" aria-label=\"Repeat sounds\"><div class=\"repeat-title\">Repeat</div><label class=\"seg\"><input type=\"radio\" name=\"repeat\" value=\"0\" checked><span>Off</span></label><label class=\"seg\"><input type=\"radio\" name=\"repeat\" value=\"10\"><span>10s</span></label><label class=\"seg\"><input type=\"radio\" name=\"repeat\" value=\"20\"><span>20s</span></label><label class=\"seg\"><input type=\"radio\" name=\"repeat\" value=\"30\"><span>30s</span></label></div><div class=\"actions\"><button class=\"primary\" type=\"submit\">Save settings</button></div></form><div class=\"divider\"></div>");

  h += F("<h2>Sound files</h2><div class=\"panel\"><div><div id=\"storageText\" class=\"hint\">Checking storage</div><div class=\"meter\" aria-hidden=\"true\"><span id=\"storageBar\"></span></div></div><form id=\"uploadForm\" class=\"panel\"><div class=\"field\"><label for=\"audioFile\">Upload WAV</label><input id=\"audioFile\" name=\"file\" type=\"file\" accept=\".wav,audio/wav,audio/wave,audio/x-wav\"></div><div id=\"uploadProgressWrap\" class=\"upload-progress\" hidden><label for=\"uploadProgress\" class=\"hint\">Upload progress</label><progress id=\"uploadProgress\" max=\"100\" value=\"0\"></progress></div><div class=\"actions\"><button class=\"primary\" type=\"submit\">Upload sound</button></div></form><div id=\"fileList\" class=\"file-list\"><div class=\"empty\">No sounds uploaded</div></div></div><div class=\"divider\"></div>");

  h += F("<h2>Network</h2><form id=\"wifi\" class=\"panel\"><div id=\"networkStatus\" class=\"network-status\">Checking network</div><div class=\"actions\"><button id=\"scan\" class=\"secondary\" type=\"button\">Scan WiFi</button></div>");
  h += F("<div class=\"field\"><label for=\"ssid_select\">Found networks</label><select id=\"ssid_select\" name=\"ssid_select\"><option value=\"\">Scan to choose</option>");
  if (config.ssid.length() > 0) {
    h += F("<option selected value=\"");
    h += htmlEscape(config.ssid);
    h += F("\">");
    h += htmlEscape(config.ssid);
    h += F("</option>");
  }
  h += F("</select></div><div class=\"field\"><label for=\"ssid\">Hidden or manual SSID</label><input id=\"ssid\" name=\"ssid\" maxlength=\"32\" autocomplete=\"off\"></div>");
  h += F("<div class=\"field\"><label for=\"password\">Passphrase</label><input id=\"password\" name=\"password\" type=\"password\" autocomplete=\"current-password\"");
  if (config.password.length() > 0) {
    h += F(" placeholder=\"Saved passphrase will be kept\"");
  }
  h += F("><label class=\"check hint\"><input id=\"showpass\" type=\"checkbox\">Show passphrase</label>");
  if (config.password.length() > 0) {
    h += F("<div class=\"hint\">Leave blank to keep the saved passphrase.</div>");
  }
  h += F("</div>");
  h += F("<div class=\"row\"><div class=\"field\"><label for=\"hostname\">Hostname</label><input id=\"hostname\" name=\"hostname\" maxlength=\"31\" value=\"");
  h += htmlEscape(config.hostname);
  h += F("\"></div><label class=\"check\"><input id=\"static\" name=\"static\" type=\"checkbox\" value=\"1\"");
  h += config.useStaticIp ? F(" checked") : F("");
  h += F(">Static IP</label></div><div id=\"staticWrap\" class=\"static-fields panel\"><div class=\"row\"><div class=\"field\"><label for=\"ip\">IP address</label><input id=\"ip\" name=\"ip\" inputmode=\"numeric\" value=\"");
  h += htmlEscape(config.ip);
  h += F("\"></div><div class=\"field\"><label for=\"gateway\">Gateway</label><input id=\"gateway\" name=\"gateway\" inputmode=\"numeric\" value=\"");
  h += htmlEscape(config.gateway);
  h += F("\"></div></div><div class=\"row\"><div class=\"field\"><label for=\"subnet\">Subnet mask</label><input id=\"subnet\" name=\"subnet\" inputmode=\"numeric\" value=\"");
  h += htmlEscape(config.subnet);
  h += F("\"></div><div class=\"field\"><label for=\"dns\">DNS</label><input id=\"dns\" name=\"dns\" inputmode=\"numeric\" value=\"");
  h += htmlEscape(config.dns);
  h += F("\"></div></div></div><div class=\"actions\"><button class=\"primary\" type=\"submit\">Save network and reboot</button><button id=\"forgetWifi\" class=\"danger\" type=\"button\">Forget WiFi</button><button id=\"factory\" class=\"danger\" type=\"button\">Factory reset</button></div></form></div></details></section>");

  h += F("<script>");
  h += F("const $=s=>document.querySelector(s);let library={total:0,used:0,free:0,files:[]},statusState={playing:false,tone:false,track:'',trackPath:'',repeat:false,repeatInterval:0,micEnabled:");
  h += config.micEnabled ? F("true") : F("false");
  h += F(",holdToTalk:");
  h += config.holdToTalk ? F("true") : F("false");
  h += F(",micStreaming:false,micPort:");
  h += String(MIC_STREAM_PORT);
  h += F(",micPackets:0,micBytes:0,micLastPacketAge:0},lastSoundKey='',lastFileKey='',lastStorageKey='',volumeDirty=false,volumeTimer=0,micActive=false,micStarting=false,micWs=null,micCtx=null,micStream=null,micSource=null,micNode=null,micGain=null,micMode='',micRemainder=0,micStartToken=0,micPacketsSent=0,micMonitor=0;const post=(u,d)=>fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(d)}).then(r=>r.text().then(t=>{if(!r.ok)throw Error(t);return t}));");
  h += F("function bytes(n){let v=Number(n)||0,u=['B','KB','MB'],i=0;while(v>=1024&&i<u.length-1){v/=1024;i++}return(i?v.toFixed(1):Math.round(v))+' '+u[i]}function el(t,c,x){const e=document.createElement(t);if(c)e.className=c;if(x!=null)e.textContent=x;return e}");
  h += F("function setText(q,t){const e=$(q);if(e&&e.textContent!==t)e.textContent=t}function note(t){setText('#now',t)}function message(t){const m=$('#actionStatus');if(m&&m.textContent!==t)m.textContent=t;else if(!m)note(t)}function repeatValue(){const r=document.querySelector('input[name=repeat]:checked');return r?r.value:'0'}function audioText(s){let t=s.setup?'Setup mode':'Ready';if(micStarting)t='Starting microphone';else if(s.micStreaming||micActive){if(micActive&&micPacketsSent>0)t='Streaming audio';else if(s.micStreaming&&Number(s.micLastPacketAge||0)>2&&!Number(s.micPackets||0))t='No audio data from browser';else t=micActive?'Microphone connected':'Live microphone'}else if(s.tone)t='Speaker test';else if(s.playing)t='Playing '+s.track;else if(s.repeat)t='Waiting to repeat';if(s.repeat&&s.repeatInterval)t+=' - repeats every '+s.repeatInterval+'s';return t}function networkText(s){if(s.setup)return 'Setup access point - '+s.ip+' - hostname '+s.hostname;if(s.connected)return 'Connected to '+s.ssid+' - '+s.ip+' - hostname '+s.hostname;return 'Offline - hostname '+s.hostname}");
  h += F("function syncVolume(v,force){const input=$('#volume'),label=$('#volumeValue');if(!input)return;if(force||(!volumeDirty&&document.activeElement!==input)){input.value=v;if(label)label.textContent=v}}function sendVolume(v){statusState.volume=Number(v)||0;return post('/volume',{volume:v}).then(t=>{message(t);volumeDirty=false;return t})}function queueVolume(v){volumeDirty=true;syncVolume(v,true);clearTimeout(volumeTimer);volumeTimer=setTimeout(()=>sendVolume(v).catch(e=>message(e.message)),90)}function flushVolume(){clearTimeout(volumeTimer);const input=$('#volume');return volumeDirty&&input?sendVolume(input.value).catch(e=>message(e.message)):Promise.resolve()}function syncMic(){const b=$('#mic');if(b){const on=micActive||statusState.micStreaming;b.classList.toggle('streaming',on);b.setAttribute('aria-label',on?'Stop microphone':'Microphone')}const l=$('#secureLink');if(l){const host=location.hostname||(statusState.hostname?statusState.hostname+'.local':'pico-player.local'),u='https://'+host+'/';l.href=u;l.textContent=u}}async function refresh(){try{const s=await fetch('/status').then(r=>r.json());statusState=s;note(audioText(s));setText('#networkStatus',networkText(s));syncVolume(s.volume,false);syncMic();renderLibrary()}catch(e){}}");
  h += F("function renderLibrary(){const files=(library.files||[]).slice().sort((a,b)=>a.label.localeCompare(b.label)),active=(statusState.playing&&!statusState.tone)?statusState.trackPath:'';const valid=files.filter(f=>f.valid),soundKey=active+'|'+valid.map(f=>f.path+'|'+f.label+'|'+f.size).join('~');const grid=$('#soundGrid');if(grid&&soundKey!==lastSoundKey){lastSoundKey=soundKey;const focused=document.activeElement&&document.activeElement.dataset?document.activeElement.dataset.path:'';grid.innerHTML='';if(!valid.length)grid.appendChild(el('div','empty','No sounds uploaded'));valid.forEach(f=>{const playing=f.path===active,b=el('button',playing?'sound playing':'sound');b.type='button';b.dataset.path=f.path;b.setAttribute('aria-label',(playing?'Pause ':'Play ')+f.label);b.appendChild(document.createTextNode((playing?'Pause ':'')+f.label));b.appendChild(el('small','',playing?'Playing now':bytes(f.size)));b.addEventListener('click',async()=>{try{note(await post(playing?'/stop':'/play',playing?{}:{path:f.path,repeat:repeatValue()}));await refresh()}catch(e){note(e.message)}});grid.appendChild(b)});if(focused)Array.from(grid.querySelectorAll('button')).some(b=>{if(b.dataset.path===focused){b.focus();return true}return false})}");
  h += F("const storageKey=library.total+'|'+library.used+'|'+library.free;if(storageKey!==lastStorageKey){lastStorageKey=storageKey;setText('#storageText',bytes(library.free)+' free of '+bytes(library.total));const bar=$('#storageBar');if(bar)bar.style.width=(library.total?Math.min(100,library.used/library.total*100):0)+'%'}const list=$('#fileList'),fileKey=files.map(f=>f.path+'|'+f.label+'|'+f.valid+'|'+f.size+'|'+f.sampleRate+'|'+f.channels).join('~');if(list&&fileKey!==lastFileKey){lastFileKey=fileKey;list.innerHTML='';if(!files.length)list.appendChild(el('div','empty','No sounds uploaded'));files.forEach(f=>{const row=el('div','file-row'),meta=el('div'),title=el('div','file-title',f.label),detail=el('div','file-meta',bytes(f.size)+(f.valid?' - '+f.sampleRate+' Hz '+(f.channels==1?'mono':'stereo'):' - unsupported WAV')),del=el('button','danger','Delete');del.type='button';del.setAttribute('aria-label','Delete '+f.label);del.addEventListener('click',async()=>{if(!confirm('Delete '+f.label+'?'))return;try{message(await post('/delete-file',{path:f.path}));await loadFiles()}catch(e){message(e.message)}});meta.appendChild(title);meta.appendChild(detail);row.appendChild(meta);row.appendChild(del);list.appendChild(row)})}}");
  h += F("async function loadFiles(){try{library=await fetch('/files').then(r=>{if(!r.ok)throw Error('Could not read files');return r.json()});renderLibrary()}catch(e){message(e.message)}}");
  h += F("const up=$('#uploadForm');if(up)up.addEventListener('submit',e=>{e.preventDefault();const input=$('#audioFile'),file=input.files&&input.files[0],progress=$('#uploadProgress'),wrap=$('#uploadProgressWrap');if(!file){message('Choose a WAV file');return}message('Uploading '+file.name);if(wrap)wrap.hidden=false;if(progress)progress.value=0;const fd=new FormData();fd.append('size',file.size);fd.append('file',file,file.name);const x=new XMLHttpRequest();x.open('POST','/upload');x.upload.onprogress=e=>{if(progress&&e.lengthComputable)progress.value=Math.round(e.loaded/e.total*100)};x.onload=async()=>{if(x.status>=200&&x.status<300){input.value='';message(x.responseText);await loadFiles()}else message(x.responseText||'Upload failed');if(progress)progress.value=0;if(wrap)wrap.hidden=true};x.onerror=()=>{message('Upload failed');if(progress)progress.value=0;if(wrap)wrap.hidden=true};x.send(fd)});");
  appendMicScript(h);
  h += F("const stop=$('#stop');if(stop)stop.addEventListener('click',async()=>{try{note(await post('/stop',{}));await refresh()}catch(e){note(e.message)}});");
  h += F("$('#volume').addEventListener('input',e=>queueVolume(e.target.value));$('#settings').addEventListener('submit',async e=>{e.preventDefault();clearTimeout(volumeTimer);const f=new FormData(e.target);try{const msg=await post('/settings',Object.fromEntries(f));volumeDirty=false;message(msg);await refresh()}catch(err){message(err.message)}});");
  h += F("document.querySelectorAll('[data-volume]').forEach(b=>b.addEventListener('click',()=>queueVolume(b.dataset.volume)));$('#testSpeaker').addEventListener('click',async()=>{try{await flushVolume();note(await post('/test',{}))}catch(e){note(e.message)}});");
  h += F("$('#showpass').addEventListener('change',e=>$('#password').type=e.target.checked?'text':'password');function syncStatic(){document.body.classList.toggle('static-on',$('#static').checked)}$('#static').addEventListener('change',syncStatic);syncStatic();");
  h += F("$('#scan').addEventListener('click',async()=>{message('Scanning');try{const list=await fetch('/scan').then(r=>r.json());const sel=$('#ssid_select');sel.innerHTML='<option value=\"\">Choose a network</option>';list.filter(n=>n.ssid).sort((a,b)=>b.rssi-a.rssi).forEach(n=>{const o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid+'  '+n.rssi+' dBm  '+n.security;sel.appendChild(o)});message(list.length+' networks found')}catch(e){message(e.message)}});");
  h += F("$('#wifi').addEventListener('submit',async e=>{e.preventDefault();const f=new FormData(e.target);if(!f.get('ssid'))f.set('ssid',f.get('ssid_select')||'');try{message(await post('/wifi',Object.fromEntries(f)))}catch(err){message(err.message)}});");
  h += F("$('#forgetWifi').addEventListener('click',async()=>{if(!confirm('Forget the saved WiFi network and reboot into setup mode? Sound files will stay on the device.'))return;try{message(await post('/forget-wifi',{}))}catch(e){message(e.message)}});");
  h += F("$('#factory').addEventListener('click',async()=>{if(!confirm('Restore factory settings, delete all uploaded sound files, and reboot into setup mode? Icons will stay on the device.'))return;try{message(await post('/factory',{}))}catch(e){message(e.message)}});loadFiles();refresh();setInterval(refresh,2500);");
  h += F("</script></main></body></html>");
  return h;
}

// Escapes text before inserting it into generated HTML.
String htmlEscape(const String &value) {
  String out;
  out.reserve(value.length() + 8);
  for (size_t i = 0; i < value.length(); i++) {
    char c = value[i];
    switch (c) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      case '\'': out += F("&#39;"); break;
      default: out += c; break;
    }
  }
  return out;
}

// Escapes text before inserting it into hand-built JSON responses.
String jsonEscape(const String &value) {
  String out;
  out.reserve(value.length() + 8);
  for (size_t i = 0; i < value.length(); i++) {
    char c = value[i];
    switch (c) {
      case '\\': out += F("\\\\"); break;
      case '"': out += F("\\\""); break;
      case '\n': out += F("\\n"); break;
      case '\r': out += F("\\r"); break;
      case '\t': out += F("\\t"); break;
      default:
        if ((uint8_t)c < 0x20) {
          out += ' ';
        } else {
          out += c;
        }
        break;
    }
  }
  return out;
}

// Converts WiFi encryption constants into labels for the browser.
String encToString(uint8_t enc) {
  switch (enc) {
    case ENC_TYPE_NONE: return "Open";
    case ENC_TYPE_TKIP: return "WPA";
    case ENC_TYPE_CCMP: return "WPA2";
    case ENC_TYPE_AUTO: return "Auto";
    default: return "Unknown";
  }
}

// Reads checkbox-like form arguments consistently.
bool argIsChecked(const char *name) {
  if (!requestServer().hasArg(name)) {
    return false;
  }
  String value = requestServer().arg(name);
  return value == "1" || value == "on" || value == "true";
}
