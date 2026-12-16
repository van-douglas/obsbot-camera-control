# Adding a GTK camera profile

The GTK app and CLI build their controls from [CameraFeature declarations](../src/common/CameraProfile.h). The [generic V4L2 profile](../src/common/V4l2Profile.cpp) discovers standard controls, including hardware flips. The Meet 2 extends that profile with two [experimental UVC controls](SDK.md#meet-2-controls-in-gtk). The [Meet SE 2 profile](../src/common/MeetSe2Profile.cpp) registers its own framing, image, audio and device controls. Both OBSBOT profiles use the [shared extension unit transport](../src/common/ObsbotUvc.h).

Discovery prefers the Meet SE 2, then the Meet 2, then other streaming single-plane capture devices. It excludes metadata, loopback and output nodes. The camera picker uses a model and port to keep the selected camera across a reconnect. A different device node instance triggers rediscovery. Virtual output starts disabled after a switch. The window handles preview and output separately.

## Connect a camera

1. Add a CameraProfile subclass to the `obsbot-profiles` target in CMakeLists.txt. Match the camera in `probe()` using verified identifiers and register its factory in `openCamera()`. Keep unknown devices on the generic profile. Use a stable identifier for id(), a display label for name(), a reconnect identity for address() and a physical location for port().
2. In discover(), clear the previous feature list and register supported capabilities. Call standardImage() for common V4L2 image controls and standardFraming() for cameras that support pan, tilt or zoom. Supply an enable predicate when tracking takes control of positioning.
3. Register additional controls with group() and add(). Keep device commands inside the profile or backend. The page and group strings determine placement. A read callback returning an empty optional at discovery omits the row. A disabled row stays visible so users can see which controls become available in manual mode. Empty groups and pages never appear.
4. Have poll() refresh cached device state. Return true if the set of capabilities changes and the app needs to rediscover them. Keep feature references stable until the UI disconnects. Override supportsRotation() and rotation() for cameras that report physical orientation.
5. Test with only the supported pages, a missing control, reconnect, preview off and an invalid saved value. Verify that editing and restoring one setting leaves unrelated settings unchanged.

Example for an optional switch in an existing page, with cached readback and a backend setter that returns true on success:

```cpp
group("Image", "Exposure");
auto &feature = add("hdr", "HDR", CameraFeature::Kind::Switch,
    [this] { return hdr; },
    [this](int value) {
        if (!setHdr(value != 0))
            return false;
        hdr = value != 0;
        return true;
    }, CameraFeature::Storage::Preset);
feature.enabled = [this] { return previewRate <= 60; };
feature.disabledDescription = "Select 60 fps or below to change HDR.";
```

Register mode selectors before dependent manual controls. Choice values use device integers, including non-contiguous menus. Number controls use min, max and step in hardware units. A divisor of 10 displays 25 exposure ticks as 2.5 ms. Set live for numbers changed externally, such as gesture zoom.

## Persistence

The `application` section in `settings.yaml` holds window preferences shared by all cameras. `release_on_focus_loss` defaults to 1. Set it to 0 to keep a direct preview running in the background. Focus loss pauses the current session without changing the model’s `preview` setting. Selecting **Stop Preview** saves `preview: 0` for controls-only startup. Virtual webcam output stays active across focus changes.

The GTK app keeps two files in `~/.config/OBSBot-Control/`. A settings section uses the camera model ID. Preset sections append the slot number, for example `meet_se_2_1`. Identical camera models share settings. Camera values are decimal integers. A preset section may also have a single-line string under `name`. Labels stay separate from camera controls. Saving new values preserves the name, and naming an empty slot leaves recall disabled until you save values. Switches use 0 and 1. The timer uses negative seconds when disabled. Generic USB model IDs use `v4l2_<vendor>_<product>`. Other cameras use a hash of the driver and card name. Preview format uses width, height, raw (0 for MJPEG or 1 for YUYV), and the exact frame rate as fps divided by fps_denominator. Older entries with only height and fps default to MJPEG and denominator 1.

```yaml
meet_se_2:
  preview: 1
  height: 1080
  fps: 30
  rotation_locked: 0
  autofocus: 1
  anti_flicker: 2
```

For example, the first slot in `presets.yaml` might contain

```yaml
meet_se_2_1:
  name: 'Desk camera'
  zoom: 2
  autofocus: 1
```

- **Preset** includes a control in startup settings and the three user presets.
- **Setting** saves an explicit change for reconnect and startup only.
- **Transient** excludes the control from both. Use this for sleep, uploads, restart commands and privacy controls that require an explicit choice on the selected camera. Model-wide settings must never restore the status light or the sleep microphone.

Use unique keys within each model. The settings writer replaces the file atomically and preserves other sections. Edit files with the app closed. Invalid files are left untouched. Formatting and YAML comments are lost on the next successful save.

## File limits

Settings and presets must be regular YAML files up to 1 MiB each. Each mapping allows 256 entries, including the optional preset name. Identifiers are limited to 128 bytes and preset names to 1,024 UTF-8 bytes. If a file exceeds these limits, the application skips its contents and leaves the file untouched.

## Adding a simulated camera

The [camera tests](../tests/CameraTest.cpp) use the production discovery, profile, settings and CLI code. CMake links [SimulatedCamera.cpp](../tests/SimulatedCamera.cpp) in place of the Linux [VideoSystem](../src/common/VideoSystem.cpp) implementation. Each CTest scenario runs in a separate process with a temporary directory containing synthetic sysfs entries and regular files for video nodes.

1. Call `SimulatedCamera::connect(node, port, model)` and set the advertised controls or status bytes before scanning. Use a second node and a different port to represent another camera.
2. Exercise the profile through `CameraDiscovery`, `openCamera` and `discover()`. Check both the reported value and the simulated device state. Use `failReads`, `failWrites`, or `ignoreWrites` for error paths.
3. Call `disconnect()` to remove a node. Scan again after reconnecting. Check that stale device addresses are rejected.
4. When adding a protocol response, use independently verified wire values. Unsupported requests should fail. Register a new scenario in the test dispatch table and the CMake scenario list, then run the [regression suite](BUILD.md#regression-tests).

The simulation covers selected V4L2 controls and UVC status and byte commands. A passing simulation alone cannot verify an experimental hardware command.
