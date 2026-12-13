mibcarplay on-car tests  (MIB1 High, MMX)
=========================================
SD card (FAT32, slot 1) layout:
    /mibcarplay/...        this folder
    /mod/command.sh        launcher for M.I.B.'s "Run individual script"
    (plus the normal M.I.B. files if you use M.I.B. from the same card)
Install M.I.B. first WITHOUT mod/command.sh on the card; add command.sh (into
M.I.B.'s existing mod/ folder - merge, do not replace the folder) afterwards.

Before: car parked, ignition on (battery charger or engine running is best),
media player video stopped. If the CarPlay dongle is available, plug it into
the car USB port first (step s70 then records 90 s - connect the iPhone).

Start the tests - EITHER:
  A) GEM (no shell needed): =>m.i.b.<= -> mibcarplay -> "Run mibcarplay tests"
     (or advanced_settings -> run_individual_script). Output scrolls in GEM.
     Needs esd/Launcher-MHIG-sda0.esd from this package on the card: the unit's
     GEM 3.0 cannot read M.I.B.'s original menu past the "vim" screen.
  B) Shell on the MMX:   ksh /fs/sda0/mibcarplay/run_tests.sh
     Shell on the RCC:   on -f mmx ksh /net/mmx/fs/sda0/mibcarplay/run_tests.sh

It takes 10-25 minutes (hard limit 25); a progress bar updates every 10 s. About halfway (step s60) the screen shows colour bars for
~15 s (display test). If the screen stays black afterwards, press MENU or RADIO.

Afterwards bring back the folder mibcarplay/results_N (N = 1, 2, ...).

Nothing on the unit is modified. Every step has a timeout; a stuck step is
killed and the next one runs.

Optional app.img backup (separate, ~5-10 min, read-only): GEM =>m.i.b.<= ->
mibcarplay -> "Backup app.img to SD". Result: mibcarplay/appimg/app.img; it
is complete only if appimg/app.img.txt says "result OK (verified)".

Run 3 (video + audio + RCC):
  - Before starting: plug a USB stick into the car's USB socket (identifies the
    port the CarPlay dongle will use) and have the radio playing at normal volume.
  - Colour bars (~15 s), then test video (~1 min): do NOT touch the screen while
    they show; the HMI comes back by itself afterwards.
  - Then beeps: count them. 1 beep = ann1, 2 = ann2, 3 = mpl1, 4 = mpl2.
    Note which counts you heard (e.g. "heard 1 and 3, not 2 and 4").

Run 4 (video path + touch):
  - Colour bars now stay ~25 s: touch them a few times - middle of the screen,
    then the right half and bottom-right corner (not the top-left corner).
  - Then ~1 min test video: do not touch. The HMI comes back by itself.

Run 19 - see RUN20.txt (print it): every test starts with OK on the steering
  wheel; beeps 1-4 announce it. Rehearsed on QNX under QEMU first.

Run 10b (rehearsed on QNX under QEMU first: make car-rehearsal) - ~14 min
  SAFETY: hook active for ONE start only; any restart = stock car. Nothing
  is written to the unit; io-media graphs and FIFOs live in RAM.
  Car parked, engine running (or charger), radio on, normal volume.
  1. GEM -> mibcarplay -> "Hook: install" -> "=== INSTALLED" -> restart.
  2. GEM -> mibcarplay -> "Hook: test". Stay in GEM until the first beep.
     Cue beeps announce each test - the GEM screen is not needed:
     1 beep  DEMO A (90 s): draw circles 15 s, MENU, hold > 2 s, MENU,
             hold > 2 s, NEXT-track once, PREVIOUS-track once, wait.
     2 beeps DEMO B (40 s): only circles 20 s, then MENU. Smoother than A?
     3 beeps STEREO S1 then S2 (15 s each): LEFT beeps, RIGHT beeps, chord.
             For each: heard? left/right right? radio quiet ("AUX" shows -
             expected)? clean?
     4 beeps CALL: a tune (the caller) plays; speak 10 s (count to 20); your
             voice is played back. Clear? loud enough? tune in it?
     5 beeps LAST: leave GEM, scroll the radio station list 25 s, press the
             steering PHONE button once and VOICE once (VOICE again to
             cancel), wait 1 minute.
  3. Restart. GEM -> "Hook: uninstall" -> "=== UNINSTALLED" -> restart.
  Bring back: mibcarplay/results_N and your notes per beep number.

Run 9 (CarPlay demo, screen switching fixed; music test) - ~25 min
  SAFETY as before: the hook is active for ONE start only; if anything goes
  wrong, restart (hold power ~10 s); "Hook: uninstall" makes it original.
  GEM RULES: only ONE mibcarplay script per start; after a red Java error in
  GEM, restart before pressing anything else in GEM.
  Have the FM radio playing at normal volume.

  1. GEM -> mibcarplay -> "Hook: install" -> "=== INSTALLED" -> restart.
  2. GEM -> mibcarplay -> "Hook: test" (~11 min). STAY IN THE GREEN MENU and
     follow the ">>> DO NOW" lines:
     a) TEST 1: 1 beep - heard? radio quiet?
     b) TEST 2: 2 beeps, ten times in a row - how many pairs did you hear?
     c) TEST 3: 30 s melody - turn the volume knob while it plays: does the
        melody volume change? After it: does the radio come back by itself?
     c2) TESTS 4-6: beeps on the stereo music output - write down which you
        hear and whether the radio went quiet
     d) BUTTON TEST: the green menu names one steering-wheel button at a time
        (right group: > < arrows, up arrow, OK, OK wheel up/down, next,
        previous). Press ONLY that button, ONCE, short. Nothing to write down.
     e) the CarPlay demo (2 min, no sound): touch (red square), MENU = car
        screen, HOLD the steering-wheel > arrow 2 s = CarPlay again; twice.
     f) then 1 minute of normal car screen
  3. Restart (hold power ~10 s). Then GEM -> "Hook: uninstall" (must end with
     "=== UNINSTALLED") and restart once more.
  Bring back: mibcarplay/results_N (incl. monitor.txt, cores/) and mibcarplay/hook.

