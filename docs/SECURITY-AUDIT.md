# Source security review and remediation

Reviewed the GTK application, CLI, shared camera profiles and transport, and optional OBS Studio source. Also inspected local build and install scripts, the USB rule and the virtual camera service. The default applications no longer use the vendor SDK. The retired Qt application is outside this revision.

The priorities below reflect impact and prerequisites. No high or critical issue was confirmed. This review does not establish that the software is free of vulnerabilities.

[Open the Excel audit register](SECURITY-AUDIT.xlsx) for the original and current line numbers, diagnostics, source excerpts, rule links and review guidance. The register uses [SARIF 2.1.0](https://docs.oasis-open.org/sarif/sarif/v2.1.0/os/sarif-v2.1.0-os.html) fields where applicable. The baseline is commit `cadb5ab`. All five manual findings have been addressed.

| Project diagnostics | Baseline | Rescan |
|---|---:|---:|
| Clang-Tidy including Clang Static Analyzer | 67 | 0 |
| GCC including `-fanalyzer` | 41 | 0 |
| Distinct warnings | 108 | 0 |
| Occurrences including repeated header warnings | 110 | 0 |

The rescan used the same checks and reported no new diagnostics. The register retains all 108 original IDs. All 108 entries are now **Cleared**. **Absent** means the tool no longer reports that diagnostic. Some changes clarify intent or avoid false positives.

## Fixed after the baseline review

### F01. Snapshot permissions — medium on shared systems

The baseline test with umask 0022 produced a 0755 folder and a 0644 PNG. Other local users could read the image if parent permissions allowed access. [Snapshot saving](../src/gtk/CameraPreview.cpp#L96) now requests 0700 for new directories and creates each file exclusively with private permissions. Existing snapshots and directories keep their original permissions.

A synthetic PNG test verified 0600 files and 0700 new directories with umasks 0000, 0022 and 0077. Saving inside an existing 0755 directory still produced a 0600 PNG. Existing names and symlinks were rejected without changing their targets.

### F02. Shared camera privacy settings — medium with identical cameras

The [Meet SE 2 profile](../src/common/MeetSe2Profile.cpp#L123) now treats the sleep microphone and [status light](../src/common/MeetSe2Profile.cpp#L137) as transient. Both applications ignore the old model-wide values during restore. Direct actions still target the selected camera. No migration or rewrite of existing settings is required.

Two separate simulated profiles using the same saved values skipped privacy writes during both restore and preset recall. HDR still applied. The test exercised shared profile logic without connecting two physical units.

### F03. Snapshot frame layout — conditional memory safety risk

[Snapshot copying](../src/gtk/CameraPreview.cpp#L66) now validates the mapped BGRA plane, dimensions, stride, plane offset and visible span. The last row can end immediately after its visible pixels. Each row is copied into a checked allocation without padding. Synthetic tests covered real GStreamer mapping, packed and padded frames, missing bytes, zero, negative and short strides, extreme dimensions and incorrect formats.

### F04. Input budgets — low, availability

- [Settings and presets](../src/common/Settings.cpp#L59) accept regular files up to 1 MiB. Reads are bounded even if a file grows. Each mapping permits up to 256 entries, identifiers up to 128 bytes and labels up to 1,024 bytes. Writes obey the same limits. Oversized input is left untouched.
- [Sleep backgrounds](../src/gtk/SleepBackground.cpp#L35) accept PNG and JPEG files up to 16 MiB, 48 million pixels and 16,384 pixels per side. File metadata and streamed bytes are both checked. The loader requests scaling during size preparation. Decoder internals remain outside this review.
- [OBS capture](../src/obs/MeetSe2Preview.cpp#L31) retains the 4 MiB compressed frame cap and verifies JPEG dimensions against the negotiated mode before and after decoding.

Tests covered normal and oversized YAML, excessive sections, a FIFO, PNG and JPEG conversion, byte and dimension boundaries, task completion and cancellation, and matching, mismatched and invalid OBS frames. File selection through a live desktop dialog and hardware uploads remain untested in this pass.

### F05. Build cleanup location — low, local data integrity

[The build script](../build.sh#L8) resolves its own path and anchors build and cleanup to the checkout. It refuses a symlinked build directory. A temporary checkout test invoked cleanup through a symlinked launcher from a separate directory. The caller's sentinel survived and a symlinked build directory was rejected. Building from outside the checkout also passed.

## Final ten diagnostics

The last seven Clang-Tidy reports concerned interchangeable arguments. Control IDs, UVC requests and opcodes, command recipients, OBS stream selectors and GTK status choices now have separate types. The compiler checks the argument roles. Mock transport checks verified the seven byte opcodes, framed requests, and OBS probe and commit values.

The last three GCC reports concerned initialization and ownership. They no longer appear with the original analyzer flags.

- **W008**. The [upload backend](../src/common/V4l2Backend.cpp#L648) verifies the expected USB address after opening the transfer descriptor while holding the upload lock. A simulated identity mismatch returned before any USB command.
- **W092**. The [upload job](../src/gtk/SleepBackground.cpp#L152) is constructed under unique ownership before transfer to GTask. A headless GTK test simulated selection and cancellation and verified that the callback objects were released in both cases.
- **W093**. The [window controller](../src/gtk/main.cpp#L16) is constructed under unique ownership before GTK takes over. The headless test verified window destruction and reopening, preset operations, camera switching and reconnection.

## Tool results and scope

Clang-Tidy and Clang Static Analyzer 23.1.5 covered all 13 C++ translation units with the optional OBS target enabled. The checks were `-*,clang-analyzer-*,bugprone-*,cert-*,concurrency-*`. The Clang database omitted the GCC-only `-mno-direct-extern-access` flag. GCC 16.2.1 used `-fanalyzer -Wall -Wextra -Wformat=2 -Wshadow=local -Wconversion -Wsign-conversion -Wnull-dereference`.

GTK, CLI and optional OBS builds passed. AddressSanitizer and UndefinedBehaviorSanitizer passed the local frame, settings, background and simulated CLI checks. Leak checking was disabled during this rescan. Separate checks verified USB field serialization, CRC, snapshot permissions and two simulated profiles. The rebuilt CLI listed a physical Meet SE 2 and read firmware 1.4.13.1 without applying settings. These harnesses are local build material.

The review excluded live streaming, camera writes, proprietary firmware, third-party library internals and dependency advisories.
