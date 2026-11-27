#include "PicoPlayerCommon.h"

// I2S playback, repeat mode, test tone generation, and WAV parsing.

namespace {

enum TestWaveform : uint8_t {
  TEST_TRIANGLE,
  TEST_SQUARE,
  TEST_SAW,
  TEST_PULSE,
  TEST_CHIME
};

constexpr uint8_t TONE_TUNE_TEST = 10;

struct TestNote {
  uint16_t frequency;
  uint16_t durationMs;
  uint8_t waveform;
  uint16_t level;
};

// A short optimistic test melody that exercises several waveform shapes.
const TestNote TEST_TUNE[] = {
  {523, 120, TEST_TRIANGLE, 7600},
  {659, 120, TEST_SQUARE, 6200},
  {784, 120, TEST_SAW, 6500},
  {1047, 180, TEST_CHIME, 7200},
  {988, 95, TEST_PULSE, 5600},
  {880, 95, TEST_TRIANGLE, 7000},
  {784, 160, TEST_CHIME, 7000},
  {659, 115, TEST_SQUARE, 5600},
  {784, 115, TEST_TRIANGLE, 7200},
  {880, 115, TEST_SAW, 6500},
  {1047, 160, TEST_CHIME, 7400},
  {1175, 120, TEST_PULSE, 5600},
  {1319, 120, TEST_TRIANGLE, 6800},
  {1047, 260, TEST_CHIME, 7600},
  {0, 45, TEST_TRIANGLE, 0},
  {784, 110, TEST_PULSE, 5400},
  {1047, 280, TEST_CHIME, 7400}
};

// Friendly confirmation that the firmware has booted and the audio path works.
const TestNote BOOT_TUNE[] = {
  {523, 80, TEST_CHIME, 5200},
  {659, 90, TEST_TRIANGLE, 5600},
  {784, 120, TEST_CHIME, 6200},
  {1047, 170, TEST_TRIANGLE, 6000}
};

// Gentle repeating-style motif that says the setup access point is waiting.
const TestNote SETUP_TUNE[] = {
  {784, 95, TEST_TRIANGLE, 5200},
  {0, 35, TEST_TRIANGLE, 0},
  {784, 95, TEST_TRIANGLE, 5200},
  {988, 160, TEST_CHIME, 5600}
};

// Short descending warning that resolves into the setup cue when WiFi fails.
const TestNote NETWORK_ERROR_TUNE[] = {
  {392, 140, TEST_SQUARE, 4300},
  {330, 150, TEST_TRIANGLE, 4500},
  {262, 190, TEST_PULSE, 4200},
  {0, 70, TEST_TRIANGLE, 0},
  {523, 140, TEST_CHIME, 5200}
};

constexpr uint8_t TEST_TUNE_LENGTH = sizeof(TEST_TUNE) / sizeof(TEST_TUNE[0]);
constexpr uint8_t BOOT_TUNE_LENGTH = sizeof(BOOT_TUNE) / sizeof(BOOT_TUNE[0]);
constexpr uint8_t SETUP_TUNE_LENGTH = sizeof(SETUP_TUNE) / sizeof(SETUP_TUNE[0]);
constexpr uint8_t NETWORK_ERROR_TUNE_LENGTH = sizeof(NETWORK_ERROR_TUNE) / sizeof(NETWORK_ERROR_TUNE[0]);

const TestNote *notesForTune(uint8_t tune, uint8_t &length) {
  switch (tune) {
    case SYSTEM_CUE_BOOT:
      length = BOOT_TUNE_LENGTH;
      return BOOT_TUNE;
    case SYSTEM_CUE_SETUP:
      length = SETUP_TUNE_LENGTH;
      return SETUP_TUNE;
    case SYSTEM_CUE_NETWORK_ERROR:
      length = NETWORK_ERROR_TUNE_LENGTH;
      return NETWORK_ERROR_TUNE;
    case TONE_TUNE_TEST:
      length = TEST_TUNE_LENGTH;
      return TEST_TUNE;
    default:
      length = 0;
      return nullptr;
  }
}

const char *systemCueLabel(uint8_t cue) {
  switch (cue) {
    case SYSTEM_CUE_BOOT:
      return "Boot sound";
    case SYSTEM_CUE_SETUP:
      return "Setup sound";
    case SYSTEM_CUE_NETWORK_ERROR:
      return "Network error sound";
    default:
      return "";
  }
}

uint32_t phaseStepForFrequency(uint16_t frequency) {
  if (frequency == 0) {
    return 0;
  }
  return (uint32_t)(((uint64_t)frequency << 32) / DEFAULT_SAMPLE_RATE);
}

int32_t triangleWave(uint32_t phase) {
  uint16_t x = phase >> 16;
  if (x < 32768) {
    return ((int32_t)x * 2) - 32768;
  }
  return 32767 - ((int32_t)(x - 32768) * 2);
}

int32_t waveformSample(uint32_t phase, uint8_t waveform) {
  switch (waveform) {
    case TEST_SQUARE:
      return (phase & 0x80000000) ? 32767 : -32768;
    case TEST_SAW:
      return (int16_t)(phase >> 16);
    case TEST_PULSE:
      return ((phase >> 16) < 0x4000) ? 32767 : -32768;
    case TEST_CHIME: {
      int32_t fundamental = triangleWave(phase);
      int32_t octave = triangleWave(phase * 2 + 0x20000000);
      int32_t fifth = triangleWave((uint32_t)((uint64_t)phase * 3 / 2));
      return (fundamental + octave / 2 + fifth / 3) / 2;
    }
    case TEST_TRIANGLE:
    default:
      return triangleWave(phase);
  }
}

uint16_t envelopeScale(uint32_t frame, uint32_t totalFrames) {
  uint32_t attack = min((uint32_t)220, max((uint32_t)1, totalFrames / 5));
  uint32_t release = min((uint32_t)360, max((uint32_t)1, totalFrames / 4));
  if (frame < attack) {
    return (uint16_t)((frame * 1024) / attack);
  }
  uint32_t remaining = totalFrames > frame ? totalFrames - frame : 0;
  if (remaining < release) {
    return (uint16_t)((remaining * 1024) / release);
  }
  return 1024;
}

int16_t testTuneSample(uint32_t phase, uint8_t waveform, uint16_t level, uint32_t frame, uint32_t totalFrames) {
  if (level == 0 || totalFrames == 0) {
    return 0;
  }
  int32_t raw = waveformSample(phase, waveform);
  int32_t shaped = (raw * (int32_t)level) / 32768;
  shaped = (shaped * envelopeScale(frame, totalFrames)) / 1024;
  return scaleSample((int16_t)constrain(shaped, -32768, 32767));
}

bool loadNextToneStep() {
  uint8_t tuneLength = 0;
  const TestNote *notes = notesForTune(playback.toneTune, tuneLength);
  if (!notes) {
    return false;
  }

  while (playback.toneStep < tuneLength) {
    const TestNote &note = notes[playback.toneStep++];
    uint32_t frames = ((uint32_t)note.durationMs * DEFAULT_SAMPLE_RATE) / 1000;
    if (frames == 0) {
      continue;
    }
    playback.toneFramesRemaining = frames;
    playback.toneStepFrames = frames;
    playback.tonePhase = 0;
    playback.tonePhaseStep = phaseStepForFrequency(note.frequency);
    playback.toneWaveform = note.waveform;
    playback.toneLevel = note.level;
    return true;
  }
  return false;
}

bool startGeneratedTune(uint8_t tune, const char *label, bool resetOutput) {
  uint8_t tuneLength = 0;
  if (!notesForTune(tune, tuneLength) || tuneLength == 0) {
    return false;
  }

  stopPlayback(resetOutput);
  initAudio(DEFAULT_SAMPLE_RATE, true);
  if (!i2sReady) {
    return false;
  }

  playback.active = true;
  playback.tone = true;
  playback.toneTune = tune;
  playback.label = label;
  playback.toneStep = 0;
  if (!loadNextToneStep()) {
    stopPlayback(false);
    return false;
  }
  playback.outputBytes = 0;
  playback.outputOffset = 0;
  return true;
}

}  // namespace

