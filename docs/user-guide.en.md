# Ki-board Off the Hook 0.4.10 user guide (English)

For firmware `ki_board_aquarium_QIO_0.4.10.bin` and Companion 0.4.7. This is the English copy of [user-guide.md](user-guide.md) (Chinese, the main version; if the two differ, the Chinese one is right). The default thresholds are only a starting point: tune them once per board in the menu (section 6). What changed in each version is in section 17, "Version history".

Off the Hook (摸鱼) is a desktop aquarium on the Ki-board (Tuya T5AI-Core, 320x240 LCD, 6 keys K1-K6, EC11 rotary encoder, 7 WS2812 LEDs, microphone). Seven fish swim by boids rules. Six of them stand for Kiro Crew sessions. The repository and file names still use the working name "aquarium".

## 1. Flashing

1. Connect the board by USB and switch the board power switch on.
2. Flash the QIO image with Tuya's official tool [tyutool](https://tuyaopen.ai/tyutool) (or the TuyaOpen flashing method), writing the application partition only. Build the image with `scripts/build_firmware.sh` or use a release file from the maintainers, and check `SHA256SUMS` if there is one. This repository ships no flashing script; see `scripts/README.md`.
3. Unplug and re-plug USB. Open a serial terminal on UART0 (115200 8N1) and send `HELP`. The board prints `#BOOT` at start (reset reason, free heap).

The firmware keeps its save data and Wi-Fi memory only in the KV area (0x7ED000-0x7FD000). Theme slots start at 0x4EA000, after the application image; flashing a QIO image does not overwrite them. **Never overwrite anything from 0x7C9000 on** (device authorization, RF calibration and key-value data).

## 2. Screen

- **Boot screen**: for 2 seconds the LCD shows the product name and version, then the tank.
- **Day and night looks**: both come from the active theme pack (the built-in "Classic" pack, or a pack in slot A or B). Fish positions and behaviour are identical; only the pictures change. Switch with K3, or automatically by time (section 8). The change fades in about 1 second.
- **Decorations**: a theme can carry 0-6 animated decorations (plants, planets, floating objects). After a blow or clap they play faster for about 1.5 seconds. The menu item "Decoration animation" turns them off (they stop on frame 0).
- **Clock**: top right, left of the sun or moon; shows `--:--` until the time is known. It can be turned off in the menu.
- **Icons**, top left, dim until an event lights them for about 1.5 seconds: microphone (clap or blow heard), phone (phone feeding), floppy disk (save written), music note (whistle feeding).
- **Ripples** spread from the place where a clap scared the fish; a beam and ripple mark the feeding position while you turn the encoder. Short white text at the bottom is a hint (Chinese or English).

**K6 info pages**: K6 cycles page 1, page 2, hidden. Page 1 shows system (version, frame rate, free memory), sound (microphone level, noise floor, clap/blow/whistle counts), phone (signal strength and threshold, feed count) and fish (count, average hunger). Page 2 shows the clock: time, source (network, manual, none), last network sync, Wi-Fi state (no SSID) and day/night mode.

## 3. Fish behaviour

- Swimming: three boids rules (separation, alignment, cohesion) plus turning at the borders. Bigger fish swim slower.
- Hunger rises from 0 to 100% in 20 minutes. Fish above 30% chase the nearest food; very hungry fish look pale and slow. Fish never starve.
- Eating: a fish that touches food with hunger above 15% eats it; hunger drops by 50% and the body flashes. Uneaten food sinks and disappears after 8 seconds.
- Fright: all fish dart outwards and recover over about 8 seconds.
- Call (K1): fish swim to the middle and double in size for 5 seconds, then disperse.

## 4. Keys

