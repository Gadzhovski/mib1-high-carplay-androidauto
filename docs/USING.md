# Everyday use

Once installed, there is nothing to do: keep the SD card and the dongle in.
The phone connects by itself about 30-60 seconds after you start the car.
(A short version of this page is on the card: `mibcarplay/RIDE.txt`.)

[Buttons](#buttons) · [Music and the radio](#music-and-the-radio) ·
[Phone out of range](#phone-out-of-range) · [Picture](#picture) ·
[Rear camera](#rear-camera) · [Voice and call volume](#voice-and-call-volume) ·
[Settings](#settings) · [The launcher menu](#the-launcher-menu) ·
[Problems](#problems)

## Buttons

While a phone is connected:

| Button | Does |
|---|---|
| **MENU → CarPlay tile** | shows the phone screen (with no phone connected: makes the dongle look for it at once) |
| **MEDIA** | shows the phone screen |
| **PHONE** | answers / ends a call, otherwise shows the phone screen |
| **Voice button** on the steering wheel (hold) | Siri / the assistant |
| **Track buttons** on the steering wheel | next / previous song, while the phone's music plays or its screen is shown |
| Any other car button (**RADIO**, **NAV**, **CAR**, ...) | the car's own screen, as usual |

Without a phone connected, all buttons work as in a stock car. While the
phone screen is shown, touches, the right knob and RADIO never reach the
car's screen hidden behind it.

## Music and the radio

- Choosing the radio or another car source **pauses the phone**.
- If the car only interrupts (for example a traffic announcement), the phone
  pauses and **plays on** afterwards.
- Navigation and Siri speak over the music; the music gets quieter meanwhile.

## Phone out of range

If you walk away with your phone while the engine runs and come back,
CarPlay **connects again by itself** within about half a minute. Pressing the
CarPlay tile in MENU makes the dongle look for the phone at once.

## Picture

**phone_settings → Pictures per second:**

| Setting | |
|---|---|
| **20 (recommended)** | the car's video decoder keeps up even with a moving map |
| 25 | in between |
| 30 | smoother when it keeps up, but with maps the picture can freeze for a moment or show an older screen while the sound goes on |

Every 10 seconds while the phone screen is shown, the phone sends one fresh
full picture, so a leftover spot from an earlier screen disappears within
10 seconds.

## Rear camera

The phone screen never covers the rear camera. If the phone screen was shown,
it comes back about half a second after the camera closes. Lowering the music
while parking is the car's own setting: CAR → Parking and manoeuvring.

## Voice and call volume

Siri and calls use the car's voice channel, which has **its own volume**:
turn the volume knob *while* Siri talks. Still too quiet: phone_settings →
**Voice assistant and call volume: louder**.

## Settings

All settings are in the green menu → mib1_high_carplay_androidauto →
**phone_settings**. They are saved on the card and used **from the next
start**.

| Setting | Choices |
|---|---|
| **Phones** | CarPlay + Android Auto (default) · CarPlay only · Android Auto only |
| **Start on** | the screen used last (default) · always the phone screen · the car's screen (open the phone with the tile / MEDIA) |
| **MENU tile** | phone picture + name (default) · the car's own MirrorLink look |
| **MENU tile name** | "CarPlay / Android Auto" · short ("CarPlay") · two lines |
| **Steering-wheel buttons** | to the phone (default) · the car's own |
| **Voice assistant and call volume** | normal · louder |
| **Picture delay** | as the delay test found · always as before |
| **Pictures per second** | 20 (recommended) · 25 · 30 |

## The launcher menu

Green menu (hold MENU ~10 s, wait ~5 s: it jumps back to its first page once
after opening) → **mib1_high_carplay_androidauto**:

| Page | Entries |
|---|---|
| first page | **Status** (what is installed, the settings, the last drive) · **Compatibility check** (read-only) |
| phone_install | **Install** · **Pause** (car starts stock, stays installed) · **Remove** (everything back as before) |
| phone_settings | see [Settings](#settings) |
| phone_diagnostics | **Collect diagnostics** (logs onto the card for a problem report) · **Picture delay test** (~3 min, read-only) · Status |
| phone_advanced | for testing and development: one-start test mode, test plans, unit tests, software backup |

Every entry shows a report and ends with a **DONE** line. Do not press Back or
pull the card while an entry runs.

## Problems

| What you see | Why / what to do |
|---|---|
| **USB error** messages from the car | The card is out (nothing talks to the dongle, so it keeps restarting). Keep the card in. |
| CarPlay did not start this time | Unlock the phone, check Bluetooth and Wi-Fi are on, press the CarPlay tile in MENU. Run **Status**: it shows the last start. |
| CarPlay stopped starting at all | After two starts in a row where the car's screen software did not come up, the tool switches itself off to be safe (no USB errors either). Run **Install** again, and send a diagnostics report so we can find the cause. |
| Picture freezes or shows an older screen for a moment | Pictures per second → 20. |
| Siri / calls too quiet | Turn the volume knob while Siri speaks; else "louder" in phone_settings. |
| After a head unit software update nothing works | The update put the car's original start file back: the car is stock. Run the Compatibility check, then Install if your new version is supported. |

Anything else: phone_diagnostics → **Collect diagnostics**, then open an
[issue](https://github.com/Gadzhovski/mib1-high-carplay-androidauto/issues/new/choose) with the `diagnostics/diag_N` folder and
`check_report.txt` from the card's `MIB1_HIGH_CarPlay_AndroidAuto/` folder.

Every drive also writes a log folder on the card
(`mibcarplay/rides/ride_NNNN`, the last 30 drives are kept), which helps a
lot in a problem report.
