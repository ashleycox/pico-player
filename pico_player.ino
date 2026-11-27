#include "PicoPlayerCommon.h"

// Main Arduino sketch: owns shared hardware objects and coordinates module services.

const IPAddress AP_IP(192, 168, 4, 1);
const IPAddress AP_MASK(255, 255, 255, 0);
const char *AP_SSID = "PicoPlayer-Setup";
const char *CONFIG_PATH = "/config.json";
const char *ICON_SVG_PATH = "/audio-player-icon.svg";
const char *APPLE_TOUCH_ICON_PATH = "/apple-touch-icon.png";
const char *ICON_192_PATH = "/icon-192.png";
const char *MANIFEST_PATH = "/manifest.webmanifest";

AppConfig config;
PlaybackState playback;
UploadState uploadState;
LiveMicState liveMic;
I2S i2s(OUTPUT, I2S_BCLK_PIN, I2S_DOUT_PIN);
WebServer server(80);
WebServerSecure secureServer(443);
BearSSL::WiFiServerSecure micServer(MIC_STREAM_PORT);
ServerSessions httpsSessionCache(3);
ServerSession micSessionStore[2];
BearSSL::ServerSessions micSessionCache(micSessionStore, 2);
BearSSL::X509List *tlsServerCert = nullptr;
BearSSL::PrivateKey *tlsServerKey = nullptr;
HTTPServer *activeServer = &server;
DNSServer dnsServer;
BearSSL::WiFiClientSecure micClient;

bool fsReady = false;
bool setupMode = false;
bool mdnsReady = false;
bool i2sReady = false;
bool secureServicesReady = false;
bool rebootPending = false;
uint32_t rebootAt = 0;
bool volumeSavePending = false;
uint32_t volumeSaveAt = 0;
String bootMessage;
bool repeatActive = false;
String repeatSoundPath;
uint32_t repeatIntervalMs = 0;
uint32_t repeatNextAt = 0;
uint8_t systemCueQueue[SYSTEM_CUE_QUEUE_SIZE];
uint8_t systemCueHead = 0;
uint8_t systemCueTail = 0;

// Route handlers use this to reply through whichever server accepted the request.
HTTPServer &requestServer() {
  return *activeServer;
}

// Initializes storage, audio, routes, networking, optional HTTPS, and the status LED.
void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);
  Serial.begin(115200);
  delay(200);

  fsReady = LittleFS.begin();
  if (!fsReady) {
    bootMessage = "LittleFS did not mount. Rebuild with a filesystem partition.";
  } else {
    loadConfig();
  }

  initAudio(DEFAULT_SAMPLE_RATE, false);
  queueSystemCue(SYSTEM_CUE_BOOT);
  configureRoutes(server);
  configureRoutes(secureServer);

  if (!fsReady || config.ssid.length() == 0) {
    startSetupPortal(fsReady ? "No network is configured." : bootMessage);
    queueSystemCue(SYSTEM_CUE_SETUP);
  } else if (!connectStation()) {
    startSetupPortal("Could not connect to the saved network.");
    queueSystemCue(SYSTEM_CUE_NETWORK_ERROR);
    queueSystemCue(SYSTEM_CUE_SETUP);
  } else {
    setupMode = false;
    Serial.print("Connected: ");
    Serial.println(WiFi.localIP());
    if (MDNS.begin(config.hostname.c_str())) {
      MDNS.addService("http", "tcp", 80);
      if (config.micEnabled) {
        MDNS.addService("https", "tcp", 443);
      }
      mdnsReady = true;
    }
  }

  server.begin();
  if (!setupMode && config.micEnabled) {
    configureSecureServices();
  }
  digitalWrite(LED_BUILTIN, HIGH);
}

// Services audio first, then network/UI work, then audio again to avoid underruns.
void loop() {
  serviceAudio();
  if (setupMode) {
    dnsServer.processNextRequest();
  } else if (mdnsReady) {
    MDNS.update();
  }
  activeServer = &server;
  server.handleClient();
  if (secureServicesReady) {
    activeServer = &secureServer;
    secureServer.handleClient();
    serviceMicServer();
  }
  serviceAudio();
  serviceRepeat();
  serviceSystemCue();
  serviceVolumeSave();
  serviceReboot();
}