| Action | Effect |
|---|---|
| Turn EC11 | Move the feeding position along the top (yellow triangle, hides after 3 s). In the menu: select items, change values. With Kiro Crew sessions shown: flip through the sessions (section 15) |
| Short press EC11 (acts on release) | Drop food at the feeding position. In the menu: edit, confirm. With a pending alert: acknowledge it |
| Long press EC11 (about 0.7 s) | Open the configuration menu. In the menu: leave |
| K1 | Call the fish |
| K2 | Drop food (same as a short press) |
| K3 | Switch day/night. With automatic day/night it is a temporary manual override until the next sunrise or sunset time |
| K4 | Sound interaction on/off (off: no reaction to claps, blows, whistles) |
| K5 | Phone feeding on/off (off stops BLE scanning) |
| K6 | Info page 1, page 2, hidden. In the menu: leave |
| K1 + K6 for 2 s | Kiro ghost easter egg |

K1-K5 do nothing while the menu is open.

## 5. Configuration menu

Long-press the encoder for about 0.7 seconds. Turn to select, press to edit (the row turns yellow and shows `<` `>`), turn to change, press to confirm. K6 or a long press leaves, also while editing. Every change takes effect at once and is saved after about 2 seconds.

The menu has two levels. The first level holds the common items: sound interaction, phone feeding, LED brightness, Kiro Crew interaction, Kiro speed (slow/medium/fast), the Crew connection page, then the group entries and "Back to tank". Each group ends with "Back".

| Group | Items |
|---|---|
| Sound | clap sensitivity (1-10), blow sensitivity (1-10), sound effects on/off and volume 1-5, whistle feeding, whistle sensitivity (1-10) |
| Phone feeding | signal threshold (-100 to -20 dBm), hold time, allowed gap, cooldown |
| Display and light | theme (built-in, slot A, slot B), LEDs, decoration animation, show clock, clock format |
| Time and network | day/night mode (auto/manual), current day/night, sunrise time, sunset time, time zone, set time manually, network time sync, saved Wi-Fi |
| Easter eggs | random appearance (off/low/medium/high), whistle code, K1+K6, on the hour, all fish fed |
| System | language (中文/English), restore defaults |

At the bottom of the menu a live microphone bar shows the level (log scale), the noise floor (blue line), three lamps for clap, blow and whistle, and the phone signal strength. When you select a sensitivity item, a red line shows the threshold: blow while adjusting so the bar crosses the line when you blow and not when you talk. A second row shows the status of the whistle code.

## 6. Sound interaction and thresholds

The firmware reads the microphone ADC directly (16 kHz, 20 ms frames) and keeps only a few numbers per frame (level, high-frequency ratio, low-frequency share, narrow-band whistle analysis). It records nothing, stores no audio and uploads nothing.

- **Clap or knock**: a sudden level jump above the noise floor times a factor and above a minimum, broadband, not a pure tone. 500 ms cooldown. The fish scatter.
- **Blow**: sustained level dominated by low frequencies for the configured time. The noise floor is frozen while you blow. Bubbles rise and a current pushes fish and bubbles aside. A synthesised "glug" sound plays (section 14).
- **Whistle**: a pure tone between 800 and 4000 Hz held for at least 200 ms. Each whistle drops food from the top; the horizontal position follows the pitch (low left, high right). Two feeds are at least 5 seconds apart.

Sensitivity levels 1-10 map to raw thresholds. Defaults: clap level 5 (minimum level 800, factor 5), blow level 6 (minimum level 250), whistle level 5 (minimum level 200, purity 55%).

To tune: enter the menu, select a sensitivity item, press to edit, and blow, clap or whistle at the microphone. If it does not react, raise the level; if talking triggers it, lower it. For numbers, send `MICLOG 1` on the serial port (one line every 200 ms). `STAT` shows the counters. Every board needs its own tuning, because the position of the microphone and the case change the readings.

## 7. Phone feeding and privacy

The board scans BLE passively and looks only at the signal strength (RSSI) of each advertisement. When reports at or above the threshold keep arriving for the hold time (with gaps no longer than the allowed gap), food drops from the top. Defaults: threshold -55 dBm, hold 500 ms, gap 1000 ms, cooldown 10 s.

The callback reads only the RSSI. It does not read, show, store or print any device address or name and cannot tell phones apart. It means "a strong Bluetooth signal is near", not "this person is here". Earphone cases and watches that advertise often can trigger it too. BLE scanning pauses during network time sync.

