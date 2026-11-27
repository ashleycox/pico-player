#include "PicoPlayerCommon.h"

// LittleFS sound-library, static asset, and upload handling.

namespace {

const char DEFAULT_ICON_SVG[] PROGMEM = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128"><title>Pico Player audio icon</title><rect width="128" height="128" rx="26" fill="#0f766e"/><circle cx="57" cy="64" r="36" fill="#fff6ea"/><circle cx="57" cy="64" r="21" fill="#d7ebe6"/><circle cx="57" cy="64" r="8" fill="#0f766e"/><path d="M48 47v34l28-17-28-17Z" fill="#ef7d4f"/><path d="M87 47c8 9 8 25 0 34" fill="none" stroke="#fff6ea" stroke-width="8" stroke-linecap="round"/><path d="M99 36c15 15 15 41 0 56" fill="none" stroke="#ef7d4f" stroke-width="8" stroke-linecap="round"/><circle cx="32" cy="96" r="5" fill="#ef7d4f"/><rect x="42" y="92" width="26" height="8" rx="4" fill="#13262f" opacity=".22"/></svg>)SVG";
const char DEFAULT_MANIFEST[] PROGMEM = R"JSON({"name":"Pico Player","short_name":"Pico Player","start_url":"/","display":"standalone","background_color":"#eaf6f3","theme_color":"#0f766e","icons":[{"src":"/icon.svg","sizes":"any","type":"image/svg+xml","purpose":"any maskable"}]})JSON";

}  // namespace

// Lists uploaded WAV files and storage usage as JSON.
void handleFiles() {
  FSInfo info;
  if (!getStorageInfo(info)) {
    requestServer().send(500, "text/plain", "Audio storage is not available");
    return;
  }

  uint64_t freeBytes = info.totalBytes > info.usedBytes ? info.totalBytes - info.usedBytes : 0;
  String out;
  out.reserve(1200);
  out += F("{\"total\":");
  out += String((unsigned long)info.totalBytes);
  out += F(",\"used\":");
  out += String((unsigned long)info.usedBytes);
  out += F(",\"free\":");
  out += String((unsigned long)freeBytes);
  out += F(",\"files\":[");
  bool first = true;
  Dir dir = LittleFS.openDir("/");
  while (dir.next()) {
    if (!dir.isFile()) {
      continue;
    }
    String path = "/" + dir.fileName();
    if (!isSoundPath(path)) {
      continue;
    }

    WavInfo wav;
    File file = LittleFS.open(path, "r");
    bool valid = file && readWavInfo(file, wav);
    if (file) {
      file.close();
    }

    if (!first) {
      out += ',';
    }
    first = false;
    out += F("{\"label\":\"");
    out += jsonEscape(soundLabelFromPath(path));
    out += F("\",\"path\":\"");
    out += jsonEscape(path);
    out += F("\",\"name\":\"");
    out += jsonEscape(dir.fileName());
    out += F("\",\"valid\":");
    out += valid ? F("true") : F("false");
    out += F(",\"size\":");
    out += String((unsigned long)dir.fileSize());
    out += F(",\"sampleRate\":");
    out += String((unsigned long)wav.sampleRate);
    out += F(",\"channels\":");
    out += String(wav.channels);
    out += '}';
  }
  out += F("]}");
  requestServer().send(200, "application/json", out);
}

// Deletes a selected WAV file from LittleFS.
void handleDeleteFile() {
  if (requestServer().method() != HTTP_POST) {
    requestServer().send(405, "text/plain", "Method not allowed");
    return;
  }
  if (!fsReady) {
    requestServer().send(500, "text/plain", "Audio storage is not available");
    return;
  }

  String path;
  if (!parsePathArg(path)) {
    requestServer().send(400, "text/plain", "Choose a sound file");
    return;
  }

  if (playback.active && !playback.tone && playback.path == path) {
    stopPlayback(true);
  }
  if (repeatActive && repeatSoundPath == path) {
    clearRepeat();
  }

  if (!LittleFS.exists(path)) {
    requestServer().send(200, "text/plain", "That sound file is already gone");
    return;
  }
  if (!LittleFS.remove(path)) {
    requestServer().send(500, "text/plain", "Could not delete that file");
    return;
  }
  requestServer().send(200, "text/plain", "Deleted " + soundLabelFromPath(path));
}

// Returns the final result of a chunked upload request.
void handleUploadComplete() {
  int code = 400;
  String message = F("No file was uploaded");
  if (uploadState.failed) {
    message = uploadState.error.length() > 0 ? uploadState.error : String(F("Upload failed"));
  } else if (uploadState.complete) {
    code = 200;
    message = "Uploaded " + soundLabelFromPath(uploadState.path);
  }
  resetUploadState();
  requestServer().send(code, "text/plain", message);
}

