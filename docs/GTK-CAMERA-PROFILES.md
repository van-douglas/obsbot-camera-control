# Adding a GTK camera profile

The GTK app builds its controls from [CameraFeature declarations](../src/gtk/CameraProfile.h). The [Meet SE 2 profile](../src/gtk/MeetSe2Profile.cpp) is the first implementation. It uses standard V4L2 controls and adds model-specific USB commands. The window handles preview and output separately.

## Connect a camera

1. Add a CameraProfile subclass to the GTK target in CMakeLists.txt. Match the camera in findCamera using verified identifiers and open its video capture node. Use a stable identifier for id(), a display label for name(), a reconnect identity for address() and a physical location for port().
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

The GTK app keeps two files in `~/.config/OBSBot-Control/`. A settings section uses the camera model ID. Preset sections append the slot number, for example `meet_se_2_1`. Identical camera models share settings. Files contain mappings of identifier keys to decimal integers. Switches use 0 and 1. The timer uses negative seconds when disabled. Preview format uses height and fps for the supported 16:9 MJPEG modes.

```yaml
meet_se_2:
  preview: 1
  height: 1080
  fps: 30
  rotation_locked: 0
  autofocus: 1
  anti_flicker: 2
```

- **Preset** includes a control in startup settings and the three user presets.
- **Setting** saves an explicit change for reconnect and startup only.
- **Transient** excludes the control from both. Use this for sleep, uploads and any command that restarts a device.

Use unique keys within each model. The settings writer replaces the file atomically and preserves other sections. Edit files with the app closed. Invalid files are left untouched. Formatting and YAML comments are lost on the next successful save.
