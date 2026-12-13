# Installing, step by step

This page takes you from nothing to CarPlay on the car's screen. It takes
about 10 minutes, most of it waiting. You need no computer skills beyond
unzipping a file.

[1. Before you start](#1-before-you-start) ·
[2. Prepare the SD card](#2-prepare-the-sd-card) ·
[3. Pair the phone with the dongle](#3-pair-the-phone-with-the-dongle) ·
[4. In the car](#4-in-the-car) ·
[5. Updating to a new version](#5-updating-to-a-new-version) ·
[6. Removing it](#6-removing-it) ·
[If something goes wrong](#if-something-goes-wrong)

## 1. Before you start

Check these once:

- **Your head unit is a MIB1 High**: the 8-inch Discover Pro (VW) or
  Columbus (Škoda), with two SD slots behind a flap. Discover Media,
  Composition and all MIB2 / MIB3 units are *not* supported.
- **You have a Carlinkit CPC200-CCPA dongle.** Do not update its firmware:
  the version it came with is the one this project talks to.
- **Your unit has been opened once with M.I.B.** A stock unit won't run
  anything from an SD card, so this project can't appear on it yet. Install
  **[M.I.B. — More Incredible Bash](https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash)**
  once by following its own guide: it opens the unit and adds the SD-card
  menu link. That is the only step that touches the unit's firmware, and we
  leave it to the tool made for it. After that you never need M.I.B. again
  for CarPlay. If your unit already has M.I.B. (or a similar toolbox), you are
  set.

## 2. Prepare the SD card

1. Take an SD card of at least 1 GB. Format it as **FAT32**.
   - Windows: right-click the card → Format → File system FAT32.
   - Mac: Disk Utility → Erase → Format "MS-DOS (FAT)".
   - Cards over 32 GB: Windows does not offer FAT32. Use a smaller card, or
     a FAT32 formatting tool.
2. Download **`MIB1_HIGH_CarPlay_AndroidAuto-v0.3.0.zip`** from the
   [Releases page](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/releases/latest). Take the zip listed under "Assets",
   *not* "Source code".
3. Unzip it **onto the card**, so that the card's top level looks exactly like
   this:

   ```
   START_HERE.txt
   esd/
   MIB1_HIGH_CarPlay_AndroidAuto/
   mibcarplay/
   ```

   Not inside another folder: if you see `MIB1_HIGH_CarPlay_AndroidAuto-v0.3.0/`
   on the card, move its contents one level up.
4. Eject the card properly before you pull it out.

## 3. Pair the phone with the dongle

Do this once, like the dongle's own instructions say:

1. In the car's own Bluetooth settings, **delete your phone** (car: PHONE →
   settings → Bluetooth → paired devices). Otherwise the phone keeps
   connecting to the car instead of the dongle.
2. Plug the dongle into the car's USB port (the one for music / phone, in the
   centre console or armrest).
3. On the phone, pair with the dongle over Bluetooth (its name starts with
   "AutoKit"), and allow CarPlay (iPhone) or Android Auto (Android) when the
   phone asks.

## 4. In the car

Keep the **engine running** (or a battery charger connected) the whole time.

1. Put the card into slot **SD1**.
2. Hold **MENU** for about 10 seconds until the green menu opens.
3. **Wait about 5 seconds** before you touch anything, then open
   **mib1_high_carplay_androidauto**. The green menu keeps loading for a few
   seconds after it opens and then always jumps back to its first page; if
   that throws you out of our menu, just open it again. It is the car's green
   menu, not this project, and it happens only once each time you open it.

   ![The car's green menu with the mib1_high_carplay_androidauto entry](images/green_menu_1_car.png)

4. Press **Compatibility check**.

   ![Our menu: Status, Compatibility check and the sub-pages](images/green_menu_2_launcher.png)

   It takes about 10 seconds and changes nothing. The last lines say one of:

   | Result | Meaning | What to do |
   |---|---|---|
   | **COMPATIBLE** | your software was driven with this tool | go on |
   | **PROBABLY COMPATIBLE** | your software was checked, but nobody has driven it yet | you can go on. Please report how it went. |
   | **NOT SUPPORTED** | not a version this tool knows | stop. Nothing was changed. See [If something goes wrong](#if-something-goes-wrong). |

   ![Compatibility check result: COMPATIBLE](images/green_menu_3_check.png)

5. Go back, open **phone_install**, press **Install**. Wait for the line
   **DONE - restart the unit**. Do not press Back or pull the card while it
   runs.

   ![The phone_install page with Install selected](images/green_menu_4_install.png)
   ![Install finished: DONE - restart the unit](images/green_menu_5_installed.png)

6. **Restart the unit**: hold the power knob for about 10 seconds until the
   screen goes black and the logo comes back.
7. Unlock your phone. **CarPlay appears about half a minute after the car's
   screen.** From now on it starts with the car every time.

Done. Leave the card and the dongle in. How to use it: [USING.md](USING.md).

## 5. Updating to a new version

1. Download the new zip. Copy its contents onto your card and **replace** the
   files. Your settings and drive logs are kept.
2. In the car: green menu → mib1_high_carplay_androidauto → phone_install →
   **Install** (on an installed unit it says "updating the jar only"), then restart the unit.

## 6. Removing it

- **For a while:** take the card out. The car is stock.
- **Pause:** phone_install → **Pause**. The car starts stock until you press
  Install again.
- **Completely:** phone_install → **Remove**, wait for **DONE**, then
  restart. The unit's own original start file is back, exactly as before.

  ![The phone_install page with Remove selected](images/green_menu_6_remove.png)
  ![Remove finished: DONE - the unit is exactly as before](images/green_menu_7_removed.png)

## If something goes wrong

| What you see | What to do |
|---|---|
| **mib1_high_carplay_androidauto** is not in the green menu | Wait about 5 s on the first page and look again (scroll down). Check the card layout (step 2.3) and the slot (SD1). Still missing: your unit has not been opened with M.I.B. yet (see step 1). |
| The check says **NOT SUPPORTED** | Nothing was changed. Run phone_diagnostics → Collect diagnostics and open an issue ("New head unit"). |
| No CarPlay after the restart | Check the dongle is in and the phone is unlocked with Bluetooth and Wi-Fi on. Open the CarPlay tile in MENU. Run **Status** in the launcher: it shows what is installed and what happened at the last start. |
| The car's screen software restarts by itself | After two failed starts in a row the tool switches itself off (the car is stock). Run Collect diagnostics and open an issue. |
| USB error messages | Keep the card in. Without the card, nothing talks to the dongle and the car keeps complaining about it. |

For any problem: green menu → mib1_high_carplay_androidauto →
phone_diagnostics → **Collect diagnostics**. Then open an
[issue](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/issues/new/choose) and attach the `diagnostics/diag_N`
folder and `check_report.txt` from the card's `MIB1_HIGH_CarPlay_AndroidAuto/`
folder. They contain no passwords. They can contain your phone's name.