To set the threshold, watch the live strongest signal on the "signal threshold" row and put the threshold 5-8 dBm below the value of your phone held close.

## 8. Clock and automatic day/night

The board has no real-time clock, so the time is lost at power-off. Sources:

- **Network time**: set up Wi-Fi on the Companion's Wi-Fi page (scan, choose a network, enter the password; 2.4 GHz only; a network is saved only after it gets an IP). About 8 seconds after boot and then every 6 hours the board scans, joins a saved network (strongest first), asks an NTP server for the time and **disconnects at once**. It does not connect to any cloud. Up to 8 networks are kept. `TIME SYNC` syncs now.
  **Saved passwords**: the SSID and password are stored in a reversible encoding in the KV area whose key is in the public source, so treat it as plain text: anyone who can read the flash can get it. Do not use an important network, and run `WIFIFORGET` when you are done.
- **Manual**: menu "Set time manually", or `TIME YYYY-MM-DD HH:MM` (local time). A successful network sync overrides it.

With "Day/night mode" set to automatic and a valid time, the tank switches at the sunrise time (default 07:00) and sunset time (default 19:00). K3 is a temporary manual override until the next switch. Without a valid time the automatic mode falls back to manual.

## 9. Easter egg: the Kiro ghost

The Kiro ghost drifts in from a side edge, bobs and crosses the screen in 4-6 seconds; nearby fish follow it a little. Only one appears at a time. Triggers (each has a menu switch):

| Trigger | Default | Note |
|---|---|---|
| Random | on, medium | low: every 120-240 min; medium: 60-120 min; high: 60-90 min. At most one automatic appearance per hour, at least 60 s apart |
| Whistle code | on | Two whistles at least 15% apart in pitch (up or down) with the second starting within 3 s of the end of the first, or one whistle of at least 0.25 s that glides by at least 30%. Needs sound interaction (K4) on |
| K1 + K6 for 2 s | on | Not limited by the cooldown |
| On the hour | off | Once per hour while the clock is valid |
| All fish fed | on | Once when every fish is below 10% hunger |

The serial command `KIRO` triggers it. The source art is in `assets/kiro/` and `tools/gen_kiro/gen_kiro.py` generates the sprite data. With Kiro Crew interaction on and sessions present, the ghost shows session states instead (section 15).

## 10. LEDs

Seven WS2812 LEDs: a slow cyan-blue breath by day, neon purple at night, drifting to warm yellow when average hunger is above 50%. They flash white on a clap, warm yellow on feeding and cyan-white on a blow. Brightness is set in the menu (1-10, default 6). `LED 0` turns them off and cuts their power, `LED 1` turns them on. With Kiro Crew interaction on, they also signal sessions (section 15).

## 11. Save data

Saved: hunger, day/night, all switches, language, thresholds, clock and time zone, easter egg switches. Two KV slots are written alternately, each with a sequence number and CRC-32, and the newest valid one is read at boot, so a power loss during a write is safe. A save happens 2 seconds after a change, and every 5 minutes if something changed. The LCD pauses during a write. The sound effects switch and volume live in their own KV key. `SAVE` saves now, `RESETSAVE` deletes the save (defaults at the next boot). Saved Wi-Fi is a separate key; use `WIFIFORGET`. An unknown save format is ignored and the defaults are used.

## 12. Serial commands (UART0, 115200)

One command per line (CR, LF or CRLF), output lines start with `#`.

