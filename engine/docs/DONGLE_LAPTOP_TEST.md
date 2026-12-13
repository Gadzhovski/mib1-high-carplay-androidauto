# CPC200-CCPA: first test on the laptop (before the car)

Everything here runs on the Kali laptop with the dongle in a USB port and the
iPhone nearby. Nothing in the car is involved. About 20 minutes.

## 0. Once: USB permission

    sudo cp tools/99-carlinkit.rules /etc/udev/rules.d/
    sudo udevadm control --reload && sudo udevadm trigger

(VMware: connect the dongle to the Kali VM - VM > Removable Devices >
"Carlinkit/Magic Communication" > Connect.)

    lsusb | grep 1314        # expect 1314:1521 (or 1520)

## 1. Pairing and video (5 min)

    make all
    FF=$(ls .venv/lib/python3*/site-packages/imageio_ffmpeg/binaries/ffmpeg-* | head -1)
    ./build/cpcapture -o cap1 -t 180

- On the iPhone: Settings > General > CarPlay > the new car ("MIB"), or
  Bluetooth > the dongle's name; allow CarPlay.
- The terminal shows `dongle firmware: ...`, `phone connected (type 3 = CarPlay)`.
- Afterwards: `cap1/video.h264` is the CarPlay screen (open it in VLC or
  `$FF -i cap1/video.h264 -frames:v 1 cap1/screen.png`), `cap1/messages.log`
  every message.

## 2. Music (2 min)

    ./build/cpcapture -o cap2 -t 60

Play a song on the iPhone. `cap2/audio_4_1.pcm` must exist (decode type 4 =
48 kHz stereo, the bit-exact path). Listen:

    $FF -f s16le -ar 48000 -ac 2 -i cap2/audio_4_1.pcm cap2/music.wav

## 3. Siri with our microphone packets (3 min)

Record "Hey Siri, what time is it?" in the iPhone's Voice Memos, copy it
to the laptop, then:

    tools/make_voice.sh memo.m4a voice16k.wav
    ./build/cpcapture -o cap3 -t 60 -m voice16k.wav -S 15

15 s after the phone connects cpcapture presses the Siri button; the terminal
shows `mic on: sending the voice file` and at the end `mic: N packets`. Siri's
spoken answer is in `cap3/audio_5_1.pcm` (16 kHz mono):

    $FF -f s16le -ar 16000 -ac 1 -i cap3/audio_5_1.pcm cap3/siri.wav

If Siri answers the question, the whole call/Siri microphone path works.

## 4. A phone call (optional, 3 min)

    ./build/cpcapture -o cap4 -t 120 -m voice16k.wav

Call the iPhone from another phone and answer on the iPhone. The caller hears
the voice file (sent as our microphone); `cap4/messages.log` shows
PHONECALL_START / INPUT_CONFIG and `mic on`.

## Bring back

The folders cap1..cap4 (or at least their `messages.log`). They show the
dongle's real firmware version, formats and timing; carplayd's tests then
replay them (`cpcapture -r cap1/raw_in.bin`).
