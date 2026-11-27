#include "PicoPlayerCommon.h"

// Secure microphone WebSocket handling and live PCM buffering.

// Encodes bytes for the WebSocket handshake accept header.
String base64Encode(const uint8_t *data, size_t length) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  String out;
  out.reserve(((length + 2) / 3) * 4);
  for (size_t i = 0; i < length; i += 3) {
    uint32_t value = ((uint32_t)data[i]) << 16;
    if (i + 1 < length) {
      value |= ((uint32_t)data[i + 1]) << 8;
    }
    if (i + 2 < length) {
      value |= data[i + 2];
    }
    out += alphabet[(value >> 18) & 0x3f];
    out += alphabet[(value >> 12) & 0x3f];
    out += (i + 1 < length) ? alphabet[(value >> 6) & 0x3f] : '=';
    out += (i + 2 < length) ? alphabet[value & 0x3f] : '=';
  }
  return out;
}

// Builds the WebSocket accept value from the browser key.
String webSocketAccept(const String &key) {
  uint8_t digest[20];
  String input = key + F("258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
  sha1(input, digest);
  return base64Encode(digest, sizeof(digest));
}

// Reads a CRLF-delimited WebSocket handshake line without starving audio.
bool readWsLine(BearSSL::WiFiClientSecure &client, String &line, uint32_t timeoutMs) {
  line = "";
  uint32_t started = millis();
  while (millis() - started < timeoutMs) {
    serviceAudio();
    if (!client.connected()) {
      return false;
    }
    if (!client.available()) {
      delay(1);
      continue;
    }
    int c = client.read();
    if (c < 0) {
      continue;
    }
    if (c == '\r') {
      continue;
    }
    if (c == '\n') {
      return true;
    }
    if (line.length() < 180) {
      line += (char)c;
    }
  }
  return false;
}

// Reads one byte from the secure microphone stream with a timeout.
bool readWsByte(BearSSL::WiFiClientSecure &client, uint8_t &value, uint32_t timeoutMs) {
  uint32_t started = millis();
  while (millis() - started < timeoutMs) {
    serviceAudio();
    if (!client.connected()) {
      return false;
    }
    if (!client.available()) {
      delay(1);
      continue;
    }
    int c = client.read();
    if (c < 0) {
      continue;
    }
    value = (uint8_t)c;
    return true;
  }
  return false;
}

// Upgrades a secure TCP client to the microphone WebSocket endpoint.
bool performMicHandshake(BearSSL::WiFiClientSecure &client) {
  String line;
  if (!readWsLine(client, line, 4000)) {
    return false;
  }
  if (!line.startsWith("GET /mic-stream ")) {
    client.print(F("HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n"));
    return false;
  }

  String key;
  while (readWsLine(client, line, 2500)) {
    if (line.length() == 0) {
      break;
    }
    int colon = line.indexOf(':');
    if (colon <= 0) {
      continue;
    }
    String name = line.substring(0, colon);
    String value = line.substring(colon + 1);
    name.toLowerCase();
    value.trim();
    if (name == "sec-websocket-key") {
      key = value;
    }
  }

  if (key.length() == 0) {
    client.print(F("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n"));
    return false;
  }

  String accept = webSocketAccept(key);
  client.print(F("HTTP/1.1 101 Switching Protocols\r\n"));
  client.print(F("Upgrade: websocket\r\n"));
  client.print(F("Connection: Upgrade\r\n"));
  client.print(F("Sec-WebSocket-Accept: "));
  client.print(accept);
  client.print(F("\r\n\r\n"));
  return true;
}

// Accepts one live microphone WebSocket client at a time.
void serviceMicServer() {
  if (!secureServicesReady || !config.micEnabled) {
    return;
  }

  if (liveMic.websocket) {
    serviceMicFrames();
    return;
  }

  BearSSL::WiFiClientSecure incoming = micServer.accept();
  if (!incoming) {
    return;
  }

  if (!performMicHandshake(incoming)) {
    incoming.stop();
    return;
  }

  micClient = incoming;
  startLiveMic();
}

// Parses masked browser WebSocket frames into PCM samples.
void serviceMicFrames() {
  if (!liveMic.websocket) {
    return;
  }
  if (!micClient.connected()) {
    stopLiveMic(true);
    return;
  }

  uint8_t framesProcessed = 0;
  while (micClient.available() >= 2 && framesProcessed < 6) {
    uint8_t first;
    uint8_t second;
    if (!readWsByte(micClient, first, 25) || !readWsByte(micClient, second, 25)) {
      return;
    }

    uint8_t opcode = first & 0x0f;
    bool masked = (second & 0x80) != 0;
    uint64_t length = second & 0x7f;
    if (length == 126) {
      uint8_t b0, b1;
      if (!readWsByte(micClient, b0, 25) || !readWsByte(micClient, b1, 25)) {
        return;
      }
      length = ((uint16_t)b0 << 8) | b1;
    } else if (length == 127) {
      length = 0;
      for (uint8_t i = 0; i < 8; i++) {
        uint8_t b;
        if (!readWsByte(micClient, b, 25)) {
          return;
        }
        length = (length << 8) | b;
      }
    }

    if (!masked || length > 8192) {
      stopLiveMic(true);
      return;
    }

    uint8_t mask[4];
    for (uint8_t i = 0; i < 4; i++) {
      if (!readWsByte(micClient, mask[i], 25)) {
        return;
      }
    }

    if (opcode == 0x8) {
      stopLiveMic(true);
      return;
    }

    for (uint64_t i = 0; i < length; i++) {
      uint8_t b;
      if (!readWsByte(micClient, b, 60)) {
        stopLiveMic(true);
        return;
      }
      b ^= mask[i & 3];

      if (opcode == 0x2 || opcode == 0x0) {
        if (!liveMic.partialSample) {
          liveMic.partialByte = b;
          liveMic.partialSample = true;
        } else {
          int16_t sample = (int16_t)((uint16_t)liveMic.partialByte | ((uint16_t)b << 8));
          pushMicSample(sample);
          liveMic.partialSample = false;
        }
      }
    }

    if (opcode == 0x2 || opcode == 0x0) {
      liveMic.lastPacketAt = millis();
      liveMic.packetCount++;
      uint32_t received = (uint32_t)length;
      if (UINT32_MAX - liveMic.bytesReceived < received) {
        liveMic.bytesReceived = UINT32_MAX;
      } else {
        liveMic.bytesReceived += received;
      }
    }
    framesProcessed++;
  }

  if (liveMic.active && millis() - liveMic.lastPacketAt > MIC_IDLE_TIMEOUT_MS) {
    stopLiveMic(true);
  }
}

// Switches audio output into live microphone mode.
void startLiveMic() {
  clearRepeat();
  stopPlayback(true);
  initAudio(MIC_SAMPLE_RATE, true);
  resetMicBuffer();
  liveMic.active = i2sReady;
  liveMic.websocket = i2sReady;
  liveMic.startedAt = millis();
  liveMic.lastPacketAt = liveMic.startedAt;
  liveMic.packetCount = 0;
  liveMic.bytesReceived = 0;
  liveMic.outputBytes = 0;
  liveMic.outputOffset = 0;
  if (!i2sReady) {
    micClient.stop();
  }
}

// Stops live microphone mode and optionally restores default audio timing.
void stopLiveMic(bool resetOutput) {
  if (liveMic.websocket && micClient) {
    micClient.stop();
  }
  liveMic.active = false;
  liveMic.websocket = false;
  liveMic.outputBytes = 0;
  liveMic.outputOffset = 0;
  resetMicBuffer();
  if (resetOutput) {
    initAudio(DEFAULT_SAMPLE_RATE, true);
  }
}

// Returns the number of queued microphone samples.
size_t micSamplesAvailable() {
  if (liveMic.head >= liveMic.tail) {
    return liveMic.head - liveMic.tail;
  }
  return MIC_RING_SAMPLES - liveMic.tail + liveMic.head;
}

// Adds a microphone sample, dropping the oldest sample if the ring is full.
bool pushMicSample(int16_t sample) {
  size_t next = (liveMic.head + 1) % MIC_RING_SAMPLES;
  if (next == liveMic.tail) {
    liveMic.tail = (liveMic.tail + 1) % MIC_RING_SAMPLES;
    liveMic.overflow = true;
  }
  liveMic.samples[liveMic.head] = sample;
  liveMic.head = next;

  // Keep latency bounded by dropping old audio instead of playing it late.
  while (micSamplesAvailable() > MIC_MAX_BUFFERED_SAMPLES) {
    liveMic.tail = (liveMic.tail + 1) % MIC_RING_SAMPLES;
    liveMic.overflow = true;
  }
  return true;
}

// Removes one microphone sample from the ring buffer.
bool popMicSample(int16_t &sample) {
  if (liveMic.head == liveMic.tail) {
    return false;
  }
  sample = liveMic.samples[liveMic.tail];
  liveMic.tail = (liveMic.tail + 1) % MIC_RING_SAMPLES;
  return true;
}

// Clears microphone ring-buffer and partial-frame state.
void resetMicBuffer() {
  liveMic.head = 0;
  liveMic.tail = 0;
  liveMic.overflow = false;
  liveMic.partialSample = false;
  liveMic.partialByte = 0;
}

// Feeds queued microphone samples to I2S as stereo frames.
void serviceLiveMicAudio() {
  if (!liveMic.active || !i2sReady) {
    return;
  }

  for (uint8_t pass = 0; pass < 2; pass++) {
    if (liveMic.outputOffset < liveMic.outputBytes) {
      int available = i2s.availableForWrite();
      if (available <= 0) {
        return;
      }
      size_t remaining = liveMic.outputBytes - liveMic.outputOffset;
      size_t toWrite = min(remaining, (size_t)available);
      toWrite -= toWrite % 4;
      if (toWrite == 0) {
        return;
      }
      size_t written = i2s.write(((uint8_t *)liveMic.output) + liveMic.outputOffset, toWrite);
      liveMic.outputOffset += written;
      if (written == 0) {
        return;
      }
      continue;
    }

    liveMic.outputBytes = 0;
    liveMic.outputOffset = 0;

    size_t availableSamples = micSamplesAvailable();
    if (availableSamples == 0 && !liveMic.websocket) {
      stopLiveMic(false);
      return;
    }

    size_t frames = min((size_t)AUDIO_FRAMES_PER_CHUNK, availableSamples);
    if (frames == 0) {
      frames = AUDIO_FRAMES_PER_CHUNK;
      for (size_t frame = 0; frame < frames; frame++) {
        liveMic.output[frame * 2] = 0;
        liveMic.output[frame * 2 + 1] = 0;
      }
    } else {
      for (size_t frame = 0; frame < frames; frame++) {
        int16_t sample = 0;
        popMicSample(sample);
        sample = scaleSample(sample);
        liveMic.output[frame * 2] = sample;
        liveMic.output[frame * 2 + 1] = sample;
      }
    }

    liveMic.outputBytes = frames * 2 * sizeof(int16_t);
  }
}
