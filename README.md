# USBDisplayAOA

[![Build](https://github.com/HackerShohag/android-second-monitor-linux/actions/workflows/build.yml/badge.svg)](https://github.com/HackerShohag/android-second-monitor-linux/actions/workflows/build.yml)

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

## What you need

- **A Linux PC** (x86_64 or aarch64) with the evdi kernel module. The PC program is Linux-only:
  evdi, which creates the extra monitor, only exists on Linux. Windows and macOS are not supported.
- **An Android 5.0+ phone** and a USB cable.

Both parts are needed: the PC program creates the monitor, encodes it and sends it over USB, and the
phone app shows it. The phone app alone does nothing.

## Quick install (no building)

1. Install evdi and the libraries the PC program uses:

   | Distro | Command |
   |---|---|
   | Arch | `sudo pacman -S --needed libusb gstreamer gst-plugins-base gst-plugins-bad gst-plugins-ugly libpipewire`, then `yay -S evdi-dkms` (AUR, also in chaotic-aur) |
   | Debian 12+, Ubuntu 22.04+ | `sudo apt install evdi-dkms libusb-1.0-0 gstreamer1.0-plugins-base gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly` |
   | Fedora | `sudo dnf install libusb1 gstreamer1-plugins-base gstreamer1-plugins-bad-free gstreamer1-plugin-openh264`. evdi is not packaged: install it from [DisplayLink/evdi](https://github.com/DisplayLink/evdi) (DKMS) or with DisplayLink's driver |

   With Secure Boot on, DKMS asks you to enroll a signing key (MOK) at the next boot, so the evdi
   module can load. The program also needs PipeWire's library, which current desktops already have;
   without a running PipeWire the display still works, only the phone's speaker is missing.

2. Turn on **USB debugging** on the phone and plug it in (this is only used to find its serial).
3. From the [latest release](https://github.com/HackerShohag/android-second-monitor-linux/releases/latest),
   download `evdi-aoa-display-VERSION-x86_64.tar.gz` (or `-aarch64`) and run:

   ```bash
   tar xf evdi-aoa-display-*-x86_64.tar.gz
   cd evdi-aoa-display-*-x86_64
   sudo ./install.sh        # enrolls every connected phone; or: sudo ./install.sh SERIAL...
   ```

   The prebuilt program runs on distros with glibc 2.35 or newer: Debian 12+, Ubuntu 22.04+,
   current Fedora and Arch (each is tested in CI). On older ones, [build from source](#build-from-source).

4. Install one of the two phone apps from the same release. Both are the same app with the same
   package, so installing one replaces the other:
   - `evdi-aoa-display-headless.apk`: no app-drawer icon. It opens only when the PC connects.
   - `evdi-aoa-display-launcher.apk`: also has a normal launcher icon.

   Install it with `adb install evdi-aoa-display-headless.apk`, or copy it to the phone and open it
   there (allow installing apps from this source when asked).

5. Only on mutter 51.0 or 51.1: log out and back in once (`install.sh` says so when needed, see
   [10-bit buffers and mutter 51.0/51.1](#10-bit-buffers-and-mutter-510511)).
6. Plug in the phone. The first time, Android asks whether to open **USB Display** for this
   accessory: tick *Use by default* and press OK.

## Build from source

Install evdi (as above) and the build dependencies:

| Distro | Command |
|---|---|
| Arch | `sudo pacman -S --needed base-devel git libdrm libusb gstreamer gst-plugins-base gst-plugins-bad gst-plugins-ugly libpipewire` |
| Debian, Ubuntu | `sudo apt install build-essential pkg-config git libusb-1.0-0-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libpipewire-0.3-dev libdrm-dev gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly` |
| Fedora | `sudo dnf install gcc make pkgconf-pkg-config git libusb1-devel gstreamer1-devel gstreamer1-plugins-base-devel pipewire-devel libdrm-devel gstreamer1-plugins-bad-free gstreamer1-plugin-openh264` |

`scripts/deps.sh build` installs exactly these. Then follow the quick install, but build instead of
downloading:

```bash
make                     # PC program + both APKs into build/ (make host: PC program only)
sudo ./install.sh
make install-apk                    # headless app, with adb
make install-apk VARIANT=launcher
```

`make` links the system libevdi: on Arch it comes with `evdi-dkms`, on Debian and Ubuntu also install
`libevdi0-dev`. `make EVDI=bundled` downloads libevdi 1.15.1 and links it in instead, as the release
binaries do; use it on Fedora, which has no libevdi package. `make EVDI=bundled dist` builds the
release tarball.

The APKs need a JDK and the Android SDK (`build-tools;35.0.0` and `platforms;android-35`).

## Without installing anything on the PC

On GNOME, the built-in Remote Desktop can also give a phone its own extra monitor, over Wi-Fi or
over USB with the phone's USB tethering on. Nothing from this project is needed:

1. Settings → System → Remote Desktop → Desktop Sharing: turn it on and set a username and password.
2. Make it create a monitor instead of mirroring yours:
   `gsettings set org.gnome.desktop.remote-desktop.rdp screen-share-mode extend`
3. Connect from an RDP app on the phone, such as aFreeRDP.

This works on GNOME only. Image and latency depend on the network and the RDP app, and you connect by
hand each time. This project sends low-latency H.264 over USB, on any desktop, starts when the phone
is plugged in, and adds the phone's speaker.

## Usage

Plugging in the phone does everything: udev starts `evdi-aoa-display@SERIAL.service` (a systemd
user service), the phone switches to accessory mode, the app opens, and a new monitor appears
in GNOME Settings → Displays. Unplug the phone, close the app, or turn off its screen, and the
monitor goes away.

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
- **File transfer, tethering and other USB modes.** In accessory mode the phone can't also do
  file transfer (MTP) or USB tethering, so the PC hands an enrolled phone back to normal USB
  when it isn't being used as a display:
  - the USB Display app is closed (Back, Home, swiped away), and isn't reopened within 1.5 s;
  - the app doesn't answer within 4 s of plugging in (not installed, or its prompt wasn't
    accepted), or stops responding for 10 s. The first time a phone is plugged into this PC,
    the wait is 15 s, to leave time for Android's "Open USB Display?" prompt: tick "Use by
    default" so later plug-ins open the app by itself, which takes about a second;
  - you pick another mode (File transfer, USB tethering, ...) in the phone's USB settings.

  After a hand-back the PC leaves that phone alone until it is unplugged for a few seconds.
  Plug it back in to use it as a display again. Turning the screen off doesn't hand it back:
  the display returns when the screen comes back on. Apps before 1.2.6 can't tell closing from
  the screen turning off, so update the app on every phone.
- Logs: `journalctl --user -u 'evdi-aoa-display@*'`.
- Manual run: `evdi-aoa-display --serial SERIAL [--bitrate 8000] [--fps 60] [--encoder x264|openh264] [--test-pattern] [-v]`.
  The encoder is x264 when it is installed, otherwise openh264.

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
rm -r ~/.local/state/evdi-aoa-display   # which phones were plugged in before
```

## License

GPL-3.0-or-later, © 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>.
The daemon links to libevdi (LGPL-2.1), libusb, GStreamer, x264 or openh264, and PipeWire. The release
binaries include libevdi 1.15.1; its license is `LICENSE.libevdi` in the release tarball.
