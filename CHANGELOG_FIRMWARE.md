# CHANGELOG FIRMWARE — `Node_All_Sensors` (ESP32-S3 / v1.2.5)

> **Cập nhật:** 07/12/2026 · **Môi trường biên dịch:** ESP-IDF `v4.4.8-1-ga9d0f22193a` (`esp32s3`)  
> **Tài liệu kỹ thuật chi tiết:** [`FIRMWARE_HANDOFF.md`](./FIRMWARE_HANDOFF.md) · **Hướng phát triển sau:** [`HUONG_PHAT_TRIEN_SAU.md`](./HUONG_PHAT_TRIEN_SAU.md)

---

## Phiên bản `v1.2.5` (07/12/2026) — Đồng bộ PCB `Node1.PcbDoc`, N8R8 & OLED 1.3" SH1106

1. **Khớp cấu hình Flash cho kit `ESP32-S3-DevKitC-1 N8R8` (`sdkconfig`):**
   - Chuyển cấu hình Flash từ `16MB` sang **`8MB`** (`CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y`) khớp phần cứng N8R8 và bảng phân vùng `partitions.csv`.
2. **Hỗ trợ chuẩn màn hình OLED 1.3" `SH1106` & hiển thị trạng thái Wi-Fi/MQTT (`main/app_config.h`, `main/drv_i2c_sensors.c`, `main/main.c`):**
   - Thêm `#define OLED_DRIVER_SH1106 1` để tự động dịch cột hiển thị `0x02` cho panel 1.3" SH1106 (tránh nhiễu 2 cột mép phải).
   - Bổ sung `wifi_connected`, `mqtt_connected` vào `sensor_data_t`; dòng 1 trên OLED hiển thị trực quan `W:OK M:OK NORM/WARN/ALERT/STAFF`.
3. **Dọn sạch code thừa 4 kênh ADC ảo (`SO2/NO2/VOC/UPS`):**
   - Đối chiếu 28 net thực tế trong `Node1.PcbDoc` xác nhận mạch thật **không gắn cảm biến khí ADC và không nối chân đọc % pin UPS** (mạch UPS chạy tự động 100% bằng phần cứng qua `MOD_UPS_5V` + diode OR-ing `D_DC`/`D_BAT`).
   - Xóa bỏ `ENABLE_CONFLICTING_ADC1_GAS_UPS`, `ADC_CH_GAS_*`, `ADC_CH_UPS_BATTERY`, `SENSOR_MASK_GAS`, `drv_gas_sensors_read()`, `drv_ups_power_read()` khỏi `app_config.h`, `drv_adc_sensors.h/.c`, `ota_remote_cfg.h`, `mock_sensor.c`, `offline_storage.c`.
   - Thay 12 byte thừa trong `offline_record_64b_t` bằng `uint8_t reserved[12]` kèm `_Static_assert(sizeof(offline_record_64b_t) == 64)` để giữ nguyên định dạng lưu trữ `64 bytes`.
4. **Cập nhật tài liệu & đóng gói bàn giao:**
   - Cập nhật `HARDWARE_MAP.md` khớp 100% PCB `Node1.PcbDoc` + N8R8 + OLED 1.3".
   - Tạo `BAN_GIAO_CAP_NHAT_CHO_CHAU.md` và `HUONG_PHAT_TRIEN_SAU.md`; xóa các file tài liệu cũ lỗi thời.
5. **Kiểm chứng build (`idf.py build` & `idf.py size`):** `0` lỗi, `0` warning (`main.bin` = `0xe4d40` bytes, còn trống `55%` phân vùng app; IRAM `78,786` B [`21.7%`]; D/IRAM `34,117` B [`9.9%`]; Total image `945,057` B).

---

## Phiên bản `v1.2.4` (03/12/2026) — Tối ưu Bus I2C, Dual-Core SMP & Profiling

### A. Bảo vệ Shared I2C Bus & Tự phục hồi khi treo (`CRITICAL`)
- Thêm `s_i2c_mutex` (`xSemaphoreCreateMutex`, timeout `100ms`) bảo vệ toàn bộ giao tiếp `BH1750`, `SHT30`, `SCD40`, `OLED`.
- Thêm `i2c_recover_bus_locked()`: tự kích hoạt khi `ESP_ERR_TIMEOUT` xảy ra `>= 3` lần liên tiếp — phát tối đa `9` xung clock SCL + điều kiện STOP để giải phóng slave treo SDA rồi khởi động lại bus và BH1750/SCD40.

### B. Đồng bộ FreeRTOS Dual-Core SMP & Timing (`HIGH` / `MEDIUM`)
- **`main/audio_i2s.c` (`audio_dsp_task`):** Đưa vòng lặp lọc Biquad A-weighting & tính năng lượng ra ngoài `s_audio_mutex`; gọi `led_alert_update_level()` **sau khi** đã nhả `s_audio_mutex`.
- **`main/ota_remote_cfg.c` (`wifi_ota_task`):** Ghim task vào **Core 0 (`CORE_PROTOCOL`)** bằng `xTaskCreatePinnedToCore`.
- **`main/main.c` (`sensor_task`):** Dùng `vTaskDelayUntil(&last_wake_time, ...)` loại bỏ trôi chu kỳ.
- **`main/mock_sensor.c`:** Giảm tần suất làm mới OLED xuống mỗi `5` giây (`LUX_SAMPLE_PERIOD_SEC`).
- **`main/drv_adc_sensors.c`:** Bọc cửa sổ xung `280µs + 40µs` của Sharp GP2Y1014AU0F bằng `portENTER_CRITICAL` / `portEXIT_CRITICAL`.

### C. Công cụ Debug & Profiling (`ENABLE_PERF_PROFILING = 1`)
- Log định kỳ mỗi `30s` (`[PERF][sensor_task]`, `[PERF][publisher_task]`, `[PERF][audio_dsp_task]`, `[PERF][led_alert_task]`, `[PERF_SNS]`) kèm `uxTaskGetStackHighWaterMark()` và `esp_get_free_heap_size()`.
