#pragma once

// Shared declarations for the Pico Player firmware modules.
//
// The sketch owns the hardware/server objects so Arduino startup stays simple.
// Feature modules include this header and operate on those shared objects.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <Hash.h>
#include <I2S.h>
#include <LEAmDNS.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <WebServerSecure.h>
#include <WiFi.h>

#include "PicoPlayerTls.h"

constexpr uint8_t I2S_BCLK_PIN = 20;
constexpr uint8_t I2S_LRCLK_PIN = I2S_BCLK_PIN + 1;
constexpr uint8_t I2S_DOUT_PIN = 22;
constexpr uint32_t DEFAULT_SAMPLE_RATE = 16000;

constexpr uint8_t DNS_PORT = 53;
constexpr uint16_t MIC_STREAM_PORT = 4443;
constexpr uint32_t MIC_SAMPLE_RATE = 16000;
constexpr uint32_t MIC_IDLE_TIMEOUT_MS = 6000;
constexpr size_t MIC_RING_SAMPLES = 4096;
constexpr size_t MIC_MAX_BUFFERED_SAMPLES = 1024;
constexpr size_t AUDIO_FRAMES_PER_CHUNK = 128;
constexpr size_t SYSTEM_CUE_QUEUE_SIZE = 4;

constexpr uint8_t SYSTEM_CUE_NONE = 0;
constexpr uint8_t SYSTEM_CUE_BOOT = 1;
constexpr uint8_t SYSTEM_CUE_SETUP = 2;
constexpr uint8_t SYSTEM_CUE_NETWORK_ERROR = 3;

extern const IPAddress AP_IP;
extern const IPAddress AP_MASK;
extern const char *AP_SSID;
extern const char *CONFIG_PATH;
extern const char *ICON_SVG_PATH;
extern const char *APPLE_TOUCH_ICON_PATH;
extern const char *ICON_192_PATH;
extern const char *MANIFEST_PATH;

// Persistent user-facing settings stored in LittleFS as JSON.
struct AppConfig {
  String ssid;
  String password;
  String hostname = "pico-player";
  bool useStaticIp = false;
  String ip;
  String gateway;
  String subnet;
  String dns;
  bool loopFile = false;
  uint8_t volume = 80;
  bool micEnabled = false;
  bool holdToTalk = true;
};

// Parsed metadata for the supported 16-bit PCM WAV files.
struct WavInfo {
  uint32_t sampleRate = 0;
  uint32_t dataOffset = 0;
  uint32_t dataSize = 0;
  uint16_t channels = 0;
  uint16_t bitsPerSample = 0;
};

// State used while streaming either a WAV file or the generated speaker test tune.
struct PlaybackState {
  File file;
  bool active = false;
  bool tone = false;
  String path;
  String label;
  uint8_t toneTune = 0;
  uint32_t dataRemaining = 0;
  uint16_t channels = 0;
  uint32_t toneFramesRemaining = 0;
  uint32_t toneStepFrames = 0;
  uint32_t tonePhase = 0;
  uint32_t tonePhaseStep = 0;
  uint8_t toneStep = 0;
  uint8_t toneWaveform = 0;
  uint16_t toneLevel = 0;
  uint8_t input[AUDIO_FRAMES_PER_CHUNK * 2 * sizeof(int16_t)];
  int16_t output[AUDIO_FRAMES_PER_CHUNK * 2];
  size_t outputBytes = 0;
  size_t outputOffset = 0;
};

// State for the chunked browser upload handler.
struct UploadState {
  File file;
  bool active = false;
  bool complete = false;
  bool failed = false;
  bool removePartial = false;
  uint64_t expectedBytes = 0;
  uint64_t maxBytes = 0;
  uint64_t writtenBytes = 0;
  String path;
  String filename;
  String error;
};

// Ring-buffered PCM samples received from the secure microphone WebSocket.
struct LiveMicState {
  bool active = false;
  bool websocket = false;
  bool overflow = false;
  bool partialSample = false;
  uint8_t partialByte = 0;
  uint32_t startedAt = 0;
  uint32_t lastPacketAt = 0;
  uint32_t packetCount = 0;
  uint32_t bytesReceived = 0;
  int16_t samples[MIC_RING_SAMPLES];
  size_t head = 0;
  size_t tail = 0;
  int16_t output[AUDIO_FRAMES_PER_CHUNK * 2];
  size_t outputBytes = 0;
  size_t outputOffset = 0;
};