// Initializes or retunes the I2S output engine.
void initAudio(uint32_t sampleRate, bool resetOutput) {
  if (resetOutput && i2sReady) {
    i2s.end();
    i2sReady = false;
  }

  if (!i2sReady) {
    i2s.setBitsPerSample(16);
    i2s.setBuffers(8, 256, 0);
    i2sReady = i2s.begin(sampleRate);
    if (!i2sReady) {
      bootMessage = "I2S audio did not start.";
    }
  } else {
    i2s.setFrequency(sampleRate);
  }
}

// Stops current WAV or tone playback and clears playback state.
void stopPlayback(bool resetOutput) {
  if (playback.file) {
    playback.file.close();
  }
  playback.active = false;
  playback.tone = false;
  playback.path = "";
  playback.outputBytes = 0;
  playback.outputOffset = 0;
  playback.dataRemaining = 0;
  playback.toneTune = SYSTEM_CUE_NONE;
  playback.toneFramesRemaining = 0;
  playback.toneStepFrames = 0;
  playback.tonePhase = 0;
  playback.tonePhaseStep = 0;
  playback.toneStep = 0;
  playback.toneWaveform = 0;
  playback.toneLevel = 0;
  playback.label = "";
  if (resetOutput) {
    initAudio(DEFAULT_SAMPLE_RATE, true);
  }
}

