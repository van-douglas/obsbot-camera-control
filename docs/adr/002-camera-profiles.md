# ADR-002 — Shared Linux camera profiles

**Status** Accepted, 2026-12-15. Supersedes [ADR-001](001-application-architecture.md).

The desktop and CLI previously linked a proprietary device library even on the direct V4L2 path. Local installation retained development library search paths.

Both applications now consume the same camera profiles, YAML settings and Linux V4L2 backend. Model-specific features use verified UVC commands. GTK and GStreamer handle desktop presentation. The CLI can build independently of desktop libraries. The optional OBS module shares the backend and uses Qt for its direct USB image reader.

Cameras without a dedicated profile use driver controls. Restoring model-specific features requires documenting and verifying each control. The retired Qt settings file remains untouched.