// Streams an uploaded WAV file into LittleFS with validation.
void handleFileUpload() {
  HTTPUpload &upload = requestServer().upload();

  if (upload.status == UPLOAD_FILE_START) {
    resetUploadState();
    uploadState.active = true;
    uploadState.filename = upload.filename;

    String cleanName = sanitizeUploadFilename(upload.filename);
    uploadState.path = cleanName.length() > 0 ? "/" + cleanName : "";
    uploadState.expectedBytes = parseUnsignedArg(requestServer().arg("size"));
    uploadState.maxBytes = availableForPath(uploadState.path);

    String lowerName = upload.filename;
    lowerName.toLowerCase();
    if (!fsReady) {
      failUpload(F("Audio storage is not available"));
    } else if (upload.filename.length() == 0) {
      failUpload(F("Choose a WAV file"));
    } else if (!lowerName.endsWith(".wav")) {
      failUpload(F("Choose a WAV file"));
    } else if (!isSoundPath(uploadState.path)) {
      failUpload(F("Use a simple WAV filename"));
    } else if (uploadState.expectedBytes == 0) {
      failUpload(F("The selected file is empty"));
    } else if (uploadState.expectedBytes > uploadState.maxBytes) {
      failUpload(F("That file is larger than the available space"));
    }
    if (uploadState.failed) {
      return;
    }

    clearRepeat();
    stopPlayback(true);
    uploadState.file = LittleFS.open(uploadState.path, "w");
    uploadState.removePartial = true;
    if (!uploadState.file) {
      failUpload(F("Could not open storage for writing"));
    }
    return;
  }

  if (!uploadState.active) {
    return;
  }

  if (upload.status == UPLOAD_FILE_WRITE) {
    if (uploadState.failed || upload.currentSize == 0) {
      return;
    }

    uint64_t nextSize = upload.totalSize + upload.currentSize;
    if (nextSize > uploadState.expectedBytes) {
      failUpload(F("The upload size did not match the selected file"));
      return;
    }
    if (nextSize > uploadState.maxBytes) {
      failUpload(F("That file is larger than the available space"));
      return;
    }

    size_t written = uploadState.file.write(upload.buf, upload.currentSize);
    if (written != upload.currentSize) {
      failUpload(F("Storage filled up before the upload finished"));
      return;
    }
    uploadState.writtenBytes += written;
    return;
  }

  if (upload.status == UPLOAD_FILE_END) {
    if (uploadState.failed) {
      return;
    }
    if (uploadState.file) {
      uploadState.file.flush();
      uploadState.file.close();
    }
    if (upload.totalSize != uploadState.expectedBytes || uploadState.writtenBytes != uploadState.expectedBytes) {
      failUpload(F("The upload size did not match the selected file"));
      return;
    }

    File file = LittleFS.open(uploadState.path, "r");
    WavInfo info;
    bool valid = file && readWavInfo(file, info);
    if (file) {
      file.close();
    }
    if (!valid) {
      failUpload(F("Upload a 16-bit PCM WAV file"));
      return;
    }

    uploadState.removePartial = false;
    uploadState.complete = true;
    return;
  }

  if (upload.status == UPLOAD_FILE_ABORTED) {
    failUpload(F("Upload was interrupted"));
  }
}

// Serves the custom or built-in SVG app icon.
void handleIconSvg() {
  if (!sendLittleFsFile(ICON_SVG_PATH, "image/svg+xml")) {
    requestServer().send_P(200, PSTR("image/svg+xml"), DEFAULT_ICON_SVG);
  }
}

// Serves an optional Apple touch icon from LittleFS.
void handleAppleTouchIcon() {
  if (!sendLittleFsFile(APPLE_TOUCH_ICON_PATH, "image/png")) {
    requestServer().send(404, "text/plain", "Icon not found");
  }
}

// Serves an optional 192px app icon from LittleFS.
void handleIcon192() {
  if (!sendLittleFsFile(ICON_192_PATH, "image/png")) {
    requestServer().send(404, "text/plain", "Icon not found");
  }
}

// Serves the custom or built-in web app manifest.
void handleManifest() {
  if (!sendLittleFsFile(MANIFEST_PATH, "application/manifest+json")) {
    requestServer().send_P(200, PSTR("application/manifest+json"), DEFAULT_MANIFEST);
  }
}

// Streams a static file from LittleFS when it exists.
bool sendLittleFsFile(const char *path, const char *contentType) {
  if (!fsReady || !LittleFS.exists(path)) {
    return false;
  }

  File file = LittleFS.open(path, "r");
  if (!file) {
    return false;
  }
  requestServer().sendHeader("Cache-Control", "public, max-age=86400");
  requestServer().streamFile(file, contentType);
  file.close();
  return true;
}

// Reads and validates a sound-file path form argument.
bool parsePathArg(String &path) {
  if (!requestServer().hasArg("path")) {
    return false;
  }
  path = requestServer().arg("path");
  path.trim();
  return isSoundPath(path);
}