extern AppConfig config;
extern PlaybackState playback;
extern UploadState uploadState;
extern LiveMicState liveMic;
extern I2S i2s;
extern WebServer server;
extern WebServerSecure secureServer;
extern BearSSL::WiFiServerSecure micServer;
extern ServerSessions httpsSessionCache;
extern ServerSession micSessionStore[2];
extern BearSSL::ServerSessions micSessionCache;
extern BearSSL::X509List *tlsServerCert;
extern BearSSL::PrivateKey *tlsServerKey;
extern HTTPServer *activeServer;
extern DNSServer dnsServer;
extern BearSSL::WiFiClientSecure micClient;

extern bool fsReady;
extern bool setupMode;
extern bool mdnsReady;
extern bool i2sReady;
extern bool secureServicesReady;
extern bool rebootPending;
extern uint32_t rebootAt;
extern bool volumeSavePending;
extern uint32_t volumeSaveAt;
extern String bootMessage;
extern bool repeatActive;
extern String repeatSoundPath;
extern uint32_t repeatIntervalMs;
extern uint32_t repeatNextAt;
extern uint8_t systemCueQueue[SYSTEM_CUE_QUEUE_SIZE];
extern uint8_t systemCueHead;
extern uint8_t systemCueTail;

// Returns the server currently handling a request, HTTP or HTTPS.
HTTPServer &requestServer();

// Settings, networking, and secure-service lifecycle.
String cleanHostname(String value);
bool parseIpField(const String &value, IPAddress &address, bool required);
bool loadConfig();
bool saveConfig();
void configureSecureServices();
void startSetupPortal(const String &reason);
bool connectStation();
void scheduleVolumeSave();
void serviceVolumeSave();

// Web routes, page rendering, uploads, and request helpers.
void configureRoutes(HTTPServer &web);
void handleRoot();
void handleCertificateProfile();
void handleRootCertificate();
void handleMicWorklet();
void handleScan();
void handleStatus();
void handlePlay();
void handleStop();
void handleTestSpeaker();
void handleVolume();
void handleSaveSettings();
void handleSaveWifi();
void handleForgetWifi();
void handleFactoryReset();
void handleFiles();
void handleDeleteFile();
void handleUploadComplete();
void handleFileUpload();
void handleIconSvg();
void handleAppleTouchIcon();
void handleIcon192();
void handleManifest();
void handleNotFound();
String buildPage();
String htmlEscape(const String &value);
String jsonEscape(const String &value);
String encToString(uint8_t enc);
bool argIsChecked(const char *name);
bool parsePathArg(String &path);
bool isSoundPath(const String &path);
bool isReservedPath(const String &path);
String sanitizeUploadFilename(String filename);
String soundLabelFromPath(const String &path);
bool sendLittleFsFile(const char *path, const char *contentType);
bool getStorageInfo(FSInfo &info);
uint64_t fileSizeForPath(const char *path);
uint64_t availableForPath(const String &path);
uint64_t parseUnsignedArg(const String &value);
void resetUploadState();
void failUpload(const String &message);
uint16_t deleteSoundFiles();

// Secure microphone WebSocket and live PCM ring buffer.
String webSocketAccept(const String &key);
String base64Encode(const uint8_t *data, size_t length);
bool readWsLine(BearSSL::WiFiClientSecure &client, String &line, uint32_t timeoutMs);
bool readWsByte(BearSSL::WiFiClientSecure &client, uint8_t &value, uint32_t timeoutMs);
bool performMicHandshake(BearSSL::WiFiClientSecure &client);
void serviceMicServer();
void serviceMicFrames();
void startLiveMic();
void stopLiveMic(bool resetOutput);
size_t micSamplesAvailable();
bool pushMicSample(int16_t sample);
bool popMicSample(int16_t &sample);
void resetMicBuffer();
void serviceLiveMicAudio();

// I2S playback, speaker test tune, and WAV parsing.
void initAudio(uint32_t sampleRate = DEFAULT_SAMPLE_RATE, bool resetOutput = false);
void stopPlayback(bool resetOutput);
void clearRepeat();
bool startPlayback(const String &path);
bool startTestTone();
bool startSystemCue(uint8_t cue);
void queueSystemCue(uint8_t cue);
void clearSystemCues();
void serviceSystemCue();
void serviceAudio();
void serviceRepeat();
bool readWavInfo(File &file, WavInfo &info);
bool readExact(File &file, uint8_t *buffer, size_t length);
uint16_t readLe16(const uint8_t *buffer);
uint32_t readLe32(const uint8_t *buffer);
int16_t scaleSample(int16_t sample);

// Deferred reboot after settings changes.
void scheduleReboot(uint32_t delayMs = 1500);
void serviceReboot();