// Cancels repeat playback state.
void clearRepeat() {
  repeatActive = false;
  repeatSoundPath = "";
  repeatIntervalMs = 0;
  repeatNextAt = 0;
}

// Opens and starts a validated 16-bit PCM WAV file.
bool startPlayback(const String &path) {
  if (!fsReady || !isSoundPath(path) || !LittleFS.exists(path)) {
    return false;
  }

  stopPlayback(true);

  File file = LittleFS.open(path, "r");
  if (!file) {
    return false;
  }

  WavInfo info;
  if (!readWavInfo(file, info)) {
    file.close();
    return false;
  }

  initAudio(info.sampleRate, true);
  if (!i2sReady) {
    file.close();
    return false;
  }

  file.seek(info.dataOffset);
  playback.file = file;
  playback.active = true;
  playback.tone = false;
  playback.path = path;
  playback.label = soundLabelFromPath(path);
  playback.dataRemaining = info.dataSize;
  playback.channels = info.channels;
  playback.outputBytes = 0;
  playback.outputOffset = 0;
  return true;
}

// Starts the embedded multi-waveform speaker test tune.
bool startTestTone() {
  return startGeneratedTune(TONE_TUNE_TEST, "Speaker test", true);
}

// Starts one of the short generated firmware status cues.
bool startSystemCue(uint8_t cue) {
  const char *label = systemCueLabel(cue);
  if (!label || label[0] == '\0') {
    return false;
  }
  return startGeneratedTune(cue, label, true);
}

// Adds a non-blocking status cue to the startup queue.
void queueSystemCue(uint8_t cue) {
  if (cue == SYSTEM_CUE_NONE) {
    return;
  }
  uint8_t nextTail = (systemCueTail + 1) % SYSTEM_CUE_QUEUE_SIZE;
  if (nextTail == systemCueHead) {
    return;
  }
  systemCueQueue[systemCueTail] = cue;
  systemCueTail = nextTail;
}

// Clears any queued status sounds.
void clearSystemCues() {
  systemCueHead = 0;
  systemCueTail = 0;
}

// Starts queued status sounds only when nothing more important is playing.
void serviceSystemCue() {
  if (systemCueHead == systemCueTail || playback.active || liveMic.active) {
    return;
  }
  uint8_t cue = systemCueQueue[systemCueHead];
  systemCueHead = (systemCueHead + 1) % SYSTEM_CUE_QUEUE_SIZE;
  startSystemCue(cue);
}

// Keeps the I2S output filled for live mic, tone, or WAV playback.
void serviceAudio() {
  if (liveMic.active) {
    serviceLiveMicAudio();
    return;
  }

  if (!playback.active || !i2sReady) {
    return;
  }

  for (uint8_t pass = 0; pass < 2; pass++) {
    if (playback.outputOffset < playback.outputBytes) {
      int available = i2s.availableForWrite();
      if (available <= 0) {
        return;
      }
      size_t remaining = playback.outputBytes - playback.outputOffset;
      size_t toWrite = min(remaining, (size_t)available);
      toWrite -= toWrite % 4;
      if (toWrite == 0) {
        return;
      }
      size_t written = i2s.write(((uint8_t *)playback.output) + playback.outputOffset, toWrite);
      playback.outputOffset += written;
      if (written == 0) {
        return;
      }
      continue;
    }

    playback.outputBytes = 0;
    playback.outputOffset = 0;

    if (playback.tone) {
      if (playback.toneFramesRemaining == 0) {
        if (!loadNextToneStep()) {
          stopPlayback(false);
          return;
        }
      }

      size_t frames = min((size_t)AUDIO_FRAMES_PER_CHUNK, (size_t)playback.toneFramesRemaining);
      for (size_t frame = 0; frame < frames; frame++) {
        uint32_t stepFrame = playback.toneStepFrames - playback.toneFramesRemaining + frame;
        int16_t sample = testTuneSample(playback.tonePhase, playback.toneWaveform, playback.toneLevel, stepFrame, playback.toneStepFrames);
        playback.output[frame * 2] = sample;
        playback.output[frame * 2 + 1] = sample;
        playback.tonePhase += playback.tonePhaseStep;
      }
      playback.toneFramesRemaining -= frames;
      playback.outputBytes = frames * 2 * sizeof(int16_t);
      continue;
    }

    if (playback.dataRemaining == 0) {
      if (config.loopFile) {
        String path = playback.path;
        startPlayback(path);
      } else {
        String path = playback.path;
        stopPlayback(false);
        if (repeatActive) {
          repeatSoundPath = path;
          repeatNextAt = millis() + repeatIntervalMs;
        }
      }
      return;
    }

    size_t bytesPerFrame = playback.channels * sizeof(int16_t);
    size_t frames = min((size_t)AUDIO_FRAMES_PER_CHUNK, (size_t)(playback.dataRemaining / bytesPerFrame));
    if (frames == 0) {
      playback.dataRemaining = 0;
      continue;
    }

    size_t toRead = frames * bytesPerFrame;
    int bytesRead = playback.file.read(playback.input, toRead);
    if (bytesRead <= 0) {
      playback.dataRemaining = 0;
      continue;
    }

    frames = bytesRead / bytesPerFrame;
    playback.dataRemaining -= frames * bytesPerFrame;
    for (size_t frame = 0; frame < frames; frame++) {
      int16_t left;
      int16_t right;
      if (playback.channels == 1) {
        left = (int16_t)readLe16(&playback.input[frame * 2]);
        right = left;
      } else {
        left = (int16_t)readLe16(&playback.input[frame * 4]);
        right = (int16_t)readLe16(&playback.input[frame * 4 + 2]);
      }
      playback.output[frame * 2] = scaleSample(left);
      playback.output[frame * 2 + 1] = scaleSample(right);
    }
    playback.outputBytes = frames * 2 * sizeof(int16_t);
  }
}

