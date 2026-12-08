# Ki-board Off the Hook

[中文](README.zh-CN.md)

A desktop aquarium for the Ki-board that shows your Kiro Crew sessions as fish. Hardware: a Tuya T5AI-Core
board (BK7258) with the Ki-board expansion board (320x240 ST7789 LCD, 6 keys, EC11 rotary encoder,
7 WS2812 LEDs, microphone). The product name is "Off the Hook" (摸鱼); the repository, files and some
protocol fields still use the working name "aquarium".

- **Firmware 0.4.6** (TuyaOpen application): a tank of 7 fish (six Kiro Crew session fish and one free fish)
  steered by boids rules. The fish get hungry, chase food, scatter when you clap and swim back later;
  blowing at the microphone makes bubbles (with a synthesised "glug" sound); a phone held close to the
  screen drops fish food (BLE signal strength); the 7 LEDs follow day and night, hunger, fright and the
  session colours; a configuration menu on the keys; day/night cycle; a Kiro ghost easter egg. All
  graphics come from a theme pack: the firmware has the "Classic" pack built in, the repository also carries the
  "Jelly Pop" pack, and the board has two slots (A, B)
  for packs written by the Companion.
- **Companion 0.4.5** (Windows desktop app, Tauri 2 + Rust): reads the state of your local Kiro Crew sessions
  (read only: it sends no message, approves nothing and changes no setting) and sends it to the board over
  USB serial; shows the log; Wi-Fi page (scan, join, saved networks); theme page (write a `.aqtheme` file
  into slot A or B, switch between the built-in pack and the slots, delete). A macOS build compiles but has
  not been run on a Mac.

The firmware and the Companion are designed as one pair: use the firmware and the Companion of the same
release. The user guide is written in Chinese; an English copy is in [docs/user-guide.en.md](docs/user-guide.en.md).

## Documentation

| Document | Content |
|---|---|
| [User guide](docs/user-guide.en.md) ([中文](docs/user-guide.md)) | flashing, screen, keys, menu, sound and phone interaction, Kiro Crew link, themes, serial commands |
| [Crew link protocol](docs/crew-link-protocol.md) | the line protocol between the Companion and the board (Chinese) |
| [Companion](companion/README.md) | build, tests, settings, security notes (Chinese) |
| [Themes](themes/README.md) | the two style packs (Classic, Jelly Pop) and how to write a `.aqtheme` file to the board with the Companion |

## Quick start

1. Build the firmware (Linux, needs a [TuyaOpen](https://github.com/tuya/TuyaOpen) checkout; the SDK is
   only read, never modified):

   ```bash
   TUYAOPEN_ROOT=<path to TuyaOpen> scripts/build_firmware.sh
   # result: build/release/firmware/ki_board_aquarium_QIO_<version>.bin (and SHA256SUMS)
   ```

2. Flash the QIO image with Tuya's official tool [tyutool](https://tuyaopen.ai/tyutool) (or the TuyaOpen
   flashing method, see the [TuyaOpen environment setup](https://tuyaopen.ai/docs/quick-start/enviroment-setup)),
   with the board power switch on. This repository ships no flashing script. Write the application image only:
   **never overwrite anything from `0x7C9000` on** (device authorization, RF calibration and key-value data),
   do not erase the whole chip, and do not set a custom address range that reaches `0x4EA000` (the theme slots)
   or beyond. Details: [scripts/README.md](scripts/README.md).

3. Build and start the Companion (see `companion/README.md`), pick the board's serial port, and start a Kiro Crew session.

`scripts/build_firmware.sh` prints its usage (Chinese) with `-h`, `-help`, `--help` or `-?`.

## Layout

```
firmware/aquarium/   TuyaOpen application (C) for the T5AI-Core + Ki-board
firmware/tests/      host tests of the simulation, rendering, detectors and protocol code (run.sh, no board)
companion/           desktop app (Tauri 2 + Rust, plain HTML/JS front end)
scripts/             build_firmware.sh (Linux)
third_party/fonts/   font licence texts that must travel with the sources
assets/kiro/, tools/gen_kiro/, tools/gen_font12.py   the Kiro ghost source and the generators of two generated C files
themes/             style packs as .aqtheme files: "Classic" (built into the firmware) and "Jelly Pop"
docs/                user guide (Chinese and English), Crew link protocol
```

## Offline tests (no board)

```bash
firmware/tests/run.sh
cd companion/src-tauri && cargo test
```

## License

Apache-2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE). The Kiro name and the Kiro ghost artwork are not covered by that license; see the trademark statement in [NOTICE](NOTICE). The pixel fonts are under the SIL Open Font License 1.1
(texts in `third_party/fonts/`).
