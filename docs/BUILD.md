# Building on Linux

Use a C++17 compiler, CMake 3.16+, make, pkg-config, GLib and libyaml. The desktop app also requires GTK 4, libadwaita 1.5+ and GStreamer video development libraries. GTK 4.20+ supports anchoring the compact preview resize.

On Arch Linux install the build and preview dependencies with

```bash
sudo pacman -S --needed base-devel cmake gtk4 libadwaita libyaml gst-plugins-base gst-plugins-good gst-plugin-gtk4
```

For Ubuntu 24.04 builds use `build-essential cmake pkg-config libgtk-4-dev libadwaita-1-dev libyaml-dev libgstreamer-plugins-base1.0-dev`. For preview, check that GStreamer supplies the elements below, including the Rust GTK 4 sink.

```bash
for element in v4l2src jpegdec videoflip videoconvert videoconvertscale gtk4paintablesink; do
    gst-inspect-1.0 "$element" > /dev/null || break
done
```

## Build both applications

```bash
./build.sh build --confirm
./bin/obsbot-cli --list
./bin/obsbot-gtk
```

The script enables GTK even if an earlier CMake cache disabled it. For a separate release build and staged installation use

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --parallel
cmake --install build-release --prefix "$PWD/build-release/stage"
```

## Regression tests

The settings test runs in a temporary home directory without a webcam. It is disabled by default and excluded from installation.

```bash
cmake -S . -B build-test -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-test --target settings-test
(cd build-test && ctest --output-on-failure)
```

## CLI only

```bash
cmake -S . -B build-cli -DOBSBOT_BUILD_GTK_GUI=OFF
cmake --build build-cli --target obsbot-cli
```

## Packaging

The Arch recipe builds this checkout. Use a separate makepkg build root to keep its temporary source directory away from the project's own src directory.

```bash
BUILDDIR="$(mktemp -d)" makepkg -s
```

Only the [optional OBS source](../README.md#direct-meet-se-2-source-for-obs-studio) needs Qt 6 Gui and libobs. None of the targets uses the vendor SDK.
