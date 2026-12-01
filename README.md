<img src="data/audio-player-icon.svg" alt="Pico Player icon" width="96" height="96">

# Pico Player Pico W Firmware

Pico Player turns a Raspberry Pi Pico W into a small WiFi audio player with its own browser interface. This project was originally created as a remote dog caller, but the firmware is general-purpose: upload compatible WAV files, play them from a phone or computer, use repeat or loop playback, and optionally stream microphone audio over HTTPS. Audio is stored in LittleFS and played through a MAX98357 I2S Class-D amplifier.

The firmware is written for the Earle Philhower Arduino-Pico core (`rp2040:rp2040`) because it uses that core's Pico W WiFi, LittleFS, I2S, mDNS, HTTPS/WebServerSecure, and `rp2040` helper APIs.

## Features

- First boot opens a setup access point named `PicoPlayer-Setup` at `http://192.168.4.1`.
- Setup mode scans nearby WiFi networks and also accepts a manual SSID for hidden networks.
- Normal mode joins the saved WiFi network and serves the control page over HTTP on port 80.
- The default hostname is `pico-player`, so `http://pico-player.local/` works on clients with mDNS support.
- The main page shows one play button for each valid uploaded WAV file.
- Repeat mode can replay the chosen WAV every 10, 20, or 30 seconds until stopped.
- Loop mode can immediately restart a WAV file when it reaches the end.
- Settings include volume presets, live volume slider, speaker test, sound upload/delete, storage usage, WiFi settings, static IP settings, hostname, saved-WiFi removal, and factory reset.
- Optional local HTTPS and secure WebSocket microphone streaming can be enabled for push-to-talk use.
- A per-device local root CA and HTTPS certificate are generated on the Pico and stored in LittleFS.
- A built-in SVG icon and web app manifest are compiled into the firmware. Optional icon/manifest files in LittleFS can override them.

## Hardware

- Raspberry Pi Pico W.
- MAX98357A/MAX98357B I2S mono Class-D amplifier breakout.
- Moving-coil speaker connected to the amplifier speaker outputs.
- USB power for the Pico W, or a shared-ground external supply if the amplifier is powered from 5V.

## References