| Command | Effect |
|---|---|
| `HELP`, `VER`, `STAT` | command list, version, status (frame rate, heap, sound, BLE, Wi-Fi, clock, save, one `#FISH` line per fish) |
| `FEED [x]`, `SCARE`, `BLOW`, `CALL`, `KIRO` | simulate feeding, fright, a 3-second blow, a call, the ghost |
| `BUBBLE [1-5]`, `SFX [0\|1] [1-5]` | play the glug sound now; set sound effects on/off and volume |
| `TONE [hz] [ms] [1-5]` | a sine on the speaker (default 1000 Hz, 1000 ms, menu volume; 50-7000 Hz, 10-5000 ms), whatever the sound effects switch says; answers `#TONE,hz=,ms=,vol=,started=` |
| `SFXDIAG` | sound output diagnostics, two lines: `#SFXDIAG,register=,find=,open=,volume_set=,mic=,mic_frames=` (result of each step, 0 = ok, 1 = not run yet) and `#SFXDIAG,sfx=,sfx_vol=,sfx_busy=,sfx_played=,sfx_failed=,fail_step=,dev_open=,p39=,hw_vol=,blocks=,blocks_ok=,last_rt=,last_peak=`; `STAT` prints the second line as `#STAT,sfx=...` |
| `NIGHT`, `BAR`, `MIC`, `PHONE`, `LED`, `WHISTLE` | switches; without an argument they toggle |
| `LANG [zh\|en]` | language |
| `MICLOG [0\|1]` | print level numbers every 200 ms |
| `CLAPCFG`, `BLOWCFG`, `WHISCFG`, `RSSI`, `PHHOLD`, `PHGAP`, `PHCOOL`, `BLEDUTY` | raw thresholds |
| `TIME`, `TIME YYYY-MM-DD HH:MM`, `TIME SYNC` | show, set, sync the time |
| `WIFIJOIN <ssid hex> [<password hex>\|-]`, `WIFISCAN`, `WIFI`, `WIFIOFF`, `WIFILIST`, `WIFIDEL <n>`, `WIFIFORGET` | Wi-Fi for time sync (SSID and password are hex-encoded bytes) |
| `CREW [0\|1]`, `BLEDUAL ...` | Kiro Crew interaction switch; BLE dual-role test |
| `THEME [0\|1\|2]`, `THEMEDEL <1\|2>` | choose or delete a theme (0 built-in, 1 slot A, 2 slot B) |
| `DEFAULTS`, `SAVE`, `RESETSAVE` | restore default thresholds, save now, delete the save |

Lines longer than 383 bytes are dropped whole. Details of the Companion frames are in [crew-link-protocol.md](crew-link-protocol.md).

## 13. Going back to another firmware

Flashing replaces only the application partition. To go back to another image, flash its QIO image with tyutool (section 1).

The save data lives in the KV area, which other firmwares do not read. To clear it first, send `RESETSAVE` and `WIFIFORGET`.

## 14. Acceptance checks

| Item | Method | Pass |
|---|---|---|
| Boot screen | power on | title and version for 2 s, then the tank |
| Frame rate | K6 page 1, or `STAT` `fps`, `fps_min` | average at least 18, minimum at least 15 |
| Stability | run 20 minutes with claps, feeding, day/night switches | no garbled screen, no reboot |
| Clap | 10 claps in a quiet room | at least 9 scatter the fish; talking or typing triggers at most 1 in 10 |
| Blow | blow 1 second, 10 times | at least 8 times many bubbles and a current |
| Whistle | whistle 0.5 s or longer, 5 high and 5 low | at least 8 feeds, high to the right |
| Phone feeding | `PHONE 1`, phone against the screen for 1-2 s | food drops, not again within 10 s |
| Menu | long press, change language and blow sensitivity, leave | text changes, changes persist after a power cycle |
| Clock | join Wi-Fi and wait, or set manually | correct time at the top right |
| Save | feed or switch day/night, wait 3 s, power-cycle | settings persist (`#SAVE,loaded`) |

**Blow sound.** On a blow, the DAC, the 1 W amplifier and the speaker play a "glug" of 7-9 bubbles over about 2 seconds, synthesised sample by sample (no audio is stored). The clap, blow and whistle detectors are deaf while it plays and for 150 ms after, so the board does not trigger itself. It stays silent when sound interaction (K4) is off, when sound effects are off, and while the menu is open. Volume levels 1-5 give peaks of 5%, 10%, 18% (default), 30% and 50% of full scale; the amplifier shares the 5 V boost converter with the LEDs, so the top is kept modest. The switch (default on) and the volume (default 3) are in the second-level menu group Sound. Serial: `BUBBLE n` (n = 1-5) plays it now, `SFX 0` turns sound effects off, `SFX 1 3` turns them on at volume 3. Try the volume in menu, Sound, Sound effect volume, or with `BUBBLE 5`.

