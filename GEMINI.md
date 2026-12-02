# GEMINI.md - Hướng dẫn Agent Dự án Node_All_Sensors (ESP32-S3)

> **Tài liệu SSOT cần đọc trước khi sửa code:**
> - `.ai-rules`: Quy tắc tiết kiệm token & phân tách HW/SW.
> - `HARDWARE_MAP.md`: Sơ đồ chân GPIO, địa chỉ I2C, phân vùng nguồn.
> - `SOFTWARE_ARCH.md`: Kiến trúc 2 tầng, Dual-Core SMP, luồng dữ liệu MQTT & SPIFFS.
> - `.agent/rules/esp32s3-firmware-rules.md`: Luật viết firmware chuẩn ESP32-S3-DevKitC-1 N8R8.

## Skills Chuyên môn trong `.agent/skills/`
1. **`esp32s3-idf5-firmware`**: Chuẩn ESP-IDF v5.x, Xtensa LX7, bảo vệ chân N8R8 (Flash/Octal PSRAM/Strapping), quản lý bộ nhớ `heap_caps_malloc` (DMA/SPIRAM) và chuẩn `Node_All_Sensors`.
2. **`freertos-dualcore-s3`**: Ghim lõi Core 0 (Protocol/Wi-Fi/MQTT) vs Core 1 (Sensors/DSP), Mutex/Queue/EventGroup, ISR safety, Watchdog & `uxTaskGetStackHighWaterMark`.
3. **`sensor-bus-drivers`**: Quản lý I2C Master dùng chung (Mutex + Bus Recovery), SPI DMA, ADC1, và quy trình thêm cảm biến mới.

## Lưu ý Kỹ thuật Hiện hành của Codebase
- Codebase hiện tại đang dùng một số API của ESP-IDF v4.4 (`driver/i2c.h`, `driver/i2s.h`, `driver/adc.h`) và `sdkconfig` cấu hình 16MB Flash (chưa bật Octal PSRAM). Khi chuyển sang phần cứng **ESP32-S3-DevKitC-1 N8R8** và **ESP-IDF v5.x**, ưu tiên dùng API mới (`driver/i2c_master.h`, `driver/i2s_std.h`, `esp_adc/adc_oneshot.h`) cho module mới hoặc khi refactor, đồng thời đảm bảo tương thích với `idf.py build` của môi trường hiện tại.
