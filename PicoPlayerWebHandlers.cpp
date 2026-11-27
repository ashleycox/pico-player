#include "PicoPlayerCommon.h"

// HTTP route handlers for control, settings, and network workflows.

// Registers every HTTP route on both the HTTP and HTTPS servers.
void configureRoutes(HTTPServer &web) {
  web.on("/", HTTP_GET, handleRoot);
  web.on("/pico-player-root.mobileconfig", HTTP_GET, handleCertificateProfile);
  web.on("/pico-player-root-ca.pem", HTTP_GET, handleRootCertificate);
  web.on("/mic-worklet.js", HTTP_GET, handleMicWorklet);
  web.on("/scan", HTTP_GET, handleScan);
  web.on("/status", HTTP_GET, handleStatus);
  web.on("/play", HTTP_POST, handlePlay);
  web.on("/stop", HTTP_POST, handleStop);
  web.on("/test", HTTP_POST, handleTestSpeaker);
  web.on("/volume", HTTP_POST, handleVolume);
  web.on("/settings", HTTP_POST, handleSaveSettings);
  web.on("/wifi", HTTP_POST, handleSaveWifi);
  web.on("/forget-wifi", HTTP_POST, handleForgetWifi);
  web.on("/factory", HTTP_POST, handleFactoryReset);
  web.on("/files", HTTP_GET, handleFiles);
  web.on("/delete-file", HTTP_POST, handleDeleteFile);
  web.on("/upload", HTTP_POST, handleUploadComplete, handleFileUpload);
  web.on("/icon.svg", HTTP_GET, handleIconSvg);
  web.on("/favicon.svg", HTTP_GET, handleIconSvg);
  web.on("/favicon.ico", HTTP_GET, handleAppleTouchIcon);
  web.on("/apple-touch-icon.png", HTTP_GET, handleAppleTouchIcon);
  web.on("/icon-192.png", HTTP_GET, handleIcon192);
  web.on("/manifest.webmanifest", HTTP_GET, handleManifest);
  web.on("/generate_204", HTTP_GET, handleRoot);
  web.on("/fwlink", HTTP_GET, handleRoot);
  web.on("/hotspot-detect.html", HTTP_GET, handleRoot);
  web.onNotFound(handleNotFound);
}

// Serves the main control page.
void handleRoot() {
  requestServer().send(200, "text/html", buildPage());
}

// Serves the low-latency browser audio processor used by Safari and modern Chrome.
void handleMicWorklet() {
  String js;
  js.reserve(1400);
  js += F("class PicoPlayerMicProcessor extends AudioWorkletProcessor{");
  js += F("constructor(){super();this.chunk=new Float32Array(1024);this.offset=0}");
  js += F("process(inputs,outputs){const input=inputs[0],channel=input&&input[0];");
  js += F("if(channel&&channel.length){let i=0;while(i<channel.length){const n=Math.min(channel.length-i,this.chunk.length-this.offset);this.chunk.set(channel.subarray(i,i+n),this.offset);this.offset+=n;i+=n;if(this.offset===this.chunk.length){const out=new Float32Array(this.chunk.length);out.set(this.chunk);this.port.postMessage(out,[out.buffer]);this.offset=0}}}");
  js += F("const output=outputs[0];if(output){for(let c=0;c<output.length;c++)output[c].fill(0)}return true}}");
  js += F("registerProcessor('pico-player-mic',PicoPlayerMicProcessor);");
  requestServer().sendHeader("Cache-Control", "no-store");
  requestServer().send(200, "application/javascript", js);
}

// Serves the generated iOS/iPadOS certificate profile.
void handleCertificateProfile() {
  String tlsError;
  String profile;
  if (!buildLocalTlsProfile(profile, tlsError)) {
    requestServer().send(404, "text/plain", tlsError.length() > 0 ? tlsError : String(F("Local certificate not available")));
    return;
  }
  requestServer().sendHeader("Content-Disposition", "attachment; filename=pico-player-root.mobileconfig");
  requestServer().send(200, "application/x-apple-aspen-config", profile);
}

// Serves the generated root certificate for non-iOS installs.
void handleRootCertificate() {
  String tlsError;
  String rootPem;
  if (!loadLocalRootCert(rootPem, tlsError)) {
    requestServer().send(404, "text/plain", tlsError.length() > 0 ? tlsError : String(F("Local certificate not available")));
    return;
  }
  requestServer().sendHeader("Content-Disposition", "attachment; filename=pico-player-local-root-ca.pem");
  requestServer().send(200, "application/x-x509-ca-cert", rootPem);
}