## 15. Kiro Crew interaction

The tank can show the state of your Kiro Crew agent sessions. The menu item "Kiro Crew interaction" (default off) switches it. When it is off, the module does not run.

**Connection**: connect USB to a PC that runs the Aquarium Companion from `companion/` (see [companion/README.md](../companion/README.md)). The board listens on no network port. The "Crew connection" menu row shows: off, waiting for the Companion, connected with N sessions, or disconnected. After 30 seconds without a frame from the Companion the tank returns to normal. The Companion only reads session states: it sends no message, approves nothing and changes no setting.

| Agent state | What the tank shows |
|---|---|
| idle | the ghost drifts slowly and dozes (zZ), soft light |
| running | the ghost swims back and forth with bubbles, fish are livelier |
| calling a tool | a small wrench over the ghost, fish gather round |
| waiting for you | the ghost sways in front with a "!" bubble; the LEDs flash that session's colour |
| error | stars spin over the ghost; the LEDs flash red (stops after an acknowledgement or 20 s) |
| done | the ghost spins in celebration and food drops |

The tank holds seven fixed fish: fish 0-5 are the six session slots (each with the slot colour of the theme), fish 6 is a free fish that never takes part. A monitored slot's fish shows its state by how it swims: busy ones swim fast near the bottom half, idle ones slowly in the top half; the fish the label refers to sinks to the bottom with a halo in the slot colour; a waiting fish has an amber dot over its head, an error fish a red one. The ghost shows the state with the highest priority (error, waiting, tool, running, done, idle). Its label shows the session title (up to two lines, 96 px wide) only while the ghost shows an active state; with several sessions in the same priority group the label rotates every 4 seconds with an index such as "1/3".

**Turning the encoder** flips through the sessions that are not idle (clockwise next); automatic rotation pauses for 10 seconds. **Acknowledge**: a short press of the encoder (or the whistle code) clears the one alert that is shown (waiting or error) and tells the Companion; others stay. Without an alert the press still feeds the fish. Nothing is approved or controlled from the tank.

**LEDs**: a waiting session flashes its slot colour (several waiting sessions alternate, 1 second each); an error flashes red 3 times per second and has priority. The slot colours come from the active theme, so changing the theme changes the colours.

Serial: `CREW [0|1]`; `STAT` has a `#STAT,crew=...` line. A line starting with `{"v":` is a Crew Link frame, not a command.

## 16. Themes

All pictures (day and night background, fish, session fish, icons, decorations) come from a theme pack (a `.aqtheme` file). The firmware has "Classic" built in, and the board has two slots (A and B) for packs you write. The repository carries one pack, `themes/classic/package/classic.aqtheme`. To write a pack, see [themes/README.md](../themes/README.md).

On the Companion's Theme page there are three cards: built-in, slot A and slot B, each with the name, author, the six slot colours, a preview and the state. **Use** switches to a card's theme (not for an empty or damaged slot). **Write to this slot** asks you to confirm and overwrites the slot; writing the slot in use first switches the board back to the built-in pack and uses the new one when done. **Delete** erases the slot header after a second confirmation (deleting the slot in use switches back to the built-in pack). Transfer starts at 115200, tries 921600 and 460800, and falls back to 115200 if the faster rates fail (about 2 minutes at the slow rate); the screen shows the progress and the tank pauses meanwhile. An interrupted write never touches the theme in use. The firmware and the Companion accept pack format version 3 only (up to 6 decorations per theme): a pack made for an older format cannot be written, a slot that already holds one shows "Old format", and the board falls back to the built-in theme; the pack has to be made again in format 3. Speed self-test: quit the Companion window, then run `aquarium-companion.exe --test-baud --slot A --yes` (or `--slot B`); it tries 921600, 460800 and 230400 and prints each result, and it erases the first sector of that slot, like Delete. In the menu, "Display and light", "Theme" selects built-in, slot A or slot B.

## 17. Version history

