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

## Extended local audit of 21801d8 — 15 December 2026

The extended audit sheets in the [Excel register](SECURITY-AUDIT.xlsx) contain 24 test summaries, 37 diagnostics, six advisory matches and 144 linked packages. The original GCC and Clang checks still produced zero project warnings across all 13 translation units. The additional tools cover different issues.

### Local remediation and verification

The workbook preserves the original evidence. The disposition column records 26 cleared diagnostics and 11 makepkg metadata warnings verified in context.

| Area | Change and retest |
|---|---|
| Settings integrity | The original two-writer test lost section alpha. [Settings::write](../src/common/Settings.cpp#L160) now locks a stable sibling file, reloads the current YAML, applies the requested edit and saves atomically. Both sections survived. Two processes also saved 40 keys in one section. |
| CI | The [Arch container](../.github/workflows/build.yml#L59) uses a verified SHA-256 manifest digest. Refresh it when updating the build environment. Actionlint and offline Zizmor auditor mode passed locally. Hosted jobs remain untested. |
| Regression coverage | The [settings test](../tests/SettingsTest.cpp) passed ten consecutive Release runs and a separate ASan, UBSan and leak check. Both jobs now reject an empty suite. Default and packaged builds exclude the test. See [build instructions](BUILD.md#regression-tests). |
| Release hardening | Checksec and readelf confirmed full RELRO, stack canaries, non-executable stacks and no RPATH or RUNPATH for GTK, CLI and the OBS module. Both executables are PIE. Optimized GNU and Clang builds request level 3 fortification. Checksec recognized fortified calls only in GTK. Compiler flags alone cannot establish per-call coverage. |
| C++ | All 17 Cppcheck diagnostics cleared. The rescan modeled both GTK version branches and an empty OBS module declaration. GCC and Clang-Tidy reported no project warnings across 13 application translation units and the test. |
| Shell and packaging | Fixed eight diagnostics involving script output, an unused variable, directory checks and packaging. Standalone ShellCheck still reports 11 SC2034 warnings for metadata read by makepkg. Verified the values against `makepkg --printsrcinfo` and checked ShellCheck with a sourcing script that reads the fields. No rules were disabled. Staged packaging, install, uninstall, settings preservation and cleanup passed. |

The private `.lock` files remain beside the YAML files. Saves fail if another writer holds the lock for 250 ms or the latest file cannot be validated. The lock coordinates cooperating processes. External editors that ignore the lock can still race a save. A later edit of the same key wins. The loader rejects symlinked YAML files.

### Dependency and secret scans

Syft cataloged 144 installed Arch packages owning libraries resolved by the release builds, including indirect dependencies. This inventory excludes modules loaded on demand. Grype and arch-audit matched the same six Arch advisory groups across libxml2, libtiff, OpenJPEG and OpenSSL. They share advisory data. The matches lack fixed versions in that data and do not establish exposure in these builds. Trivy reported Arch as unsupported for this input.

#### Dependency exceptions reviewed 15 December 2026

All six matches are exceptions for the listed Arch Linux x86_64 builds. **No update is required for these 28 CVEs.** The installed versions came from `pacman -Q`. The stable versions came from Arch's live package API and the core and extra mirror databases. OpenSSL has a newer package available for routine maintenance.

| Arch advisory | Package | Installed | Arch stable | Evidence |
|---|---|---|---|---|
| [AVG-2765](https://security.archlinux.org/AVG-2765) | [openssl](https://archlinux.org/packages/core/x86_64/openssl/) | 4.1.0-1 | 4.1.1-1 | Both versions fall outside the [affected c_rehash ranges](https://openssl-library.org/news/vulnerabilities/index.html#CVE-2022-2068). |
| [AVG-2882](https://security.archlinux.org/AVG-2882) | [openssl](https://archlinux.org/packages/core/x86_64/openssl/) | 4.1.0-1 | 4.1.1-1 | [CVE-2025-4575](https://openssl-library.org/news/vulnerabilities-3.5/index.html#CVE-2025-4575) affects the 3.5.0 x509 command before 3.5.1. |
| [AVG-2850](https://security.archlinux.org/AVG-2850) | [openjpeg2](https://archlinux.org/packages/extra/x86_64/openjpeg2/) | 2.5.4-1 | 2.5.4-1 | v2.5.4 includes the [opj_decompress fix](https://github.com/uclouvain/openjpeg/commit/7bd884f8750892de4f50bf4642fcfbe7011c6bdf). |
| [AVG-2898](https://security.archlinux.org/AVG-2898) | [libxml2](https://archlinux.org/packages/core/x86_64/libxml2/) | 2.15.4-1 | 2.15.4-1 | v2.15.4 includes the [shell fix](https://github.com/GNOME/libxml2/commit/069bcda17d8194e9582c64dd4bc9dac99b015810) and fixes for all three Schematron CVEs. |
| [AVG-2721](https://security.archlinux.org/AVG-2721) | [libtiff](https://archlinux.org/packages/extra/x86_64/libtiff/) | 4.7.2-2 | 4.7.2-2 | Both upstream fixes are in v4.7.2. |
| [AVG-2842](https://security.archlinux.org/AVG-2842) | [libtiff](https://archlinux.org/packages/extra/x86_64/libtiff/) | 4.7.2-2 | 4.7.2-2 | v4.7.2 includes the upstream fixes for all 19 CVEs. |

The **CVE evidence** sheet in the [audit register](SECURITY-AUDIT.xlsx) links each CVE to its tracker record, Arch recipe and upstream evidence. For libtiff, libxml2 and OpenJPEG, review used `git merge-base --is-ancestor` to verify the fix commits in the release histories selected by Arch. OpenSSL review used the vendor's affected version ranges. This was a source and packaging review without binary exploit tests.

Keep the original scanner results visible. Reassess any new package build, changed CVE list or revised upstream advisory before extending an exception. These decisions cover only the CVEs and versions listed in the register.

#### Secret scans

Gitleaks reported no matches in the tracked export or the all-ref scan with merge diffs. It counted 175 scanned commits out of 179 reachable commits. This is limited to content the scanner processed.

### Runtime evidence and limits

- AddressSanitizer, UndefinedBehaviorSanitizer and leak checks passed the simulated CLI, USB, configuration, image and OBS decoder harnesses. GTK ran separately with leak detection disabled. Valgrind Memcheck reported zero errors and no lost allocations on the mock CLI. Memcheck and Helgrind used an isolated signed Arch glibc 2.44 runtime with matching debug symbols because host loader symbols were unavailable.
- Four workers completed 100,000 synthetic backend cycles. ThreadSanitizer and Helgrind reported no errors in that workload. Helgrind recorded 109 suppressed events. The native run held four descriptors and measured 5,544 KiB resident memory at both 50,000 and 100,000 cycles. This does not cover every GTK or OBS interleaving.
- Invalid responses, disconnects at four upload stages, recovery, replacement refusal, private permissions, malformed YAML, concurrent reads and an interrupted writer passed. Interrupted writes and stale writers are separate cases.
- Headless Wayland checks passed for camera switching, reconnect, presets, cancellation and focus release. The synthetic source lacks the physical source's device property and emitted corresponding GLib warnings. A separate test used generated video and memory-backed output. After resetting the buffer and waiting for startup on each run, all five stops closed the output descriptor and produced no further bytes in 120 ms.
- No IPv4 or IPv6 sockets appeared in the traced CLI and GTK paths. Local IPC and discovery opens of video nodes occurred. The physical status query returned Meet SE 2 firmware 1.4.13.1 and closed all 62 successful video-node opens. Independent desktop services, live camera streaming, physical writes, actual USB unplugging and external loopback consumers were outside this test.
