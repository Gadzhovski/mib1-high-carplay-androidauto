# MIB1 HIGH CarPlay / Android Auto

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/logo-dark.svg">
  <img src="docs/logo-light.svg" alt="MIB CarPlay / Android Auto logo" width="104" align="right">
</picture>

**Wireless Apple CarPlay on Volkswagen / Škoda MIB1 High head units**
(VW Discover Pro, Škoda Columbus), with a **Carlinkit CPC200-CCPA** dongle in
the car's USB port. Android Auto is built too, but not yet tested with a phone.

**🌐 Website and download: [gadzhovski.github.io/mib1-high-carplay-androidauto](https://gadzhovski.github.io/mib1-high-carplay-androidauto/)**

<p align="center">
  <img src="docs/images/carplay.jpg" alt="Wireless CarPlay on the 8-inch screen of a VW Golf 7 with MIB1 High" width="720">
  <br><sub>A Golf 7 (MIB1 High, software S1054) running CarPlay from the SD card.</sub>
</p>

CarPlay runs on the unit itself, like one of the car's own functions:

- the picture is decoded by the unit's own video hardware, full screen;
- the sound goes through the car: the volume knob, the radio coming back
  after a song, navigation voice over the radio;
- the touch screen, the knob, the steering-wheel buttons and the voice
  button (Siri) work;
- song titles and callers show in the instrument cluster;
- the rear camera always comes first;
- a **CarPlay tile** in the car's MENU opens it at any time.

Everything runs from the SD card. **Card out = the car is completely stock.**

> **Status - version 0.3.** Driven daily in a VW Golf 7 (MIB1 High, software
> S1054). Other software versions are checked by fingerprint before anything
> is installed. See [Compatibility](#compatibility).

---

## Contents

- [What you need](#what-you-need)
- [Install in 5 minutes](#install-in-5-minutes)
- [Everyday use](#everyday-use)
- [Compatibility](#compatibility)
- [Is it safe? How do I undo it?](#is-it-safe-how-do-i-undo-it)
- [Something is wrong / my unit is not supported](#something-is-wrong--my-unit-is-not-supported)
- [FAQ](#faq)

## What you need

| | |
|---|---|
| **Head unit** | MIB1 High: the 8" Discover Pro (VW) / Columbus (Škoda) with SD slots. Software version: see [Compatibility](#compatibility). |
| **Dongle** | **Carlinkit CPC200-CCPA** wireless CarPlay / Android Auto dongle ([maker's website](https://www.carlinkit.com)). The model name is printed on the dongle. Leave its own firmware as it is: do not update it. |
| **Phone** | iPhone with wireless CarPlay. Android Auto: wireless Android Auto, Android 11 or newer (untested). |
| **SD card** | Any SD card from 1 GB, formatted **FAT32**. |
| **A unit prepared once** | see below. |

<p align="center">
  <img src="docs/images/dongle_cpc200_ccpa.jpg" alt="The Carlinkit CPC200-CCPA dongle: a small black box with a USB plug on a short cable" width="260">
  <br><sub>The Carlinkit <b>CPC200-CCPA</b>: check for "Model: CPC200-CCPA" on its top.</sub>
</p>

### First, prepare the unit once with M.I.B.

This project does **not** modify your unit's firmware, and for safety it never
will. But it needs a unit that has been **opened** once so the engineering
menu can run tools from an SD card. The established, maintained tool for that
one-time step is **[M.I.B. — More Incredible Bash](https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash)**
(free, open source). Follow its guide once to install it on your unit; it
turns on the engineering menu and the SD-card menu link.

After that, you never need M.I.B. again for CarPlay: our card below does
everything. If your unit already has M.I.B. (or a similar toolbox), skip
straight to the steps below.

## Install in 5 minutes

Step by step with every detail: **[docs/INSTALL.md](docs/INSTALL.md)**.

1. **Download** `MIB1_HIGH_CarPlay_AndroidAuto-v0.3.0.zip` from the
   [Releases](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/releases/latest) page. Do *not* use GitHub's green "Code" button:
   that is the source code, not the SD card.
2. **Unzip** it onto an **empty** SD card. Keep the folders exactly as they are.
3. In the car, with the engine running: card in slot **SD1**, dongle in the USB port.
4. Hold **MENU** for about 10 seconds. The green menu opens. **Wait about 5
   seconds before you touch anything**, then open
   **mib1_high_carplay_androidauto**. (If it jumps back to the first page,
   that is the green menu itself: see the note below.)
5. **Compatibility check**: it only reads and changes nothing. COMPATIBLE or
   PROBABLY COMPATIBLE = go on.
6. **phone_install → Install**, then restart the unit: hold the power knob
   for about 10 seconds.
7. Unlock your phone. CarPlay appears about half a minute after the car's
   screen, and from now on at every start.

`START_HERE.txt` on the card says the same.

> **The green menu jumps back to its first page after a few seconds?**
> That is the car's green menu, not this project, and it happens every time
> you open it: it first shows its pages, keeps loading all menu files in the
> background for about 4–5 seconds, and then always goes back to its first
> page. If you were already in our menu, you land on the first page again.
> Simply open **mib1_high_carplay_androidauto** once more; after that it
> stays. To avoid it, wait about 5 seconds after the green menu opens.

### In pictures

| | |
|:---:|:---:|
| ![The car's green menu with the mib1_high_carplay_androidauto entry](docs/images/green_menu_1_car.png) | ![Our menu: Status, Compatibility check and the sub-pages](docs/images/green_menu_2_launcher.png) |
| **1.** Green menu (hold MENU ~10 s), wait ~5 s, open **mib1_high_carplay_androidauto** | **2.** Press **Compatibility check**, then open **phone_install** |
| ![Compatibility check result: COMPATIBLE](docs/images/green_menu_3_check.png) | ![The phone_install page with Install selected](docs/images/green_menu_4_install.png) |
| **3.** The check ends with **COMPATIBLE** (or PROBABLY COMPATIBLE) | **4.** In **phone_install**, press **Install** |
| ![Install finished: DONE - restart the unit](docs/images/green_menu_5_installed.png) | ![The phone_install page with Remove selected](docs/images/green_menu_6_remove.png) |
| **5.** Wait for **DONE**, then restart (hold the power knob ~10 s) | **To uninstall:** phone_install → **Remove** |
| ![Remove finished: DONE - the unit is exactly as before](docs/images/green_menu_7_removed.png) | |
| **Removed:** wait for **DONE**, then restart. The car is stock. | |

<sub>The menu pictures are drawn from the exact menu file and the exact text
the entries print (checked by the release check). The car's own first page
can list other entries, in another order, depending on the unit.</sub>

## Everyday use

Nothing to do: leave the card and the dongle in. In short:

- **MENU → CarPlay tile**, the **MEDIA** button or the **PHONE** button shows
  the phone screen. The car's own buttons bring back the car's screens.
- **Voice button (hold)** starts Siri / the assistant.
- **Radio**: choosing a car source pauses the phone; traffic announcements
  pause it and it plays on afterwards.
- **Phone out of range**: when you come back, it reconnects by itself within
  about half a minute.
- **Settings** are in the green menu → **phone_settings**: phones,
  start screen, MENU tile, buttons, voice volume, pictures per second.

Everything else, including what to do if something looks wrong:
**[docs/USING.md](docs/USING.md)**. The same sheet is on the card as
`mibcarplay/RIDE.txt`.

## Compatibility

Install changes one start file of the unit's screen software, and **only if it
recognises that file by its fingerprint**. Anything else is refused, and
nothing is changed. The Compatibility check in the menu tells you which case
your unit is.

| Software (train) | Screen software | Status |
|---|---|---|
| MHIG_EU_VW_S1054 (MU 0290) | H15.17.601 | ✅ **driven in a car**. Check says COMPATIBLE. |
| MHIG_EU_VW_K1540 (MU 0388) | H15.17.1519 | 🟡 **checked, not yet driven**: every file the tool uses compared; Install and Remove proven on its files. Check says PROBABLY COMPATIBLE. |
| Other VW / Škoda MIB1 High | | ❔ **not known yet**. The check says so and Install refuses. [Help us add it](#something-is-wrong--my-unit-is-not-supported). |
| MIB1 Standard, Composition / Discover Media, MIB2, MIB3 | | ❌ **not supported** (different hardware). |

Your version: the Compatibility check shows it (train and screen software).

## Is it safe? How do I undo it?

- **One file.** The only change on the unit is one start file of the screen
  software. Install makes the changed file *on the unit, from the unit's own
  file*, checks the result's fingerprint, and keeps the original. **No
  Volkswagen file is included in this project.**
- **It undoes itself.** If the screen software does not come up twice in a
  row, the next starts are stock until you install again. (Unlocking the car,
  when the screen wakes up and goes off again, does not count.)
- **Card out = stock.** Without the card, nothing of this project runs.
- **Remove** (green menu → phone_install → Remove) puts the original file
  back, and can even rebuild it if the saved copy is lost.
- **Pause** turns it off but leaves it installed.
- **Logs** and settings are written to the SD card only. Nothing else is
  written to the unit.
- **No passwords.** The project never reads or changes the unit's passwords.

Holding the power knob for about 10 seconds always restarts the unit. Keep the
engine running or a charger connected while installing.

**Use at your own risk.** This is a hobby project, not a Volkswagen product.

## Something is wrong / my unit is not supported

1. Green menu → **mib1_high_carplay_androidauto → phone_diagnostics →
   Collect diagnostics**. It only reads, and writes a folder onto the card.
2. Take the card to a computer. In `MIB1_HIGH_CarPlay_AndroidAuto/` you find
   `check_report.txt` and the `diagnostics/` folder.
3. Open an [issue](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/issues/new/choose) ("Problem report" or "New head
   unit") and attach them.

## FAQ

**Does this replace the car's own MirrorLink / App-Connect?**
No. The car's MirrorLink tile in the MENU becomes the CarPlay tile while the
card is in. Without the card it is MirrorLink again.

**Do I need a computer in the car, a Raspberry Pi, or a special cable?**
No. Only the SD card and the Carlinkit dongle.

**Why do I need M.I.B. first?**
A stock unit won't run anything from an SD card. M.I.B. opens it once (and
adds the menu link). We keep that risky, firmware-specific step with the
maintained tool made for it, instead of copying it, so our side stays safe
and simple. After the unit is opened, only our card is needed.

**Does our card need M.I.B. to stay on the card?**
No. Once the unit is prepared, you use only our card. The M.I.B. card is not
needed for CarPlay.

**Can I use another dongle model?**
Not yet. Only the CPC200-CCPA (USB id 1314:1520 / 1314:1521) is supported.

**Is Android Auto working?**
It is built in and tested on the computer, but nobody has tried it with a
real Android phone in a car yet. Reports are very welcome.

**Will it survive a software update of the head unit?**
An update replaces the changed start file, so CarPlay stops. Your unit
is then stock. Run the Compatibility check again: if the new version is
known, install again.

**The picture looks blocky for a moment or freezes.**
phone_settings → Pictures per second → **20 (recommended)**. See
[docs/USING.md](docs/USING.md#picture).

**What is the `mibcarplay` folder on the card?**
The CarPlay engine: the programs that run in the car. The
`MIB1_HIGH_CarPlay_AndroidAuto` folder is the menu you use. Keep both.

## License

[GNU General Public License v3.0](LICENSE)

## Not affiliated

CarPlay is a trademark of Apple Inc. Android Auto is a trademark of Google
LLC. Volkswagen, Discover Pro, Škoda, Columbus and MIB are trademarks of
Volkswagen AG and Škoda Auto. Carlinkit is a trademark of its owner. This
project is not affiliated with or endorsed by any of them.
