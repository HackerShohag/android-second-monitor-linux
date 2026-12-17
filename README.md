# USBDisplayAOA

Use an Android phone as a real external monitor for a Linux PC, over the USB cable.

The PC gets a native monitor (an [evdi](https://github.com/DisplayLink/evdi) virtual DRM output), so
GNOME treats it like any plugged-in screen: extend, arrange, scale, remembered layout. Frames are
encoded to H.264 and sent over Android Open Accessory (raw USB bulk transfers). There is no VNC,
RDP, network or ADB involved. The phone decodes with `MediaCodec` and shows the stream fullscreen.
The phone's speaker is added too, as a normal output device in the PC's sound settings.

```
GNOME/mutter ─► evdi output ─► evdi-aoa-display (x264) ─► USB AOA ─► Android app (MediaCodec)
PipeWire ─► "<phone> speaker" sink ─┘                                 └─► AudioTrack
```

![GNOME desktop extended onto a Galaxy J2 Prime](screenshots/j2-prime-desktop.png)

*The GNOME desktop extended onto a Galaxy J2 Prime: what the phone shows, decoded from the stream.*

![GNOME desktop extended onto a Galaxy J2 Prime via USB](screenshots/j2-prime-with-monitor.jpg)
## Tested devices

Host: Arch Linux, GNOME 51 (Wayland), AMD + NVIDIA laptop, PipeWire 1.6. Several phones work at once.

| Phone | Android | Shown on the PC as | Decoder | Native mode |
|---|---|---|---|---|
| Samsung Galaxy J2 Prime (SM-G532G/DS) | 7.1 (LineageOS 14.1) | EVD 5" grandpplte | software | 960×540 |
| OnePlus 6 (A6003) | 15 | EVD 6.3" OnePlus6 | Qualcomm (hardware) | 2280×1080 |
| Xiaomi Redmi 9 | 16 | EVD 6.5" lancelot | MediaTek (hardware) | 2340×1080 |

Any Android 5.0+ phone with USB accessory mode should work, as should any desktop that handles
monitor hot-plug (GNOME, KDE Plasma, ...) and any PipeWire system.

## Host requirements

Arch Linux:

```bash
sudo pacman -S --needed base-devel linux-headers libusb gstreamer gst-plugins-base \
     gst-plugins-good gst-plugins-bad gst-plugins-ugly libpipewire
yay -S evdi-dkms        # also in chaotic-aur; provides the module and libevdi
```

Debian / Ubuntu: `build-essential pkg-config libusb-1.0-0-dev libgstreamer1.0-dev
libgstreamer-plugins-base1.0-dev gstreamer1.0-plugins-ugly libpipewire-0.3-dev evdi-dkms libevdi-dev`
(names differ slightly on other distros). Without PipeWire the display still works, without the speaker.

To build the APK yourself you also need a JDK and the Android SDK (`build-tools` and a `platforms;android-*`).
Otherwise, use the APKs from the [releases page](https://github.com/HackerShohag/android-second-monitor-linux/releases).

## Install

1. Turn on **USB debugging** on the phone and plug it in (this is only used to find its serial).
2. On the PC:

   ```bash
   make                     # host daemon + both APKs into build/
   sudo ./install.sh        # enrolls every connected phone; or: sudo ./install.sh SERIAL...
   ```

3. Install one of the two Android apps. Both are the same app with the same package, so installing
   one replaces the other:
   - `evdi-aoa-display-headless.apk`: no app-drawer icon. It opens only when the PC connects.
   - `evdi-aoa-display-launcher.apk`: also has a normal launcher icon.

   ```bash
   make install-apk                    # headless
   make install-apk VARIANT=launcher
   ```

4. Only on mutter 51.0 or 51.1: log out and back in once (`install.sh` says so when needed, see
   [10-bit buffers and mutter 51.0/51.1](#10-bit-buffers-and-mutter-510511)).
5. Plug in the phone. The first time, Android asks whether to open **USB Display** for this
   accessory: tick *Use by default* and press OK.

## Usage

Plugging in the phone does everything: udev starts `evdi-aoa-display@SERIAL.service` (a systemd
user service), the phone switches to accessory mode, the app opens, and a new monitor appears
in GNOME Settings → Displays. Unplug the phone, or turn off its screen, and the monitor goes away.

- The phone's native resolution is the default. Lower and higher modes are offered too, from
  about 736×414 up to the largest its video decoder can play, both in the phone's aspect ratio
  and in 16:9. Pick one in Settings → Displays: lower is lighter on an old phone, and higher is
  sharper but scaled down. The scale starts at 100 %; on a sharp phone screen pick 200 % for a
  higher resolution, or keep 100 % with a lower one.
- Each phone is named by screen size and codename in Settings → Displays (*EVD 6.5" lancelot*)
  and by its device name in Settings → Sound (*Speaker - Samsung SM-G532G/DS (grandpplte)*).
  Choose that speaker to play the PC's audio on the phone; the choice is remembered for the next
  time it is plugged in.
- Each phone gets its own monitor identity, so the desktop remembers its position, orientation and
  resolution separately.
- Only phones enrolled by `install.sh` are switched to accessory mode. Other USB/Android devices
  are never touched. To add a phone, plug it in with USB debugging on and run `sudo ./install.sh`
  again, or `sudo ./install.sh SERIAL`. Until a phone is enrolled, plugging it in does nothing.
- Logs: `journalctl --user -u 'evdi-aoa-display@*'`.
- Manual run: `evdi-aoa-display --serial SERIAL [--bitrate 8000] [--fps 60] [--encoder x264|openh264] [--test-pattern] [-v]`.

## 10-bit buffers and mutter 51.0/51.1

The stock evdi module works; nothing needs to be patched. evdi outputs only support 8-bit formats,
and mutter 51.2 and later only give them 8-bit buffers. The daemon also converts 10-bit
framebuffers (AR30, XR30, AB30, XB30) in case a future evdi offers them. The phone always gets
8-bit H.264.

mutter 51.0 and 51.1 have a bug ([mutter#5100](https://gitlab.gnome.org/GNOME/mutter/-/work_items/5100)):
they give evdi outputs a 10-bit buffer, which evdi cannot show, so the monitor stays black and
gnome-shell logs `Page flip failed`. On these two versions only, `install.sh`'s login hook
(`system/evdi-aoa-display-env`, a systemd user environment generator) sets
`MUTTER_DEBUG_MULTI_GPU_FORCE_COPY_MODE=primary-gpu-cpu`. mutter then copies frames for secondary
GPUs through the CPU, in a format evdi supports. This also applies to other secondary-GPU outputs,
such as monitors on a laptop's dGPU. Once mutter is 51.2 or later, the hook does nothing.

Versions up to 1.2.3 patched the evdi module instead. Running `sudo ./install.sh` from 1.2.4
removes the patch tooling (including the Arch pacman hook). The already patched module keeps working
and is replaced by the stock one at the next evdi update, or right away by reinstalling `evdi-dkms`.

## Uninstall

```bash
sudo ./install.sh --uninstall
adb uninstall org.raven.aoadisplay
```

## License

GPL-3.0-or-later, © 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>.
The daemon links to libevdi (LGPL-2.1), libusb, GStreamer, x264 and PipeWire.
