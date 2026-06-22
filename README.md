# Real-Time Embedded Video Pipeline

This branch is the hybrid BLE/Wi-Fi companion code line used as public reference for the cited switching work. It is intended to read as a parallel development branch rather than as an add-on to the dissertation benchmark implementation.

Canonical paths in this branch:
- `nRF_radio/`: nRF5340 + nRF7002 hybrid BLE/Wi-Fi firmware snapshot
- `receiver/`: minimal Python host receiver snapshot used with that firmware

The branch keeps the shared repository context, but the `nRF_radio` and receiver-side implementation have been replaced with the hybrid companion versions so the code history reads as a separate development purpose. Build output, IDE files, duplicate receiver scripts, and non-English duplicate filenames were intentionally left out.
