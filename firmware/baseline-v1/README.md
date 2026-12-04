# baseline-v1

The earlier three-file firmware, kept as the **baseline for ablation experiments** (compare v1 and v2 on the same hardware).
Main differences from v2 (check the code for the full list):
- urgent packets are sent once (no 3-copy burst) and forwarded with a random 5-30 ms delay;
- the field node retries every ~3 s and gives up after 8 attempts;
- receipt and ACK are sent once;
- no beacon / HELLO / keep-alive, no cancel;
- the duplicate-suppression cache never expires (a rebooted board can have its first packets dropped as duplicates).
The pin assignments in these files are those of the previous board set (field on ESP32-CAM): adapt them before use.