- [Raspberry Pi Pico W datasheet](https://pip.raspberrypi.com/documents/RP-008312-DS-pico-w-datasheet.pdf)
- [RP2040 datasheet](https://pip.raspberrypi.com/documents/RP-008371-DS-rp2040-datasheet.pdf)
- [Raspberry Pi Pico documentation](https://www.raspberrypi.com/documentation/microcontrollers/raspberry-pi-pico.html)
- [Infineon CYW43439 WiFi/Bluetooth product page](https://www.infineon.com/part/CYW43439)
- [Analog Devices MAX98357A/MAX98357B datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/max98357a-max98357b.pdf)
- [Adafruit MAX98357 I2S Class-D Mono Amp guide](https://learn.adafruit.com/adafruit-max98357-i2s-class-d-mono-amp)

Speaker note: connect the speaker only to the MAX98357 speaker outputs. Do not connect headphones, line inputs, or another amplifier to those outputs. Use a speaker impedance supported by your amplifier breakout; the Adafruit guide calls out moving-coil speakers of 4 ohm or higher.

## Wiring

### Default firmware pins

| Pico W | MAX98357 |
| --- | --- |
| GP20 | BCLK / BCK |
| GP21 | LRC / LRCLK / WS |
| GP22 | DIN |
| GND | GND |
| 3V3 or external 5V | VIN |

The firmware constructs the I2S object as `I2S i2s(OUTPUT, 20, 22)`, with LRCLK on the next GPIO after BCLK. If you change the pins, update `I2S_BCLK_PIN`, `I2S_LRCLK_PIN`, and `I2S_DOUT_PIN` in `PicoPlayerCommon.h`.

## Build Environment

### Required

- [Arduino CLI](https://arduino.github.io/arduino-cli/) or Arduino IDE.
- [Earle Philhower Arduino-Pico core](https://github.com/earlephilhower/arduino-pico).
- [ArduinoJson](https://github.com/bblanchon/ArduinoJson).

### Optional

only if you want to preload the `data/` folder into LittleFS from Arduino IDE

- [arduino-littlefs-upload for Arduino IDE 2.x](https://github.com/earlephilhower/arduino-littlefs-upload)
- [arduino-pico-littlefs-plugin for Arduino IDE 1.x](https://github.com/earlephilhower/arduino-pico-littlefs-plugin)

The official [ArduinoCore-mbed](https://github.com/arduino/ArduinoCore-mbed) repository is useful background for RP2040 Arduino support, but this sketch targets `rp2040:rp2040`, not `arduino:mbed_rp2040`.

## Build Commands

Clone into a folder named `pico_player` so Arduino can find the matching `pico_player.ino` sketch.

```sh
git clone https://github.com/ashleycox/pico-player.git pico_player
cd pico_player
```

Install the Pico board package and ArduinoJson:

```sh
arduino-cli config add board_manager.additional_urls https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json
arduino-cli core update-index
arduino-cli core install rp2040:rp2040
arduino-cli lib install ArduinoJson
```

Compile with the Pico W board and a 1 MB LittleFS partition:

```sh
arduino-cli compile \
  -b rp2040:rp2040:rpipicow:flash=2097152_1048576,wificountry=uk \
  .
```

Upload by adding the Pico W serial port:

```sh
arduino-cli compile -u \
  -p /dev/cu.usbmodemXXXX \
  -b rp2040:rp2040:rpipicow:flash=2097152_1048576,wificountry=uk \
  .
```

Adjust `wificountry=uk` for your regulatory region. Keep a filesystem partition selected; LittleFS stores settings, uploaded sounds, optional icons, and generated HTTPS certificate material. With the command above, the sketch currently uses about 639 KB of the roughly 1 MB application partition.

For the first upload, you may need to hold `BOOTSEL` while plugging in the Pico W, then select the UF2 board or serial port. Later uploads normally use the serial port auto-reset flow provided by Arduino-Pico.

## LittleFS And Sound Files

The browser UI manages sound files directly, so uploading the `data/` folder is optional. Open Settings, check free storage, upload one or more `.wav` files, and delete files you no longer need.

Supported playback files:

- WAV container.
- PCM audio format.
- 16-bit samples.
- Mono or stereo (speaker output is mono only).
- Root-level `.wav` filename using letters, numbers, dash (-), underscore (_), and dot (.).

Uploaded filenames are sanitized before writing to LittleFS. Unsupported files are rejected after upload validation. Playback retunes the I2S engine to the WAV sample rate and duplicates mono files to both output channels.

The `data/` folder contains optional app icons and `manifest.webmanifest`. You can also add compatible WAV files to preload them into LittleFS.

## Generated Firmware Sounds

The firmware also generates short system sounds without reading WAV files. They live in `PicoPlayerAudio.cpp` as note tables and are synthesized at `DEFAULT_SAMPLE_RATE` (`16000` Hz). The generated previews in this repository were rendered from the same note, waveform, envelope, and volume rules:

| Sound | Firmware label | Preview WAV | Purpose |
| --- | --- | --- | --- |
| Boot/startup cue | `Boot sound` | [generated-sounds/boot_sound.wav](generated-sounds/boot_sound.wav) | Confirms the firmware booted and the audio path started. |
| Setup cue | `Setup sound` | [generated-sounds/setup_sound.wav](generated-sounds/setup_sound.wav) | Plays after boot when the setup access point is waiting. |
| Network error cue | `Network error sound` | [generated-sounds/network_error_sound.wav](generated-sounds/network_error_sound.wav) | Plays when saved WiFi connection fails; the setup cue follows it. |
| Speaker test | `Speaker test` | [generated-sounds/speaker_test.wav](generated-sounds/speaker_test.wav) | User-triggered tune that exercises all generated waveform shapes. |

### Sound generation details

- Notes are stored as frequency in Hz, duration in milliseconds, waveform, and level.
- A 32-bit phase accumulator generates samples at 16 kHz.
- Waveforms are triangle, square, saw, pulse, and chime.
- The chime waveform blends a triangle fundamental, octave, and fifth.
- Every note has a short linear attack and release envelope to avoid hard clicks.
- The synthesized mono sample is copied to left and right I2S channels.
- `scaleSample()` applies the current configured volume. The preview WAV files are rendered at the default 80% volume.

### Compositions

- Boot/startup: C5 chime, E5 triangle, G5 chime, C6 triangle.
- Setup: G5 triangle, short rest, G5 triangle, B5 chime.
- Network error: G4 square, E4 triangle, C4 pulse, short rest, C5 chime.
- Speaker test: C5 triangle, E5 square, G5 saw, C6 chime, B5 pulse, A5 triangle, G5 chime, E5 square, G5 triangle, A5 saw, C6 chime, D6 pulse, E6 triangle, C6 chime, rest, G5 pulse, C6 chime.

## First Boot And Daily Use

On first boot, join the `PicoPlayer-Setup` WiFi network and open:

```text
http://192.168.4.1
```

Save WiFi settings. The Pico W reboots, joins the chosen network, and serves the normal control page. Open the assigned IP address or:

```text
http://pico-player.local/
```

Use the main screen to play uploaded WAV files. Choose a repeat interval if needed, then tap a sound. Tap `Stop` to stop WAV playback, repeat mode, generated tones, or microphone streaming.

Settings actions:

- `Quiet`, `Normal`, and `Loud` set volume to 35%, 70%, and 100%.
- The volume slider updates playback immediately and saves after a short debounce.
- `Test speaker` plays the generated speaker-test tune.
- `Loop file` makes a selected WAV restart immediately at the end.
- `Forget WiFi` clears only WiFi details and reboots to setup mode; sound files stay on the device.
- `Factory reset` deletes saved settings and uploaded WAV files, then reboots to setup mode. Optional icon files remain.

## Microphone Streaming

Live microphone streaming is optional and intended for trusted local networks. It is disabled by default.

When enabled, the Pico W starts:

- HTTPS page server on port 443.
- Secure microphone WebSocket server on port 4443.

iPhone and iPad browsers require a trusted secure context for microphone access. The firmware generates a local P-256 root certificate and a local HTTPS server certificate using the RP2040 random source exposed by Arduino-Pico. The root key stays on that Pico W in LittleFS. The HTTPS certificate includes the configured hostname, `<hostname>.local`, `pico-player.local` when needed, the current device IP, and `192.168.4.1`.

### Enable microphone mode

1. Open Settings in the Pico Player page.
2. Turn on `Enable microphone over HTTPS`.
3. Choose whether `Hold to talk` is enabled.
4. Save settings. The Pico W reboots.
5. Install `Pico Player Local Certificate` from the settings page.
6. On iOS or iPadOS, install the downloaded profile in Settings.
7. Go to `Settings > General > About > Certificate Trust Settings` and enable full trust for `Pico Player Local Root CA`.
8. Open `https://pico-player.local/`, `https://<hostname>.local/`, or `https://<device-ip>/`.

The browser captures mono microphone audio, resamples it to 16 kHz PCM, and streams it over the secure WebSocket. The firmware plays one microphone client at a time and stops the stream after an idle timeout.

Certificate timing: the local root is generated for about 10 years. The HTTPS leaf certificate is generated from the firmware build date, valid from one day before the build date to about 820 days after it to stay within Apple TLS limits. If a browser reports that the certificate expired, rebuild and reflash the firmware, then reinstall the generated local certificate profile.

## Runtime Behavior

Startup order:

1. Mount LittleFS.
2. Load saved JSON settings from `/config.json`, if present.
3. Start I2S audio at 16 kHz.
4. Queue the boot/startup cue.
5. Configure HTTP and HTTPS routes.
6. Start setup AP if storage or WiFi settings are missing, or if saved WiFi fails.
7. Otherwise join WiFi, start mDNS, and optionally start HTTPS microphone services.

The main loop services audio before and after network work to reduce underruns. Generated system cues only start when no WAV or live microphone stream is active.

Important routes:

- `GET /` - main page.
- `GET /status` - runtime status JSON.
- `GET /files` - LittleFS sound library JSON.
- `POST /play` - play a WAV and optionally set repeat.
- `POST /stop` - stop playback, repeat, generated cues, and microphone streaming.
- `POST /test` - play the generated speaker-test tune.
- `POST /volume` - apply and schedule-save volume.
- `POST /settings` - save audio and microphone settings.
- `POST /wifi` - save network settings and reboot.
- `POST /upload` - chunked WAV upload.
- `POST /delete-file` - delete one sound file.
- `GET /pico-player-root.mobileconfig` - iOS local root profile.
- `GET /pico-player-root-ca.pem` - PEM root certificate for non-iOS clients.
- `GET /mic-worklet.js` - browser microphone AudioWorklet.
- `wss://<host>:4443/mic-stream` - microphone PCM WebSocket.

## Source Layout

- `pico_player.ino` owns Arduino startup, shared hardware/server objects, and the service loop.
- `PicoPlayerCommon.h` contains shared constants, types, globals, and module declarations.
- `PicoPlayerNetwork.cpp` manages settings, WiFi setup, mDNS startup, secure-service startup, volume persistence, and deferred reboot.
- `PicoPlayerWebHandlers.cpp` registers HTTP routes and handles control, settings, WiFi, certificate, and reset actions.
- `PicoPlayerPage.cpp` builds the single-page browser UI, including JavaScript for uploads, status polling, repeat, volume, WiFi scanning, and microphone capture.
- `PicoPlayerFiles.cpp` manages LittleFS sound listing, upload validation, file deletion, static icon serving, and filename sanitation.
- `PicoPlayerAudio.cpp` handles I2S initialization, WAV parsing/playback, repeat scheduling, generated sounds, and volume scaling.
- `PicoPlayerMic.cpp` handles the secure microphone WebSocket and PCM ring buffer.
- `PicoPlayerTls.cpp` and `PicoPlayerTls.h` generate, store, and serve local TLS certificate material.
- `data/` contains optional LittleFS preload files.
- `generated-sounds/` contains WAV previews of the generated firmware sounds.

## Troubleshooting

- If the page says audio storage is unavailable, rebuild with a LittleFS filesystem partition such as `flash=2097152_1048576`.
- If no play buttons appear, upload at least one valid 16-bit PCM WAV from Settings.
- If a WAV uploads but is marked unsupported, convert it to PCM 16-bit mono or stereo WAV.
- If upload fails near the end, check the free LittleFS space shown in Settings.
- If the Pico W does not upload, close Serial Monitor and try BOOTSEL upload mode.
- If `pico-player.local` does not resolve, use the IP address shown by the setup page/router. mDNS availability depends on the client network.
- If microphone mode says to open HTTPS, install and trust the local certificate, then open the `https://` URL.
- If HTTPS breaks after a DHCP IP change, reboot after the device receives its new IP so the firmware can regenerate the leaf certificate for that address.

## License

Pico Player is licensed under the GNU General Public License, version 3 (`GPL-3.0-only`). See [LICENSE](LICENSE) for the full terms.

## Support

If you found Pico Player useful and you’d like to support my work, you can [make a donation](https://www.paypal.com/donate/?hosted_button_id=WMLX4PLED9PRE). There’s no pressure or hard sell. Pico Player is and always will be free. I also welcome code contributions.