// Returns nearby WiFi networks as JSON for the setup form.
void handleScan() {
  int count = WiFi.scanNetworks();
  String out = "[";
  for (int i = 0; i < count; i++) {
    const char *ssid = WiFi.SSID(i);
    if (i > 0) {
      out += ",";
    }
    out += "{\"ssid\":\"";
    out += jsonEscape(String(ssid ? ssid : ""));
    out += "\",\"rssi\":";
    out += String(WiFi.RSSI(i));
    out += ",\"channel\":";
    out += String(WiFi.channel(i));
    out += ",\"security\":\"";
    out += encToString(WiFi.encryptionType(i));
    out += "\"}";
  }
  out += "]";
  WiFi.scanDelete();
  requestServer().send(200, "application/json", out);
}

// Returns the current runtime state used by the browser UI.
void handleStatus() {
  String out = "{";
  out += "\"setup\":";
  out += setupMode ? "true" : "false";
  out += ",\"connected\":";
  out += WiFi.connected() ? "true" : "false";
  out += ",\"ssid\":\"";
  out += jsonEscape(WiFi.connected() ? WiFi.SSID() : String(""));
  out += "\",\"ip\":\"";
  out += jsonEscape(setupMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString());
  out += "\",\"hostname\":\"";
  out += jsonEscape(config.hostname);
  out += "\",\"playing\":";
  out += playback.active ? "true" : "false";
  out += ",\"tone\":";
  out += playback.tone ? "true" : "false";
  out += ",\"track\":\"";
  out += jsonEscape(playback.active ? playback.label : String(""));
  out += "\",\"trackPath\":\"";
  out += jsonEscape((playback.active && !playback.tone) ? playback.path : String(""));
  out += "\",\"volume\":";
  out += String(config.volume);
  out += ",\"loop\":";
  out += config.loopFile ? "true" : "false";
  out += ",\"micEnabled\":";
  out += config.micEnabled ? "true" : "false";
  out += ",\"holdToTalk\":";
  out += config.holdToTalk ? "true" : "false";
  out += ",\"micStreaming\":";
  out += liveMic.active ? "true" : "false";
  out += ",\"micPackets\":";
  out += String(liveMic.packetCount);
  out += ",\"micBytes\":";
  out += String(liveMic.bytesReceived);
  out += ",\"micLastPacketAge\":";
  out += String((liveMic.active || liveMic.websocket) ? ((millis() - liveMic.lastPacketAt) / 1000) : 0);
  out += ",\"secure\":";
  out += secureServicesReady ? "true" : "false";
  out += ",\"micPort\":";
  out += String(MIC_STREAM_PORT);
  out += ",\"repeat\":";
  out += repeatActive ? "true" : "false";
  out += ",\"repeatInterval\":";
  out += String(repeatIntervalMs / 1000);
  out += "}";
  requestServer().send(200, "application/json", out);
}

// Starts a selected WAV file and optional repeat mode.
void handlePlay() {
  if (requestServer().method() != HTTP_POST) {
    requestServer().send(405, "text/plain", "Method not allowed");
    return;
  }

  String path;
  if (!parsePathArg(path)) {
    clearRepeat();
    requestServer().send(400, "text/plain", "Choose a sound file");
    return;
  }

  uint16_t repeatSeconds = requestServer().arg("repeat").toInt();
  if (repeatSeconds != 10 && repeatSeconds != 20 && repeatSeconds != 30) {
    repeatSeconds = 0;
  }

  repeatActive = repeatSeconds > 0;
  repeatSoundPath = path;
  repeatIntervalMs = (uint32_t)repeatSeconds * 1000;
  repeatNextAt = 0;
  clearSystemCues();
  stopLiveMic(true);

  if (!startPlayback(path)) {
    clearRepeat();
    requestServer().send(400, "text/plain", "Could not start that sound");
    return;
  }
  requestServer().send(200, "text/plain", "Playing " + playback.label);
}

// Stops playback, repeat, and any live microphone stream.
void handleStop() {
  clearRepeat();
  clearSystemCues();
  stopLiveMic(true);
  stopPlayback(true);
  requestServer().send(200, "text/plain", "Stopped");
}

// Starts the generated speaker test tune.
void handleTestSpeaker() {
  clearRepeat();
  clearSystemCues();
  stopLiveMic(true);
  if (!startTestTone()) {
    requestServer().send(500, "text/plain", "Could not start speaker test");
    return;
  }
  requestServer().send(200, "text/plain", "Playing speaker test");
}