Run 8 (CarPlay demo on our own screen, no MirrorLink) - ~25 min
  The hook (mibcarplay/hook/mibcp.jar) runs inside the HMI. It changes one HMI
  start file (lsd.sh; the original is kept and restored by "Hook: uninstall").
  SAFETY: the hook is active for ONE start only. The start right after
  "Hook: install" uses it; every later start (also after a crash, freeze or
  watchdog reset) is the stock HMI again automatically. So if anything goes
  wrong: just restart (hold power ~10 s) - no GEM, no SD card needed.
  Never active during a firmware update. MirrorLink is not used any more.
  GEM RULES: run only ONE mibcarplay script per start (GEM can show a
  script's output only once per start). If GEM ever shows a red Java error,
  restart the unit before pressing anything else in GEM.
  Every hook script writes what it did to mibcarplay/hook/actions.log.

  1. GEM -> mibcarplay -> "Hook: install". It must end with "=== INSTALLED".
     If it says INSTALL FAILED: stop here, bring the card back.
  2. Restart: hold the power button ~10 s. Wait until the HMI is fully up.
  3. GEM -> mibcarplay -> "Hook: test" (~11 min). STAY IN THE GREEN MENU and
     follow the ">>> DO NOW" lines:
     a) sound tests 1..9: each plays its own number of beeps; write down the
        NUMBERS you hear
     b) the CarPlay demo takes over the screen (2.5 min), follow its text:
        touch (a red square follows the finger), beep every 5 s?, MENU = car
        screen, HOLD a steering-wheel key 2 s = CarPlay again (twice). Photos.
     c) key test picture (45 s): steering-wheel keys once each, slowly, LEFT
        side then RIGHT, not VOICE/PHONE; write down the order
     d) then 1 minute of normal car screen: does it stay OK?
  4. Restart (hold power ~10 s). Then GEM -> "Hook: uninstall" (must end with
     "=== UNINSTALLED") and restart once more. The unit is exactly original.
  "Hook: status" (read-only) can be run any time, as the only script of a start.
  Bring back: mibcarplay/results_N (incl. monitor.txt) and mibcarplay/hook.

Run 6 (HMI hook, second try) - ~25 min
  The hook (mibcarplay/hook/mibcp.jar) runs inside the HMI. It changes one HMI
  start file (lsd.sh; the original is kept and restored by "Hook: uninstall").
  SAFETY: the hook is active for ONE start only. The start right after
  "Hook: install" uses it; every later start (also after a crash, freeze or
  watchdog reset) is the stock HMI again automatically. So if anything goes
  wrong: just restart (hold power ~10 s) - no GEM, no SD card needed.
  Never active during a firmware update.
  GEM RULES: run only ONE mibcarplay script per start (GEM can show a
  script's output only once per start - run 5 error). If GEM ever shows a
  red Java error, restart the unit before pressing anything else in GEM.
  Every hook script writes what it did to mibcarplay/hook/actions.log.

  0. Restart the unit, then GEM -> mibcarplay -> "Hook: uninstall" (cleans up
     run 5; must end with "=== UNINSTALLED"). Restart again.
  1. GEM -> mibcarplay -> "Hook: install". It must end with "=== INSTALLED".
     If it says INSTALL FAILED: stop here, bring the card back.
  2. Restart: hold the power button ~10 s. Wait until the HMI is fully up.
     Is the MirrorLink icon there now (without ticking it in GEM)? Write it down.
     If not: GEM -> HMI -> tick MirrorLink (tick again if it does not stay).
  3. GEM -> mibcarplay -> "Hook: test" (~11 min). STAY IN THE GREEN MENU and
     follow the ">>> DO NOW" lines:
     a) buttons (30 s): steering-wheel and screen keys one by one, note order
     b) sound tests 1..8: each plays its own number of beeps; write down the
        NUMBERS you hear
     c) microphone A, B (count to 10 at TALK NOW), C (press the steering-wheel
        VOICE button, count to 10, then BACK)
     d) a test picture covers the screen for 1 minute: follow its text
        (touch, does the menu behind react?, photo)
     e) MirrorLink -> "iPhone (CarPlay)" -> "Apple CarPlay": follow the text
        in the picture. If MirrorLink cannot be opened: wait 4 minutes.
  4. Restart (hold power ~10 s). Then GEM -> "Hook: uninstall" (must end with
     "=== UNINSTALLED") and restart once more. The unit is exactly original.
  "Hook: status" (read-only) can be run any time, as the only script of a start.
  Bring back: mibcarplay/results_N and mibcarplay/hook (actions.log).
