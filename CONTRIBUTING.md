# Contributing

## Building

```bash
./build.sh build --confirm
```

Run `./bin/obsbot-gtk` and `./bin/obsbot-cli --list` to test. For a clean rebuild, run `./build.sh clean --confirm` first.

See [Build instructions](docs/BUILD.md) and [Adding a camera profile](docs/GTK-CAMERA-PROFILES.md).

## Making Changes

1. Fork and branch from `main`
2. Make your changes in `src/`
3. Build and test with your camera
4. Submit a PR

### Code Style

- Follow what's already there — this isn't the project for style debates
- Guard programmatic widget updates against signal feedback
- Use standard GTK and libadwaita widgets and respect the desktop theme

### What to Include in Your PR

- What you changed and why
- Which camera model you tested with
- If it's a UI change, a screenshot helps

## Project structure

- `src/common/` contains discovery, camera profiles, V4L2 and UVC transport, and YAML settings.
- `src/gtk/` contains the window, generated controls, preview and image upload.
- `src/cli/` contains the command line interface.
- `src/obs/` contains the optional OBS Studio source and direct USB reader.

Keep device-specific commands in the shared backend or profile. Verify identifiers and status layouts before enabling writes. Document model-specific observations separately, including firmware version and which operations have been tested on hardware.
