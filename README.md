# KJV Cues 7"

KJV Cues for the Waveshare ESP32-S3-Touch-LCD-7 (800×480, landscape). It listens to a conversation and shows King James verses as they come up. When a verse is found, its whole chapter opens with the verse highlighted, so you can read around it and page through the book.

The verse matching, Soniox, Claude, Wi-Fi, phone setup and OTA code come from [kjv-cues-esp32](../kjv-cues-esp32/firmware/). The UI is new.

```
┌ KJV Cues ● AMOLED 1.8 · Listening  ▮▮▮▯        9:41  ⚙ ┐
│ VERSES FOUND     │ Philippians 4             ↺  ‹  ›    │
│ ┌──────────────┐ │ Found Philippians 4:6-7 · Worry      │
│ │Phil 4:6-7    │ │ 5 Let your moderation be known…   A- │
│ │Topic · Worry │ │▌6 Be careful for nothing; but in… A+ │
│ └──────────────┘ │▌7 And the peace of God, which…    ▲  │
│ John 3:16 …      │ 8 Finally, brethren, whatsoever…  ▼  │
├──────────────────┴──────────────────────────────────────┤
│ …and honestly I've been so stressed lately   [■ Stop]   │
└─────────────────────────────────────────────────────────┘
```

- **Left:** every verse found, newest first. Tap a card to open it.
- **Right:** the chapter. ↺ returns to the found verse, ‹ › change chapter, A-/A+ set the text size (saved), and ▲ ▼ page.
- A new verse opens on its own unless you've touched the reader in the last 45 s, so reading isn't interrupted.
- **Bottom:** the live transcript, and Listen/Stop.

## Commentary

The reader has two tabs. **Scripture** shows the KJV chapter. **Commentary** shows David Guzik's verse-by-verse commentary on it. The Commentary tab opens on the section about the found verse (or the verse you were reading), with its heading highlighted. Points are indented by level, and the phrase each point discusses is in gold. Chapter, text-size and page buttons work in both tabs. Going back to Scripture scrolls to the verses whose commentary you were reading.

The commentary is read from `guzik.bin` on the microSD card, at the root or in `/kjv`. To make it from the MyBible SQLite module:

```bash
python tools/make_commentary.py SI-GUZIK.commentaries.SQLite3 data/guzik.bin   # 17 MB
```

To copy it to the card, either use a card reader or send it over Wi-Fi. For Wi-Fi, open **Settings → Phone setup** on the 7", then:

```bash
curl -T data/guzik.bin -H "X-Pin: <PIN on screen>" http://<address on screen>/commentary
```

The Wi-Fi upload takes about 4 minutes.

What this edition doesn't cover:

- Proverbs, Jeremiah, Lamentations and Ezekiel.
- Psalms beyond 1-31, 43, 47, 53, 67, 73, 86 and 119.

The Commentary tab says so when a chapter has nothing. Some chapter titles in the source are missing words. That is how the export came, and theWord's `.cmt.twm` version of it has the same gaps.

## Microphone

The board has no microphone of its own. Settings → **Wired mic** chooses between two (the board restarts to switch):

- **Remote mic board** (off, the default). A KJV Cues AMOLED board (1.8" or 2.06") does the listening and speech-to-text, and sends the transcript and found segments to this display. On the AMOLED, open **Settings → Send to 7" display**. It pairs with the first display it hears. Listen/Stop on the 7" controls the AMOLED.
- **Wired mic** (on): an INMP441 wired to this board. Soniox runs here, so it needs a Soniox key (Phone setup).

| INMP441 | 7" board |
|---|---|
| VDD | 3V3 |
| GND | GND |
| L/R | GND (left channel) |
| SCK | GPIO43 (H3 header TXD) |
| WS | GPIO44 (H3 header RXD) |
| SD | GPIO6 (Sensor AD header) |

GPIO43/44 reach the H3 header only with **SW1 on UART2**, which disconnects the UART USB-C port (CH343). The native **USB** port still works for flashing and logs then (it shows up as an Espressif USB JTAG/serial device), and updates come over Wi-Fi. With the wired mic chosen, the debug console isn't started, because it uses those pins. The mic's pins and gain are in `idf.py menuconfig` → *KJV Cues*.

### How the boards find each other

Both boards try ESP-NOW and UDP port 47011 together. ESP-NOW works only when both radios are on the same Wi-Fi channel, and a mesh network often puts the two boards on different access points and channels. UDP crosses that. Discovery runs over broadcast, subnet broadcast, multicast 239.255.47.11, the last known IP (saved), and finally a slow sweep of the /24. The link protocol lives in `main/link_proto.h` and `main/link_transport.h`. **Both files must stay identical in the two repos.**

## Build and flash

```bash
. ~/esp/esp-idf/export.sh
cp main/secrets.h.example main/secrets.h   # optional default Wi-Fi and keys
idf.py build
idf.py -p /dev/ttyACM0 flash               # SW1 on UART1
idf.py -p /dev/ttyACM0 bible-flash         # the KJV text (data/kjv.bin) into the "bible" partition; once
```

If esptool can't connect, hold **BOOT**, tap **RESET**, release BOOT, and retry. With no saved Wi-Fi, the board shows a QR code for setting it up from a phone. Settings → **Phone setup** changes Wi-Fi and keys later.

Keys:

- **Soniox** is needed only with the wired mic. With a remote mic board, the AMOLED does the speech-to-text.
- **Anthropic** is optional, and gives meaning-based picks from Claude.

A microSD card is optional. It holds the commentary and enables **Save transcripts** (one file a day under `/kjv`).

## Updates over Wi-Fi

Settings → **Firmware** checks the latest GitHub release of this repo
(`manifest-7.json`) and installs it. To publish one, push a version tag; the
release workflow builds the firmware and attaches it with the manifest:

```bash
git tag v0.2.0 && git push origin v0.2.0
```

The version shown on the device comes from `git describe`, so build from a
clean tagged checkout for a release. An update only replaces the app; the
Bible partition and the microSD card are untouched.

## Debug console

With the remote-mic build, UART0 (the USB-serial port) accepts these commands:

- `shot`: sends a PNG screenshot.
- `tap x y`: injects a touch.
- `say text`: feeds text in as if it had been heard.

`tools/screenshot.py` drives it:

```bash
python tools/screenshot.py out.png --say "Turn to John chapter three verse sixteen" --tap 749 83 --wait 3
```

Opening the port resets the board. The script waits for it to boot, so each run starts fresh: put `--say` and `--tap` in the same run.

## Hardware notes

- The CH422G expander controls touch reset (EXIO1), backlight (EXIO2), LCD reset (EXIO3), SD CS (EXIO4) and the USB/CAN select (EXIO5).
- The GT911 touch controller is on I2C (GPIO8/9) at 0x5D.
- The RGB panel runs at 16 MHz, with two PSRAM frame buffers and a bounce buffer.
- `CONFIG_LCD_RGB_ISR_IRAM_SAFE` must stay **off**. With PSRAM frame buffers, it crashes the board on the first NVS write.