// Restarts the selected sound when repeat mode is due.
void serviceRepeat() {
  if (!repeatActive || playback.active || liveMic.active || repeatNextAt == 0) {
    return;
  }
  if ((int32_t)(millis() - repeatNextAt) >= 0) {
    if (startPlayback(repeatSoundPath)) {
      repeatNextAt = 0;
    } else {
      clearRepeat();
    }
  }
}

// Parses enough RIFF/WAV metadata to validate playback support.
bool readWavInfo(File &file, WavInfo &info) {
  uint8_t header[12];
  file.seek(0);
  if (!readExact(file, header, sizeof(header))) {
    return false;
  }
  if (memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0) {
    return false;
  }

  bool sawFmt = false;
  bool sawData = false;
  while (file.available() >= 8) {
    uint8_t chunk[8];
    if (!readExact(file, chunk, sizeof(chunk))) {
      return false;
    }
    uint32_t chunkSize = readLe32(chunk + 4);
    uint32_t chunkStart = file.position();
    uint32_t nextChunk = chunkStart + chunkSize + (chunkSize & 1);

    if (memcmp(chunk, "fmt ", 4) == 0) {
      if (chunkSize < 16) {
        return false;
      }
      uint8_t fmt[16];
      if (!readExact(file, fmt, sizeof(fmt))) {
        return false;
      }
      uint16_t audioFormat = readLe16(fmt);
      info.channels = readLe16(fmt + 2);
      info.sampleRate = readLe32(fmt + 4);
      info.bitsPerSample = readLe16(fmt + 14);
      if (audioFormat != 1 || info.bitsPerSample != 16 || (info.channels != 1 && info.channels != 2)) {
        return false;
      }
      sawFmt = true;
    } else if (memcmp(chunk, "data", 4) == 0) {
      info.dataOffset = chunkStart;
      info.dataSize = chunkSize;
      sawData = true;
    }

    if (!file.seek(nextChunk)) {
      return false;
    }
    if (sawFmt && sawData) {
      return info.sampleRate > 0 && info.dataSize > 0;
    }
  }
  return false;
}

// Reads an exact number of bytes from a file.
bool readExact(File &file, uint8_t *buffer, size_t length) {
  return file.read(buffer, length) == (int)length;
}

// Reads a little-endian 16-bit value.
uint16_t readLe16(const uint8_t *buffer) {
  return (uint16_t)buffer[0] | ((uint16_t)buffer[1] << 8);
}

// Reads a little-endian 32-bit value.
uint32_t readLe32(const uint8_t *buffer) {
  return (uint32_t)buffer[0] |
         ((uint32_t)buffer[1] << 8) |
         ((uint32_t)buffer[2] << 16) |
         ((uint32_t)buffer[3] << 24);
}

// Applies the configured volume to one signed PCM sample.
int16_t scaleSample(int16_t sample) {
  return (int16_t)(((int32_t)sample * config.volume) / 100);
}