// Checks whether a path is a safe root-level WAV filename.
bool isSoundPath(const String &path) {
  if (path.length() < 6 || path.length() > 120 || path[0] != '/' || isReservedPath(path)) {
    return false;
  }
  for (size_t i = 1; i < path.length(); i++) {
    char c = path[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    if (!ok) {
      return false;
    }
  }
  if (path.indexOf('/', 1) >= 0 || path.indexOf("..") >= 0) {
    return false;
  }
  String lower = path;
  lower.toLowerCase();
  return lower.endsWith(".wav");
}

// Keeps uploads from overwriting firmware-managed files.
bool isReservedPath(const String &path) {
  return path == CONFIG_PATH || path == ICON_SVG_PATH || path == APPLE_TOUCH_ICON_PATH ||
         path == ICON_192_PATH || path == MANIFEST_PATH;
}

// Converts an uploaded filename into a safe LittleFS path segment.
String sanitizeUploadFilename(String filename) {
  filename.replace('\\', '/');
  int slash = filename.lastIndexOf('/');
  if (slash >= 0) {
    filename = filename.substring(slash + 1);
  }
  filename.trim();

  String out;
  out.reserve(min((int)filename.length(), 96));
  bool previousUnderscore = false;
  for (size_t i = 0; i < filename.length() && out.length() < 96; i++) {
    char c = filename[i];
    bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    if (alnum || c == '-' || c == '.') {
      out += c;
      previousUnderscore = false;
    } else if (c == '_' || c == ' ') {
      if (out.length() > 0 && !previousUnderscore) {
        out += '_';
        previousUnderscore = true;
      }
    }
  }
  while (out.endsWith("_")) {
    out.remove(out.length() - 1);
  }
  if (out.startsWith(".")) {
    out = "sound" + out;
  }
  return out;
}

// Turns a WAV filename into a friendly button label.
String soundLabelFromPath(const String &path) {
  String label = path;
  if (label.startsWith("/")) {
    label.remove(0, 1);
  }
  String lower = label;
  lower.toLowerCase();
  if (lower.endsWith(".wav")) {
    label.remove(label.length() - 4);
  }
  label.replace('_', ' ');
  label.replace('-', ' ');
  bool makeUpper = true;
  for (size_t i = 0; i < label.length(); i++) {
    char c = label[i];
    if (makeUpper && c >= 'a' && c <= 'z') {
      label.setCharAt(i, c - 32);
      makeUpper = false;
    } else if (c == ' ') {
      makeUpper = true;
    } else {
      makeUpper = false;
    }
  }
  return label.length() > 0 ? label : String(F("Sound"));
}

// Reads LittleFS capacity information.
bool getStorageInfo(FSInfo &info) {
  return fsReady && LittleFS.info(info);
}

// Returns the current size of a LittleFS file.
uint64_t fileSizeForPath(const char *path) {
  if (!fsReady || !LittleFS.exists(path)) {
    return 0;
  }
  File file = LittleFS.open(path, "r");
  if (!file) {
    return 0;
  }
  uint64_t size = file.size();
  file.close();
  return size;
}

// Calculates free space while allowing replacement of an existing file.
uint64_t availableForPath(const String &path) {
  FSInfo info;
  if (!getStorageInfo(info)) {
    return 0;
  }
  uint64_t freeBytes = info.totalBytes > info.usedBytes ? info.totalBytes - info.usedBytes : 0;
  return freeBytes + fileSizeForPath(path.c_str());
}

// Parses a non-negative integer form argument without accepting junk suffixes.
uint64_t parseUnsignedArg(const String &value) {
  uint64_t parsed = 0;
  String copy = value;
  copy.trim();
  for (size_t i = 0; i < copy.length(); i++) {
    char c = copy[i];
    if (c < '0' || c > '9') {
      return 0;
    }
    parsed = parsed * 10 + (uint64_t)(c - '0');
  }
  return parsed;
}

// Clears upload bookkeeping and closes any open upload file.
void resetUploadState() {
  if (uploadState.file) {
    uploadState.file.close();
  }
  uploadState.active = false;
  uploadState.complete = false;
  uploadState.failed = false;
  uploadState.removePartial = false;
  uploadState.expectedBytes = 0;
  uploadState.maxBytes = 0;
  uploadState.writtenBytes = 0;
  uploadState.path = "";
  uploadState.filename = "";
  uploadState.error = "";
}

// Marks the current upload as failed and removes partial data.
void failUpload(const String &message) {
  if (uploadState.failed) {
    return;
  }
  uploadState.failed = true;
  uploadState.complete = false;
  uploadState.error = message;
  if (uploadState.file) {
    uploadState.file.close();
  }
  if (uploadState.removePartial && fsReady && uploadState.path.length() > 0 && LittleFS.exists(uploadState.path)) {
    LittleFS.remove(uploadState.path);
  }
  uploadState.removePartial = false;
}

// Removes all user-uploaded WAV files while leaving icons and other assets intact.
uint16_t deleteSoundFiles() {
  if (!fsReady) {
    return 0;
  }

  uint16_t removed = 0;
  Dir dir = LittleFS.openDir("/");
  while (dir.next()) {
    if (!dir.isFile()) {
      continue;
    }
    String path = "/" + dir.fileName();
    if (isSoundPath(path) && LittleFS.remove(path)) {
      removed++;
    }
  }
  return removed;
}
