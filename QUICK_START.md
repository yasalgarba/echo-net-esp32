# Quick Start Guide — ECHO-Net v2

## 1. Prerequisites
- **Arduino IDE** (2.x recommended) with **esp32 by Espressif Systems** (`2.x` or `3.x`) installed.
- **Libraries** (via Library Manager): `Adafruit SSD1306`, `Adafruit GFX Library`, `DHT sensor library`, `Adafruit Unified Sensor`.
- **Power:** Regulated `5 V / 1 A` supply per node, plus a `470 uF` electrolytic capacitor across `5 V` and `GND` on the relay board.

## 2. Flash Each Node (`115200` baud)
1. **Center Node (`ESP32 Dev Module`, `NODE_ID = 1`):**
   - Open `firmware/ECHO_Center/ECHO_Center.ino`.
   - Select **ESP32 Dev Module**, set port, and click **Upload**.
2. **Relay Node (`AI Thinker ESP32-CAM`, `NODE_ID = 2`):**
   - Connect via USB-UART / `ESP32-CAM-MB` adapter, tie `GPIO0` to `GND`, and press reset if needed.
   - Select **AI Thinker ESP32-CAM**, click **Upload**, then disconnect `GPIO0` from `GND` and reset.
3. **Field Node (`ESP32-S3-CAM`, `NODE_ID = 3`):**
   - Open `firmware/ECHO_Field/ECHO_Field.ino`.
   - Select your ESP32-S3 board target (enable PSRAM if required by your board variant) and click **Upload**.

## 3. Log & Analyze a Run
```bash
python tools/logger.py COM5 data/exp_E2_2hop_run1.log
# Trigger test (e.g., type 'p' or press alert buttons), then press Ctrl+C
python tools/analyze.py data/exp_E2_2hop_run1.log results/