// Applies volume immediately and schedules a debounced persistent save.
void handleVolume() {
  if (requestServer().method() != HTTP_POST) {
    requestServer().send(405, "text/plain", "Method not allowed");
    return;
  }
  if (!requestServer().hasArg("volume")) {
    requestServer().send(400, "text/plain", "Missing volume");
    return;
  }

  uint8_t nextVolume = constrain(requestServer().arg("volume").toInt(), 0, 100);
  if (config.volume != nextVolume) {
    config.volume = nextVolume;
    scheduleVolumeSave();
  }
  requestServer().send(200, "text/plain", "Volume " + String(config.volume) + "%");
}

// Saves audio and microphone settings from the browser form.
void handleSaveSettings() {
  bool previousMicEnabled = config.micEnabled;
  config.volume = constrain(requestServer().arg("volume").toInt(), 0, 100);
  config.loopFile = argIsChecked("loop");
  config.micEnabled = argIsChecked("mic");
  config.holdToTalk = argIsChecked("hold");
  volumeSavePending = false;
  if (!saveConfig()) {
    requestServer().send(500, "text/plain", "Settings were not saved");
    return;
  }
  if (previousMicEnabled != config.micEnabled) {
    requestServer().send(200, "text/plain", "Saved. Rebooting to apply microphone HTTPS settings.");
    scheduleReboot();
    return;
  }
  requestServer().send(200, "text/plain", "Saved");
}

// Saves WiFi settings and schedules a reboot so they apply cleanly.
void handleSaveWifi() {
  if (requestServer().method() != HTTP_POST) {
    requestServer().send(405, "text/plain", "Method not allowed");
    return;
  }

  String ssid = requestServer().arg("ssid");
  ssid.trim();
  if (ssid.length() == 0) {
    ssid = requestServer().arg("ssid_select");
    ssid.trim();
  }
  if (ssid.length() == 0) {
    requestServer().send(400, "text/plain", "Choose a network or enter a hidden SSID");
    return;
  }

  String password = requestServer().arg("password");
  String hostname = cleanHostname(requestServer().arg("hostname"));
  bool useStatic = argIsChecked("static");
  String ip = requestServer().arg("ip");
  String gateway = requestServer().arg("gateway");
  String subnet = requestServer().arg("subnet");
  String dns = requestServer().arg("dns");
  ip.trim();
  gateway.trim();
  subnet.trim();
  dns.trim();

  if (useStatic) {
    IPAddress parsed;
    if (!parseIpField(ip, parsed, true) ||
        !parseIpField(gateway, parsed, true) ||
        !parseIpField(subnet, parsed, true) ||
        !parseIpField(dns, parsed, false)) {
      requestServer().send(400, "text/plain", "Check the static IP fields");
      return;
    }
  }

  // Editing hostname/static settings should not silently erase the WiFi password.
  if (ssid == config.ssid && password.length() == 0) {
    password = config.password;
  }

  config.ssid = ssid;
  config.password = password;
  config.hostname = hostname;
  config.useStaticIp = useStatic;
  config.ip = ip;
  config.gateway = gateway;
  config.subnet = subnet;
  config.dns = dns;

  if (!saveConfig()) {
    requestServer().send(500, "text/plain", "Network settings were not saved");
    return;
  }

  scheduleReboot();
  requestServer().send(200, "text/plain", "Saved. Rebooting to apply the network settings.");
}

// Clears only saved WiFi details, preserving sounds and other device settings.
void handleForgetWifi() {
  if (requestServer().method() != HTTP_POST) {
    requestServer().send(405, "text/plain", "Method not allowed");
    return;
  }

  config.ssid = "";
  config.password = "";
  config.useStaticIp = false;
  config.ip = "";
  config.gateway = "";
  config.subnet = "";
  config.dns = "";

  if (!saveConfig()) {
    requestServer().send(500, "text/plain", "WiFi details were not forgotten");
    return;
  }

  scheduleReboot();
  requestServer().send(200, "text/plain", "WiFi details forgotten. Rebooting to setup mode.");
}

// Deletes settings and user sounds, then reboots into setup mode.
void handleFactoryReset() {
  clearRepeat();
  clearSystemCues();
  stopLiveMic(true);
  stopPlayback(true);
  uint16_t removedSounds = deleteSoundFiles();
  if (fsReady && LittleFS.exists(CONFIG_PATH)) {
    LittleFS.remove(CONFIG_PATH);
  }
  scheduleReboot();
  requestServer().send(200, "text/plain", "Factory settings restored. Deleted " + String(removedSounds) + " sound file" + (removedSounds == 1 ? "" : "s") + ". Rebooting to setup mode.");
}

// Handles missing routes and captive-portal probes.
void handleNotFound() {
  if (setupMode) {
    handleRoot();
    return;
  }
  requestServer().send(404, "text/plain", "Not found");
}
