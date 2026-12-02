# CHANGELOG FIRMWARE — `Node_All_Sensors` (ESP32-S3 / v1.2.4)

> **Cập nhật:** 03/12/2026 · **Môi trường biên dịch:** ESP-IDF `v4.4.8-1-ga9d0f22193a` (`esp32s3`)  
> **Tài liệu kỹ thuật chi tiết:** [`FIRMWARE_HANDOFF.md`](./FIRMWARE_HANDOFF.md)

---

## 1. Tóm tắt các tối ưu hóa & sửa lỗi quan trọng

### A. Giải quyết xung đột phần cứng ADC1 vs I2S (`CRITICAL`)
- **Vấn đề:** Trên ESP32-S3, `ADC1_CH3..CH6` tương ứng `GPIO 4..7`, trùng trực tiếp với `I2S0` (`GPIO 4, 5, 6` — Micro INMP441) và `I2S1` (`GPIO 7` — Amply MAX98357A).
- **Khắc phục (`main/app_config.h`, `main/drv_adc_sensors.c`):**
  - Thêm macro `ENABLE_CONFLICTING_ADC1_GAS_UPS` (mặc định `0`) để vô hiệu hóa cấu hình/đọc `ADC1_CH3..CH6` khi dùng I2S; giữ lại `ADC1_CH2` (`GPIO 3`) cho cảm biến bụi Sharp GP2Y1014AU0F.
  - `drv_gas_sensors_read()` và `drv_ups_power_read()` trả giá trị an toàn (`0.0f` / `AC 100%`) khi chưa chuyển sang ADC I2C rời (như ADS1115).

### B. Bảo vệ Shared I2C Bus & Tự phục hồi khi treo (`CRITICAL`)
- **Vấn đề:** 4 ngoại vi I2C (`BH1750`, `SHT30`, `SCD40`, `OLED`) dùng chung bus `I2C0` (`GPIO 8/9`) nhưng chưa có Mutex bảo vệ và chưa có cơ chế phục hồi khi slave giữ SDA mức thấp.
- **Khắc phục (`main/drv_i2c_sensors.c`):**
  - Thêm `s_i2c_mutex` (`xSemaphoreCreateMutex`) với timeout `pdMS_TO_TICKS(100)` cho toàn bộ hàm giao tiếp I2C (`drv_i2c_probe_device`, `drv_i2c_scan_bus`, `drv_bh1750_read_lux`, `drv_sht30_read_temp_rh`, `drv_sht30_set_heater`, `drv_scd40_read_measurement`, `drv_oled_update`).
  - Thêm `i2c_recover_bus_locked()`: tự động kích hoạt khi `ESP_ERR_TIMEOUT` xảy ra `>= 3` lần liên tiếp — gỡ driver, phát tối đa `9` xung clock SCL + điều kiện STOP để giải phóng slave, cài đặt lại bus và khởi động lại BH1750/SCD40.

### C. Đồng bộ FreeRTOS Dual-Core SMP & Timing (`HIGH` / `MEDIUM`)
- **`main/audio_i2s.c` (`audio_dsp_task`):**
  - Đưa vòng lặp lọc Biquad A-weighting & tính năng lượng ra ngoài `s_audio_mutex`; chỉ khóa mutex trong thời gian ngắn khi cập nhật snapshot (`s_snap_*`) và `s_audio_ring`, kèm kiểm tra `== pdTRUE` trước khi `xSemaphoreGive()`.
  - Gọi `led_alert_update_level()` **sau khi** đã nhả `s_audio_mutex` để tránh khóa chéo với `s_led_mutex`.
- **`main/ota_remote_cfg.c` (`wifi_ota_task`):**
  - Chuyển từ `xTaskCreate()` sang `xTaskCreatePinnedToCore(..., CORE_PROTOCOL)` để ghim vào **Core 0**, không làm gián đoạn DSP/cảm biến trên Core 1.
- **`main/main.c` (`sensor_task`):**
  - Thay `vTaskDelay()` bằng `vTaskDelayUntil(&last_wake_time, ...)` để loại bỏ trôi chu kỳ (cycle drift).
- **`main/mock_sensor.c`:**
  - Chuyển `drv_oled_update(data)` vào nhánh chu kỳ `LUX_SAMPLE_PERIOD_SEC` (mỗi `5` giây thay vì `1` giây) để giảm tải bus I2C 100 kHz.
- **`main/drv_adc_sensors.c`:**
  - Bọc cửa sổ xung kích `280µs + 40µs` của Sharp GP2Y1014AU0F bằng `portENTER_CRITICAL` / `portEXIT_CRITICAL` để tránh bị `audio_dsp_task` (Priority 6) preempt giữa xung lấy mẫu.

---

## 2. Công cụ Debug & Profiling (`ENABLE_PERF_PROFILING = 1`)

- Thêm cấu hình `ENABLE_PERF_PROFILING` (`1`) và `PERF_LOG_PERIOD_SEC` (`30`) trong `main/app_config.h`.
- Tự động in log định kỳ mỗi `30` giây (hoặc mỗi `6` gói tin với `publisher_task`):
  - `[PERF][sensor_task]`: `exec_us`, `max_exec_us`, `period_ms`, `HWM` (bytes), `free_heap`, `min_free_heap`.
  - `[PERF][publisher_task]`: `HWM` (bytes), `pub_count`.
  - `[PERF][audio_dsp_task]`: `avg_frame`, `max_frame` (µs/khung 16ms), `HWM` (bytes).
  - `[PERF][led_alert_task]`: `HWM` (bytes).
  - `PERF_SNS`: thời gian đọc từng ngoại vi (`lux_us`, `oled_us`, `scd40_us`, `sht30_us`, `pm25_us`).

---

## 3. Kết quả kiểm chứng Build (`idf.py build` & `idf.py size`)

- **Trạng thái:** `Project build complete.` (`0` lỗi, `0` warning trong mã nguồn dự án)
- **App binary (`main.bin`):** `0xe4e50` bytes (`937,552` bytes) / phân vùng `0x200000` (2 MB) — còn trống `55%`
- **Static IRAM:** `78,786` bytes (`21.7%` used, còn `283,454` bytes)
- **Static D/IRAM:** `34,117` bytes (`9.9%` used, còn `311,739` bytes)
- **Used Flash size:** `850,942` bytes (Total image size: `945,333` bytes)

### Lệnh nạp & theo dõi thực tế
```powershell
idf.py -p COMx flash monitor
```
*(Thay `COMx` bằng cổng COM thực tế của ESP32-S3, ví dụ `COM3`.)*
