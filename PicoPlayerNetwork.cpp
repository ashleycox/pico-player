#include "PicoPlayerCommon.h"

// Configuration, WiFi setup, and HTTPS service startup.

// Normalizes user-entered hostnames for mDNS and certificate SANs.
String cleanHostname(String value) {
  value.trim();
  value.toLowerCase();
  String out;
  out.reserve(31);
  bool previousDash = false;
  for (size_t i = 0; i < value.length() && out.length() < 31; i++) {
    char c = value[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (ok) {
      out += c;
      previousDash = false;
    } else if (c == '-' || c == '_' || c == ' ') {
      if (out.length() > 0 && !previousDash) {
        out += '-';
        previousDash = true;
      }
    }
  }
  while (out.endsWith("-")) {
    out.remove(out.length() - 1);
  }
  if (out.length() == 0) {
    out = "pico-player";
  }
  return out;
}

// Parses optional or required IPv4 form fields.
bool parseIpField(const String &value, IPAddress &address, bool required) {
  String copy = value;
  copy.trim();
  if (copy.length() == 0) {
    address = IPAddress();
    return !required;
  }
  return address.fromString(copy);
}

// Loads persisted user settings from LittleFS into the shared config object.
bool loadConfig() {
  if (!LittleFS.exists(CONFIG_PATH)) {
    return false;
  }

  File file = LittleFS.open(CONFIG_PATH, "r");
  if (!file) {
    return false;
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, file);
  file.close();
  if (error) {
    bootMessage = "Saved settings could not be read.";
    return false;
  }

  config.ssid = doc["ssid"] | "";
  config.password = doc["password"] | "";
  config.hostname = cleanHostname(String(doc["hostname"] | "pico-player"));
  config.useStaticIp = doc["static"] | false;
  config.ip = doc["ip"] | "";
  config.gateway = doc["gateway"] | "";
  config.subnet = doc["subnet"] | "";
  config.dns = doc["dns"] | "";
  config.loopFile = doc["loop"] | false;
  config.volume = constrain((int)(doc["volume"] | 80), 0, 100);
  config.micEnabled = doc["mic"] | false;
  config.holdToTalk = doc["hold"] | true;
  return true;
}

// Writes the current user settings back to LittleFS.
bool saveConfig() {
  if (!fsReady) {
    return false;
  }

  JsonDocument doc;
  doc["ssid"] = config.ssid;
  doc["password"] = config.password;
  doc["hostname"] = cleanHostname(config.hostname);
  doc["static"] = config.useStaticIp;
  doc["ip"] = config.ip;
  doc["gateway"] = config.gateway;
  doc["subnet"] = config.subnet;
  doc["dns"] = config.dns;
  doc["loop"] = config.loopFile;
  doc["volume"] = config.volume;
  doc["mic"] = config.micEnabled;
  doc["hold"] = config.holdToTalk;

  File file = LittleFS.open(CONFIG_PATH, "w");
  if (!file) {
    return false;
  }
  serializeJsonPretty(doc, file);
  file.close();
  return true;
}

// Starts HTTPS and secure microphone sockets after certificate material is ready.
void configureSecureServices() {
  if (secureServicesReady) {
    return;
  }

  String tlsError;
  IPAddress tlsIp = setupMode ? WiFi.softAPIP() : WiFi.localIP();
  if (!ensureLocalTlsMaterial(config.hostname, tlsIp, tlsError)) {
    bootMessage = tlsError.length() > 0 ? tlsError : String(F("HTTPS microphone support could not create its certificate."));
    Serial.println(bootMessage);
    return;
  }

  String certPem;
  String keyPem;
  if (!loadLocalTlsServer(certPem, keyPem, tlsError)) {
    bootMessage = tlsError.length() > 0 ? tlsError : String(F("HTTPS microphone support could not read its certificate."));
    Serial.println(bootMessage);
    return;
  }

  if (!tlsServerCert) {
    tlsServerCert = new BearSSL::X509List(certPem.c_str());
  }
  if (!tlsServerKey) {
    tlsServerKey = new BearSSL::PrivateKey(keyPem.c_str());
  }
  if (!tlsServerCert || !tlsServerKey || !tlsServerKey->isEC()) {
    bootMessage = "HTTPS microphone support could not allocate its certificate.";
    return;
  }

  secureServer.getServer().setECCert(tlsServerCert, BR_KEYTYPE_EC, tlsServerKey);
  secureServer.getServer().setCache(&httpsSessionCache);
  secureServer.begin();

  micServer.setECCert(tlsServerCert, BR_KEYTYPE_EC, tlsServerKey);
  micServer.setCache(&micSessionCache);
  micServer.begin();
  secureServicesReady = true;
  Serial.println("HTTPS microphone services started.");
}

// Starts the captive setup access point when WiFi is missing or invalid.
void startSetupPortal(const String &reason) {
  setupMode = true;
  mdnsReady = false;
  bootMessage = reason;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(AP_IP, AP_IP, AP_MASK);
  WiFi.softAP(AP_SSID);
  dnsServer.start(DNS_PORT, "*", AP_IP);
  Serial.print("Setup AP: ");
  Serial.println(AP_SSID);
  Serial.print("Setup URL: http://");
  Serial.println(AP_IP);
}

// Connects to the saved WiFi network, applying static IP settings when requested.
bool connectStation() {
  IPAddress ip;
  IPAddress gateway;
  IPAddress subnet;
  IPAddress dns;

  WiFi.mode(WIFI_STA);
  WiFi.setTimeout(8000);
  WiFi.setHostname(cleanHostname(config.hostname).c_str());

  if (config.useStaticIp) {
    if (!parseIpField(config.ip, ip, true) ||
        !parseIpField(config.gateway, gateway, true) ||
        !parseIpField(config.subnet, subnet, true) ||
        !parseIpField(config.dns, dns, false)) {
      bootMessage = "Saved static IP settings are invalid.";
      return false;
    }
    if (!dns.isSet()) {
      dns = gateway;
    }
    WiFi.config(ip, dns, gateway, subnet);
  }

  if (config.password.length() > 0) {
    WiFi.beginNoBlock(config.ssid.c_str(), config.password.c_str());
  } else {
    WiFi.beginNoBlock(config.ssid.c_str());
  }

  uint32_t started = millis();
  while (!WiFi.connected() && millis() - started < 18000) {
    delay(100);
  }
  return WiFi.connected();
}

// Schedules a short deferred settings write after live volume changes.
void scheduleVolumeSave() {
  volumeSavePending = true;
  volumeSaveAt = millis() + 600;
}

// Persists the latest live volume once slider movement has settled.
void serviceVolumeSave() {
  if (!volumeSavePending || (int32_t)(millis() - volumeSaveAt) < 0) {
    return;
  }
  volumeSavePending = false;
  if (!saveConfig()) {
    bootMessage = "Volume setting could not be saved.";
  }
}

// Schedules a delayed reboot so HTTP responses can finish.
void scheduleReboot(uint32_t delayMs) {
  rebootPending = true;
  rebootAt = millis() + delayMs;
}

// Performs a pending reboot after its delay expires.
void serviceReboot() {
  if (rebootPending && (int32_t)(millis() - rebootAt) >= 0) {
    rp2040.reboot();
  }
}
