# Historical OBSBOT SDK analysis

The current tree includes no vendor library or headers. These notes preserve evidence for implementing direct UVC controls. Application usage and file paths below describe the former Qt and CLI builds.

The OBSBOT SDK (`sdk/`) is a closed-source library distributed as precompiled binaries and C++ headers. This document records what we know about it from inspecting the public headers and the unstripped binary.

## Contents of the former SDK distribution

- Three headers: `dev.hpp` (~4000 lines of declarations), `devs.hpp`, `comm.hpp`
- Compiled shared library: `libdev.so` (24MB, x86_64, ELF, debug symbols included, not stripped)
- One sample application: `sample_main.cpp`
- No license file, no copyright headers, no attribution notices

The vendored SDK is OBSBOT's `libdev_v2.1.0_8.zip`, Linux x86_64 build `libdev.so.1.0.0` (June 2026). That zip also ships an older `libdev.so.1.0.3` (January 2026) that does not know the Meet Flip; only `libdev.so.1.0.0` is vendored. The previous SDK, v1.0.2, stays in `sdk/v1.0.2`.

The shipped `dev.hpp` leaves Linux out of the `videoDevPath()`/`audioDevPath()` platform guard although the library exports both. `sdk/v2.1.0_8/include/dev/dev.hpp` carries a Linux branch for them.

## Internal Source Structure

Debug symbols in the unstripped binary reveal the original source tree:

```
libdev/
├── base64/          Base64 encode/decode
├── bsdiff/          Binary diff/patch (BSD 2-clause)
├── bzip2/           Compression (BSD-style license)
├── dev/
│   ├── dev.cpp, dev-info.cpp, dev-linux.cpp
│   ├── dev-mtp.cpp, dev-stream-linux.cpp, dev-upgrade.cpp
│   ├── dev-protocol-ai.cpp         # AI/tracking commands
│   ├── dev-protocol-camera.cpp     # Camera control commands
│   ├── dev-protocol-rm.cpp         # Remote management
│   ├── dev-protocol-sysmg.cpp      # System management
│   ├── dev-protocol-uvc-linux.cpp  # UVC extension unit protocol
│   ├── devs.cpp, devs-linux.cpp, devs-mdns.cpp
│   ├── av-capture-linux.cpp, bt-protocol-rm.cpp
│   └── uvc-protocol.cpp
├── ftp/             FTP client
├── kcp/             KCP reliable UDP transport
├── lzma/            Compression (public domain)
├── mdns/            mDNS/Zeroconf discovery
├── mtp/linux/       Full MTP/PTP/USB stack
├── package/         Firmware packaging and upgrade
├── protobuf/        Protobuf serialization (camera.pb.c, dev.pb.c)
└── util/            CRC, utilities
```

## What the SDK Actually Does

The library is a unified control interface for the entire OBSBOT product line — USB webcams, WiFi PTZ cameras, network converters. Most of its bulk is irrelevant for USB camera control:

| Component | Used for USB webcams? | Purpose |
|-----------|----------------------|---------|
| UVC XU protocol | **Yes** | Extension unit commands for AI tracking, camera settings |
| Device enumeration | **Yes** (but V4L2/udev does this too) | Find connected cameras |
| Protobuf serialization | **Yes** | Message encoding for XU commands |
| MTP stack | No | File transfer (backgrounds, firmware) |
| FTP client | No | Network camera file access |
| KCP/UDP | No | Reliable transport for WiFi cameras |
| mDNS | No | WiFi camera discovery |
| bsdiff/bzip2/lzma | No | Firmware delta updates |
| Bluetooth | No | BT device pairing |

For controlling a USB webcam, the SDK's job reduces to: write structured commands to UVC Extension Unit selectors and read status back. Everything else is overhead from the multi-product design.

### Historical SDK usage before removal

The GUI and CLI link against `libdev.so`. Comparing the built binaries' undefined dynamic symbols against the 571 distinct exported `Device` and `Devices` method signatures gives 37 references in `obsbot-gui` and 38 in `obsbot-cli`, with 38 distinct across both (about 6.7%). The CLI links the same camera controller as the GUI, so the count includes methods shared through that controller. These numbers measure linked references. Actual calls depend on the camera and the options used.

For SDK-recognized cameras, the application uses the SDK for discovery, device identification, status, tracking, PTZ, focus, exposure-related controls, image adjustments and some audio settings. When Linux already exposes the Meet SE 2 capture device, the GUI and CLI identify it by USB ID `3564:ff09` and open it directly. On that path, Meet SE 2 capture and controls use standard V4L2, UVC extension units and direct USB for high frame rates. Those controls include the framed 32-bit sleep timer. The GUI and CLI still link `libdev.so` for the other camera models. The optional direct OBS source links no OBSBOT SDK library.

