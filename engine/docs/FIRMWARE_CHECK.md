# Other firmware versions (tools/fw/fwcheck.py, 2026-12-09)

Goal: the tool on as many MIB1 High units as possible (VW Discover Pro
MHIG_*_VW_*, Skoda Columbus MHIG_*_SK_*), installed only where it is proven.

    tools/fw/fwcheck.py check NAME <update package folder>      # e.g. K1540
    tools/fw/fwcheck.py profile S1054 <unit backup>:<app.img>    # the reference

It extracts only what the tool depends on and compares with S1054 (the car it
was built and driven on): start file (lsd.sh / bundles.properties, our patch
applies), the Java API the hook calls (j9api), the 395 HMI classes the hook
reaches by name (shapes), the generated tile numbers, the tile picture in
every skin, the native libraries/symbols carplayd loads (boot-image libraries
read through their program headers - they have no section headers), the audio
channel names, and the launcher's menu through the firmware's own GEM parser.
Report: build/fwcheck/NAME/report.txt. Firmware never leaves this machine
(build/ is not in git; VW's files are not ours to publish).

## Results

| Firmware | MU | Result |
|---|---|---|
| MHIG_EU_VW_S1054 | 0290 | reference (driven) |
| MHIG_EU_VW_K1540 | 0388 | works after two changes: lsd.sh differs (patch applies; Install must know its fingerprint); the tile's datapool switch 23875 -> 24261 and event 3435 -> 3437 - **fixed**: Tile.java reads both by name from the car (ModelDataPoolIds.TESTMODE_MIRRORLINK, EventMap.EID_MENU_DESKTOP_FLOWLIST_LIST_ITEM_MIRROR_LINK_BUTTON_RELEASED), S1054 numbers only as fallback. All 395 classes, API, natives, skins, GEM: identical/OK |

Not yet available: the other 11 VW EU, 6 Skoda EU, RoW trains (mib-helper.com
lists 56 MHIG trains; mibsolution.one offline, forum links expired).

## Install by fingerprint (built 2026-12-09)

- `tools/mib/hook/known_firmwares.txt` (only SHA-1s; `make known` from the
  local fwcheck extractions): per firmware the original / patched lsd.sh and
  bundles.properties, lsd.jxe, and our earlier patched versions ("older").
  Status driven (in a car) or checked (fwcheck + emulator).
- `mibpatch` (QNX + PC): `id`, `make` (patch the unit's own file, result must
  have the expected fingerprint, else nothing is written), `unmake` (ours ->
  the original, checked), `list`, `firmware`. Install / Remove / Status and the
  launcher's Compatibility check use it; the card has no VW file any more.
- Tested: mibpatch on both firmwares (= make_hook_files.py byte for byte; S1054
  = the file the car runs today), the hook scripts' sandbox on S1054 and K1540,
  the launcher sandbox (K1540: check, Install, Remove), Install -> Status ->
  Remove on real QNX ksh with the QNX mibpatch.

## Still to do for other cars

1. Skoda: tile name (SmartLink?) and the brand's skins; Columbus screen size.
2. More firmware packages (owners / forums) through fwcheck.
3. A first-time installer for units without the green menu's SD link.
