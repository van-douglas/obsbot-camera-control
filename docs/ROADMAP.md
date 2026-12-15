# Linux camera support roadmap

GTK and the CLI share V4L2 discovery, YAML settings and camera profiles. The Meet SE 2 has dedicated controls. Other webcams use standard driver controls, with experimental Meet 2 additions.

## Next steps

- Verify Meet 2 mirror and microphone gain on hardware.
- Document and port device-specific Tiny and older Meet controls as hardware becomes available.
- Separate device-specific privacy settings from model-wide presets.
- Test reconnect and camera selection with multiple identical cameras.
- Explore GNOME Settings integration using the shared camera profiles.

See [the architecture decision](adr/002-camera-profiles.md) and [the profile guide](GTK-CAMERA-PROFILES.md).