When the GUI starts or reconnects while the webcam is passed through to a VM, it waits for a Linux capture node and checks for the Meet SE 2 before starting SDK discovery. If the user explicitly selected a Meet SE 2, the GUI looks for it on the same USB port even if the video node number has changed.

## USB Work Modes

The binary references these camera USB modes, switchable via the SDK:

| Mode | Description |
|------|-------------|
| `UVC_UAC` | Normal webcam (video + audio) |
| `UVC_RNDIS` | Video + USB network interface |
| `RNDIS_ONLY` | Camera as pure network device |
| `MASS_STORAGE` | Camera as USB storage device |
| `MTP` | Media Transfer Protocol |
| `HOST` | Camera as USB host |
| `IDLE` | Idle state |

The RNDIS modes strongly suggest the camera runs an embedded Linux stack with USB gadget framework support.

## UVC Extension Unit (Direct Hardware Probe)

For Meet SE 2 measurements and its 100 fps USB streaming mode, see the [Meet SE 2 protocol and porting notes](MEET-SE-2-PROTOCOL.md).

The OBSBOT Meet 2 exposes a vendor-specific UVC Extension Unit accessible without the SDK:

```
GUID: {9a1e7291-6843-4683-6d92-39bc7906ee49}
Unit ID: 2
Controls: 7 selectors, each 60 bytes, all GET+SET capable
```

Probed via standard `UVCIOC_CTRL_QUERY` ioctl:

| Selector | Idle State | Notes |
|----------|-----------|-------|
| 1 | zeros | Command channel |
| 2 | zeros | Command channel |
| 3 | zeros | Command channel |
| 4 | `01 00...` | State flag |
| 5 | zeros | Command channel |
| 6 | `24 00 00 02 02 00 01 01...` | Camera status (richest data) |
| 7 | `06 00...` | Product type or mode |

Selector 6 returns a packed struct with live camera state — AI mode, tracking status, feature enables, image settings. This is readable from any language that can do a V4L2 ioctl, no SDK required.

### Meet 2 controls in GTK

The GTK profile checks the [reported USB ID](https://pokerpanel.app/webcam/3564-fefb) `3564:fefb` and the V4L2 card name `OBSBOT Meet 2` before querying unit 2, selector 6. A 60-byte GET_CUR must start with `24` hex. The Meet SE 2 uses `27` and a separate status layout. An unexpected reply leaves standard V4L2 controls available.

| Control | GET_CUR byte offset (decimal) | SET_CUR prefix (hex) | SDK reference |
|---|---:|---|---|
| Horizontal mirror | 19 | `14 01 vv` | `cameraSetImageFlipHorizonU` |
| Microphone auto gain | 25 | `17 01 vv` | `cameraSetAudioAutoGainU` |

Offsets start at zero and follow the SDK’s `CameraStatus.tiny` layout. The switch value is 00 or 01 and the remaining 57 command bytes are zero. GTK prefers standard V4L2 horizontal flip when writable. It checks status before a vendor write and verifies the value with another GET_CUR afterward. These command mappings come from SDK inspection and simulated replies. Both still need testing on a physical Meet 2.

All standard camera controls (brightness, contrast, zoom, pan, tilt, exposure, white balance, focus) are exposed as normal V4L2 controls by the kernel `uvcvideo` driver and work without the SDK.

## Bundled Open Source Components

The binary contains code from several open source projects. No attribution is provided in the SDK distribution.

| Library | License | Attribution required? |
|---------|---------|----------------------|
| bsdiff | BSD 2-clause | Yes |
| bzip2 | BSD-style | Yes |
| LZMA SDK | Public domain | No |
| nanopb (protobuf) | zlib license | Yes |
| Boost | BSL-1.0 | Yes |

## Supported Devices (from SDK headers)

The `ObsbotProductType` enum in `dev.hpp`:

| Enum Value | Device |
|-----------|--------|
| `ObsbotProdTiny` | Tiny (original) |
| `ObsbotProdTiny4k` | Tiny 4K |
| `ObsbotProdTiny2` | Tiny 2 |
| `ObsbotProdTiny2Lite` | Tiny 2 Lite |
| `ObsbotProdTinySE` | Tiny SE |
| `ObsbotProdMeet` | Meet (original) |
| `ObsbotProdMeet4k` | Meet 4K |
| `ObsbotProdMeet2` | Meet 2 |
| `ObsbotProdMeetSE` | Meet SE |
| `ObsbotProdMe` | Me |
| `ObsbotProdTailAir` | Tail Air |
| `ObsbotProdTail2` | Tail 2 |
| `ObsbotProdTail2S` | Tail 2S |
| `ObsbotProdHDMIBox` | HDMI Box |
| `ObsbotProdNDIBox` | NDI Box |
