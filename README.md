# USBDisplayAOA

Use an Android phone as a real external monitor for a Linux PC, over the USB cable.

The PC gets a native monitor (an [evdi](https://github.com/DisplayLink/evdi) virtual DRM output), so
GNOME treats it like any plugged-in screen: extend, arrange, scale, remembered layout. Frames are
encoded to H.264 and sent over Android Open Accessory (raw USB bulk transfers). There is no VNC,
RDP, network or ADB involved. The phone decodes with `MediaCodec` and shows the stream fullscreen.

```
GNOME/mutter ─► evdi output ─► evdi-aoa-display (x264) ─► USB AOA ─► Android app (MediaCodec)
```

Tested with an Arch Linux host (GNOME 51 Wayland, mutter 51) and a Samsung Galaxy J2 Prime
(LineageOS 14.1 / Android 7.1). Any Android 5.0+ phone that supports USB accessory mode should work.

## Host requirements (Arch Linux)

```bash
sudo pacman -S --needed base-devel linux-headers libusb gstreamer gst-plugins-base \
     gst-plugins-good gst-plugins-bad gst-plugins-ugly
yay -S evdi-dkms        # also in chaotic-aur; provides the module and libevdi
```

To build the APK yourself you also need a JDK and the Android SDK (`build-tools` and a `platforms;android-*`).
Otherwise, use the APKs from the [releases page](https://github.com/HackerShohag/USBDisplayAOA/releases).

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

4. Reboot once. This loads the patched evdi module (see below).
5. Plug in the phone. The first time, Android asks whether to open **USB Display** for this
   accessory: tick *Use by default* and press OK.

## Usage

Plugging in the phone does everything: udev starts `evdi-aoa-display@SERIAL.service` (a systemd
user service), the phone switches to accessory mode, the app opens, and a new monitor appears
in GNOME Settings → Displays. Unplug the phone, or turn off its screen, and the monitor goes away.

- The native mode is 960×540 (qHD). 1280×720, 1600×900 and 1920×1080 are also offered and are
  scaled to fit the phone screen.
- Each phone gets its own monitor identity, so GNOME remembers its position separately.
- Only phones enrolled by `install.sh` are switched to accessory mode. Other USB/Android devices
  are never touched. Run `sudo ./install.sh SERIAL` to add a phone.
- Logs: `journalctl --user -u 'evdi-aoa-display@*'`.
- Manual run: `evdi-aoa-display --serial SERIAL [--bitrate 8000] [--fps 60] [--encoder x264|openh264] [--test-pattern] [-v]`.

## Why evdi is patched

mutter 49+ can scan out a 10-bit (AR30) buffer directly on the evdi output. evdi accepts the
buffer but cannot display it, so the monitor stays black. `install.sh` adds a small evdi patch
(`system/evdi-format-check.patch`) that rejects such buffers, so mutter falls back to an 8-bit copy.
A pacman hook re-applies the patch whenever `evdi-dkms` is updated.

## Uninstall

```bash
sudo ./install.sh --uninstall
adb uninstall com.shohag.aoadisplay
```

## License

GPL-3.0-or-later, © 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>.
`system/evdi-format-check.patch` modifies the evdi kernel module and is GPL-2.0-only, like evdi itself.
The daemon links to libevdi (LGPL-2.1), libusb, GStreamer and x264.
