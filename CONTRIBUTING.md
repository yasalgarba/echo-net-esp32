# Contributing to ECHO-Net v2

Contributions, bug reports, hardware verification notes, and experiment logs are welcome.

## How to Submit an Issue
1. Check existing issues and `docs/` before opening a new one.
2. Include:
   - **Board & Role:** Center (ESP32-Dev), Relay (ESP32-CAM), or Field (ESP32-S3-CAM)
   - **Arduino ESP32 Core Version:** e.g., `2.x` or `3.x`
   - **Configuration Flags:** `NODE_ID`, `EMULATE_LINE`, `USE_MAC_ALLOWLIST`, `LOG_PACKETS`
   - **Steps to Reproduce & Serial Log:** Paste relevant `TX`/`RX`/`ALERT`/`DELIVERED`/`FAILED` lines from `tools/logger.py`.

## How to Submit a Pull Request (PR)
1. Fork the repository and create a feature or fix branch from `main` (e.g., `git checkout -b fix/relay-retry-window`).
2. Keep changes scoped to one feature, bug fix, or documentation update.
3. Verify compilation for all target boards (`ECHO_Center`, `ECHO_Relay`, `ECHO_Field`, and test sketches) and run `python tools/analyze.py` on any sample log updates.
4. Ensure build artifacts (`.bin`, `.hex`, `build/`) are not committed.
5. Open a PR describing what changed, why, and how it was tested.
