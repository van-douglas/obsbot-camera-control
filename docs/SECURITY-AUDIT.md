# Source security review of cadb5ab

Reviewed the GTK application, CLI, shared camera profiles and transport, and optional OBS Studio source. Also inspected local build and install scripts, the USB rule and the virtual camera service. The default applications no longer use the vendor SDK. The retired Qt application is outside this revision.

The priorities below reflect impact and prerequisites. No high or critical issue was confirmed. This review does not establish that the software is free of vulnerabilities.

[Open the Excel audit register](SECURITY-AUDIT.xlsx) for the original and current line numbers, diagnostics, source excerpts, rule links and review guidance. The register uses [SARIF 2.1.0](https://docs.oasis-open.org/sarif/sarif/v2.1.0/os/sarif-v2.1.0-os.html) fields where applicable. Both scans produced 110 occurrences of 108 distinct project warnings. Two header diagnostics appeared twice. The two privacy issues came from manual review and their fixes did not change the diagnostic count.

## Fixed after the baseline review

### F01. Snapshot permissions — medium on shared systems

The baseline test with umask 0022 produced a 0755 folder and a 0644 PNG. Other local users could read the image if parent permissions allowed access. [Snapshot saving](../src/gtk/CameraPreview.cpp#L62) now requests 0700 for new directories and creates each file exclusively with private permissions. Existing snapshots and directories keep their original permissions.

A synthetic PNG test verified 0600 files and 0700 new directories with umasks 0000, 0022 and 0077. Saving inside an existing 0755 directory still produced a 0600 PNG. Existing names and symlinks were rejected without changing their targets.

### F02. Shared camera privacy settings — medium with identical cameras

The [Meet SE 2 profile](../src/common/MeetSe2Profile.cpp#L125) now treats the sleep microphone and [status light](../src/common/MeetSe2Profile.cpp#L140) as transient. Both applications ignore the old model-wide values during restore. Direct actions still target the selected camera. No migration or rewrite of existing settings is required.

Two separate simulated profiles using the same saved values skipped privacy writes during both restore and preset recall. HDR still applied. The test exercised shared profile logic without connecting two physical units.

## Open findings

### F03. Validate frame layout before copying snapshots — conditional memory safety risk

Clang flagged [CameraPreview.cpp line 101](../src/gtk/CameraPreview.cpp#L101). The signed stride and height multiply before conversion to the byte count. The copy assumes contiguous forward rows, including padding after the final visible row. The normal pipeline requests packed BGRA and maps the frame successfully before use. No invalid read was observed. The risk depends on the mapped layout and dimensions.

Check the mapped format, dimensions, row offsets and available span. Use checked size arithmetic and copy visible row bytes into owned storage, rejecting unsupported layouts. Test ordinary, padded and unsupported layouts with synthetic frames. See the [GStreamer frame mapping API](https://gstreamer.freedesktop.org/documentation/video/video-frame.html).

### F04. Limit resource use during loading — low, availability

[Settings.cpp](../src/common/Settings.cpp#L49) loads the whole file and constructs the YAML document before validating its structure. The files are local to the user. [SleepBackground.cpp](../src/gtk/SleepBackground.cpp#L20) requests scaled output but has no input byte budget. [MeetSe2Preview.cpp](../src/obs/MeetSe2Preview.cpp#L239) bounds compressed frames to 4 MiB and checks dimensions after JPEG decoding. Library limits may also apply. No resource exhaustion was demonstrated.

Bound configuration reads and section counts. Apply separate size and pixel budgets to selected files and camera JPEGs before full decode where supported. Check allocation failures and preserve the last valid settings. Test ordinary files and clean rejection at the chosen limits.

### F05. Anchor build cleanup to the checkout — low, local data integrity

[build.sh](../build.sh#L303) uses a relative build directory for cleanup. Invoking the script from another working directory can target an unrelated build tree. The stale-cache path at line 213 has the same dependency. The local installer already changes to the script directory.

Resolve the project root once from the script location and restrict cleanup to its generated directory. Verify from a separate temporary directory with a sentinel file. No destructive cleanup test was run.

## Tool results and scope

- Clang-Tidy and Clang Static Analyzer 23.1.5 covered all 13 C++ translation units using the CMake compilation database with the optional OBS target enabled. The checks were `-*,clang-analyzer-*,bugprone-*,cert-*,concurrency-*`. The audit copy of the database omitted the GCC-only `-mno-direct-extern-access` flag for Clang compatibility. There were 67 distinct project warning lines, mostly signed bit operations, conversions and parameter ordering.
- GCC 16.2.1 with `-fanalyzer -Wall -Wextra -Wformat=2 -Wshadow=local -Wconversion -Wsign-conversion -Wnull-dereference` covered all 13 units. Of 41 distinct project warning lines, five were analyzer diagnostics. The rest were conversions and shadowing. The counts overlap across tools.
- GCC flagged ownership, null and initialization paths in [GTK activation](../src/gtk/main.cpp#L10), [upload callbacks](../src/gtk/SleepBackground.cpp#L46) and the [upload closure](../src/common/MeetSe2Profile.cpp#L174). The callbacks transfer ownership through GLib destroy handlers and a unique pointer. The closure captures initialized strings. These diagnostics did not establish a leak or uninitialized read. GTK upload cancellation and window teardown still merit runtime tests.
- AddressSanitizer, UndefinedBehaviorSanitizer and LeakSanitizer passed the local mock CLI and shared backend harness. It exercised device selection, YAML persistence, presets, interactive commands and rejection of invalid values. LeakSanitizer required a separate run outside the sandbox. This harness is local build material and is not in the repository.
- Positive controls include private configuration creation modes, validation of numeric settings against feature capabilities, transient restart controls, USB identity checks in the OBS reader and explicit loopback output selection.

This was a source review with targeted local tests. It did not exercise live camera writes, GTK or OBS streaming under sanitizers, third-party decoder internals, firmware, historical commits or installed dependency advisories.