Use the firmware and the Companion of the same release. Newest first; only what you can notice. Companion changes are named as such.

- **Firmware 0.4.10 + Companion 0.4.7**: after a theme install the board no longer stays "offline". Before, a successful install at 921600 left the Companion's "board" indicator red until the USB cable was re-plugged. Now the Companion returns to 115200 and reconnects by itself, a port that cannot be opened shows the system's reason (for example another program holds it), and quitting the Companion always releases the port.
- **Firmware 0.4.9**: the glug sound plays (it was silent in 0.4.6-0.4.8). New serial commands `TONE` and `SFXDIAG`, see section 12.
- **Firmware 0.4.8 + Companion 0.4.6**: no more garbage on the screen at power-up; the screen stays dark until the boot screen is on it. Theme pack format 3 (up to 6 decorations): **packs made for an older format must be made again**, see section 16. Companion 0.4.6 reads format 3 only and shows "Old format" for such a slot; dependency fixes; the installer name is "摸鱼 Off the Hook Companion" (after an upgrade an old start-menu entry under the former name may remain; delete it by hand).
- **Firmware 0.4.7 + Companion 0.4.4 / 0.4.5**: firmware: fish in a theme are cut at the peduncle into body and tail, so the body no longer turns with the tail and the seam shows no background; the Kiro ghost no longer freezes after a theme is written and used. Companion 0.4.4: deleting a theme slot works again; an unreadable slot says "old format or damaged". Companion 0.4.5: theme install no longer stays at 115200 (921600 and 460800 are used when they work) and the `--test-baud` self-test is new, see section 16.
- **Firmware 0.4.6**: a "glug" sound on a blow; menu items "Sound effects" and "Sound effect volume".
- **Firmware 0.4.4 + Companion 0.4.3**: seven fixed fish (six session fish and one free fish) that show the session state by how they swim; decorations come from the theme (animated decorations, music icon) and the drawn weeds are gone; theme pack format 2: **format 1 packs no longer work**; the `FISH` command is gone; **older saves are discarded and the settings return to their defaults**.
- **Firmware 0.4.3 + Companion 0.4.2**: the Theme page became three cards (built-in, slot A, slot B); a write must name its slot; delete and `THEMEDEL` are new.
- **Firmware 0.4.2 + Companion 0.4.1**: the Companion's Wi-Fi page (scan, join, saved networks) and the serial commands `WIFISCAN` and `WIFIJOIN`; the old `WIFI <ssid> <password>` form is gone, `WIFI` only shows the state.
- **Firmware 0.4.1**: the LEDs show a waiting session in its slot colour, and an error flashes red.
- **Firmware 0.4.0 + Companion 0.4.0**: theme packs: the pictures can be replaced as a whole, the board has two theme slots, and the Companion's Theme page writes them.
- **Firmware 0.3.7 (with Companion 0.3.9)**: the product is renamed "Off the Hook"; "Kiro speed" (slow / medium / fast); the menu has two levels.
- **Firmware 0.3.5**: no session label on an idle ghost; labels rotate when several sessions are busy; the encoder flips through sessions; acknowledging clears one alert at a time. The save only reads the current format: **upgrading directly from 0.2.2 or older loses the settings and the saved Wi-Fi**, which must be set up again.
- **Firmware 0.3.4**: fixed lost bytes when several serial lines arrive at once (sending several Crew frames showed only one session).
- **Firmware 0.3.3**: session labels take up to two lines; titles up to 48 bytes.
- **Firmware 0.3.2**: "Back to tank" is the last menu item.
- **Firmware 0.3.1**: the waiting state sways, session names appear on the screen, a session page in the menu, the font covers all of GB2312.
- **Firmware 0.3.0**: Kiro Crew interaction and the first Companion, see section 15.
- **Firmware 0.2.2 to 0.2.6**: configuration menu (Chinese and English), whistle feeding, K6 info pages, boot screen, clock and automatic day/night, the Kiro ghost, several saved Wi-Fi networks (up to 8), the relaxed whistle code, a slimmer menu footer, swaying weeds and a smoother ghost hem.
