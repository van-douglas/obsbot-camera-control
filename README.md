# OBSBOT Control for Linux

Control a Linux webcam from a GTK 4 and libadwaita window or the command line. Both programs use the same V4L2 camera profiles, direct UVC controls and YAML settings. Neither application requires the OBSBOT SDK or Qt.

## Quick start

Install the [build and runtime dependencies](docs/BUILD.md), then run these commands from the checkout.

```bash
./build.sh build --confirm
./bin/obsbot-cli --list
./bin/obsbot-gtk
```

Use `./build.sh install --confirm` for a local desktop installation. The installer offers to include the CLI. `./uninstall.sh --confirm` removes the installed programs and launcher while keeping your settings.

### Upgrading from the Qt version

The desktop executable is now `obsbot-gtk`. Update any custom launchers and scripts. Both programs leave `~/.config/obsbot-control/settings.conf` untouched and use the GTK YAML files instead. Recreate any Qt-only settings in GTK. Creative FX, tray integration and proprietary tracking commands for older cameras are unavailable. Those cameras can still use the standard controls they advertise. The optional OBS Studio plugin retains its direct USB reader.

## Camera controls

With multiple cameras, choose the one to preview and control from the header. Each entry shows the camera name and device path so you can distinguish identical models. If it disconnects, the app waits for that model on the same port or lets you choose a different camera.

Standard controls appear according to the camera’s capabilities. The Meet SE 2 has a dedicated profile. Experimental Meet 2 support adds mirror and microphone auto gain when the camera returns the expected status. These two Meet 2 controls still need hardware verification.

Use the sidebar button in the header to show or hide the controls.

- **Framing** controls auto framing, gestures, mirror, zoom, pan and tilt.
- **Image** covers focus, exposure, HDR, anti-flicker, white balance and picture adjustments.
- **Audio** controls microphone availability, noise reduction, distance and automatic gain.
- **Device** shows firmware and controls the status light, orientation, high-resolution mode, sleep background and timer. Changing high-resolution mode or microphone availability prompts for a camera restart. Custom sleep backgrounds support PNG and JPEG files up to 16 MiB, 48 megapixels and 16,384 pixels per side.

The preview menu lists discrete MJPEG and YUYV modes, including fractional frame rates. On the Meet SE 2, use the rotation lock to hold the current preview orientation. The snapshot button saves a private PNG in the OBSBOT folder under Pictures. Older snapshots keep their existing permissions. Use the eye button in the header to hide the preview and keep the controls in a compact window. Click it again to restore the preview. The app remembers this layout. Hiding the preview releases the stream unless virtual webcam output is active. **Stop Preview** stops both.

**Device → Application → Release on Focus Loss** is on by default for all cameras. Switch away from the GTK window to release the physical video stream for Zoom or another app. Returning leaves the preview paused until you click **Start Preview**. You can still change camera settings during a call. Active virtual webcam output keeps running when the window loses focus. To use the physical camera directly in another app, stop virtual output first.

### Settings and presets

The Meet SE 2 status light and microphone behavior during sleep are set directly on the selected camera. GTK and the CLI ignore older shared values for these controls when restoring settings.

The GTK app saves changes in `~/.config/OBSBot-Control/settings.yaml`. Open **Presets** and use the save icon beside a slot to store or replace the current framing and active image controls. Click a saved slot to recall it. Use the pencil beside any slot to rename it without changing its values. Clear the name to restore the default label. The three slots are stored in `~/.config/OBSBot-Control/presets.yaml`. [Camera profiles and file format](docs/GTK-CAMERA-PROFILES.md)

In **Device → Sleep**, choose **Upload Sleep Background** and select a JPEG or PNG. Uploading replaces the camera's single custom image and selects it for the next sleep transition.

When a writable v4l2loopback device is available at connection, choose **Share via /dev/video…** below the preview. The virtual webcam receives YUYV at the selected resolution and frame rate, with portrait content fitted inside the frame. Stop preview or choose **Virtual Webcam Off** to stop sharing. Sharing starts off each time the camera connects.

## Command line

```bash
./bin/obsbot-cli --list
./bin/obsbot-cli --device /dev/video0 --status
./bin/obsbot-cli --device /dev/video0 -i
./bin/obsbot-cli --device /dev/video0 --preset 1
./bin/obsbot-cli --device /dev/video0
```

Use the path from `--list`. With exactly one camera, the device argument is optional. Status reads the available controls without applying settings. In interactive mode, enter `0` for status, `key=value` in device units, or `q` to exit. For example, `autofocus=1` enables autofocus on a compatible camera. Interactive changes do not rewrite YAML. Use GTK for commands that restart the camera.

With no action the CLI applies saved camera settings from the selected model’s section. A missing section, ambiguous device selection or failed application returns a nonzero exit code. The CLI does not start a video stream.

## Virtual webcam

For virtual output, install v4l2loopback for the running kernel. One way to create an output is

```bash
sudo modprobe v4l2loopback video_nr=42 card_label="OBSBOT Virtual Camera" exclusive_caps=1
```

### Direct Meet SE 2 source for OBS Studio

The optional **OBSBOT Meet SE 2 (USB)** video source opens the webcam directly at 1080p100, 720p120 or 720p150. It requires a native Linux OBS Studio installation with the matching libobs development files Qt 6 Gui and direct USB access. To build and install it for the current user:

```bash
cmake -S . -B build-obs -DOBSBOT_BUILD_OBS_SOURCE=ON
cmake --build build-obs --target obsbot-meet-se2
install -Dm755 build-obs/obsbot-meet-se2.so "${XDG_CONFIG_HOME:-$HOME/.config}/obs-studio/plugins/obsbot-meet-se2/bin/64bit/obsbot-meet-se2.so"
```

In OBS, add **OBSBOT Meet SE 2 (USB)**, select the capture mode, and set the OBS project frame rate to match for high-rate output. **Auto Rotate** is on by default and follows both portrait directions. Turn it off in the source properties to use the camera's raw orientation. Add the webcam microphone separately as an audio input.

If the camera is busy or disconnects while the source is visible, OBS retries on the same USB port and resumes the selected mode once the camera is available. Close the app’s preview to release the camera if it is busy. Hiding the source in all views releases the stream and stops retries. [OBS plugin installation guide](https://obsproject.com/kb/plugins-guide)

For USB access with the optional plugin, the Arch package includes a rule for the active desktop user. For a local build, install it if needed and reconnect the camera.

```bash
sudo install -Dm644 resources/udev/70-obsbot-meet-se-2.rules /etc/udev/rules.d/70-obsbot-meet-se-2.rules
sudo udevadm control --reload-rules
```

## Development

See [Contributing](CONTRIBUTING.md), [Meet SE 2 protocol notes](docs/MEET-SE-2-PROTOCOL.md) and the [roadmap](docs/ROADMAP.md).

## License

[MIT](LICENSE). This is an unofficial third-party application, unaffiliated with OBSBOT.
