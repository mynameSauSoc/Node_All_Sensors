# FIRMWARE HANDOFF — NODE_ALL_SENSORS (ESP32-S3-DevKitC-1)

> **Giai đoạn:** Phase 4 — Build & Final Verification (Hoàn tất, sẵn sàng nạp mạch)  
> **Mục tiêu phần cứng:** ESP32-S3-DevKitC-1 (N8R8 — 8MB Flash, 8MB Octal PSRAM) / ESP-IDF v4.4.8

---

## 1. Current State & Hardware Map

### A. Sơ đồ chân GPIO & Giao tiếp Bus hiện tại
*(Tham chiếu từ `main/app_config.h` và `HARDWARE_MAP.md`)*

| Giao thức / Bus | Thiết bị / Cảm biến | Chân GPIO | Thông số / Địa chỉ / Kênh | Driver File |
| :--- | :--- | :--- | :--- | :--- |
| **I2C0 Master** | **BH1750** (Ánh sáng) | `GPIO 8` (SDA), `GPIO 9` (SCL) | `100 kHz`, Addr `0x23` | `main/drv_i2c_sensors.c` |
| **I2C0 Master** | **SHT30 / SHT31** (Nhiệt/Ẩm) | `GPIO 8` (SDA), `GPIO 9` (SCL) | `100 kHz`, Addr `0x44` | `main/drv_i2c_sensors.c` |
| **I2C0 Master** | **SCD40** (CO2 NDIR) | `GPIO 8` (SDA), `GPIO 9` (SCL) | `100 kHz`, Addr `0x62` | `main/drv_i2c_sensors.c` |
| **I2C0 Master** | **OLED SH1106/SSD1306** | `GPIO 8` (SDA), `GPIO 9` (SCL) | `100 kHz`, Addr `0x3C` / `0x3D` | `main/drv_i2c_sensors.c` |
| **I2S0 Rx (DMA)** | **Micro MEMS INMP441** | `GPIO 4` (SCK), `GPIO 5` (WS), `GPIO 6` (SD) | `16 kHz`, `32-bit` slot, `256` mẫu/khung | `main/audio_i2s.c` |
| **I2S1 Tx (DMA)** | **Amply MAX98357A + Loa** | `GPIO 15` (BCLK), `GPIO 16` (LRC), `GPIO 7` (DIN) | `16 kHz`, `16-bit` | `main/audio_i2s.c` |
| **ADC1 + GPIO** | **Sharp GP2Y1014AU0F** (PM2.5) | `GPIO 10` (LED Pulse), `GPIO 3` (`ADC1_CH2`) | Xung `280µs/320µs`, cầu phân áp `10k:20k` (`x1.5`) | `main/drv_adc_sensors.c` |
| **ADC1** | **Khí SO2, NO2, VOCs, Pin UPS** | `ADC1_CH3`, `CH4`, `CH5`, `CH6` (`GPIO 4–7` nếu map mặc định; cần kiểm tra trùng chân!) | `ADC_ATTEN_DB_12` (0–3.1V) | `main/drv_adc_sensors.c` |
| **LEDC PWM** | **3 LED Cảnh báo** (G/B/R) | `GPIO 1` (G), `GPIO 2` (B), `GPIO 42` (R) | PWM `5 kHz`, Active HIGH | `main/led_alert.c` |
| **USB-JTAG** | Console Log & Nạp Firmware | `GPIO 19` (D-), `GPIO 20` (D+) | Native USB-Serial/JTAG | Hệ thống |

### B. FreeRTOS Tasks & Đồng bộ hiện tại
| Tên Task | File:Dòng | Core Pinning | Priority | Stack (bytes/words) | Chức năng |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `audio_dsp_task` | `main/audio_i2s.c:284` | Core 1 (`CORE_APP_DSP`) | 6 | 6144 | Thu I2S0 DMA, lọc A-weighting IEC 61672-1, tính LAeq 1s |
| `led_alert_task` | `main/led_alert.c:420` | Core 1 (`CORE_APP_DSP`) | — | 3072 | Cập nhật FSM LED 50 Hz (20ms) |
| `sensor_task` | `main/main.c:446` | Core 1 (`CORE_APP_DSP`) | 5 | 4096 | Đọc cảm biến đa chu kỳ (`1s/5s/10s/30s`), đẩy `s_sensor_queue` |
| `publisher_task` | `main/main.c:447` | Core 0 (`CORE_PROTOCOL`) | 5 | 6144 | Nhận `s_sensor_queue`, đóng gói JSON gửi MQTT / lưu SPIFFS |
| `wifi_ota_task` | `main/ota_remote_cfg.c:195` | **Unpinned** (`xTaskCreate`) | 6 | 8192 | Kiểm tra & nạp firmware OTA qua HTTP/HTTPS |

---

## 2. Audit Findings (Bảng bắt bệnh)

| Mức độ | File:Dòng | Lỗi / Điểm nghẽn |
| :--- | :--- | :--- |
| **[CRITICAL]** | `main/drv_i2c_sensors.c:188-402` & `main/ota_remote_cfg.c:78-82` | **Thiếu Mutex bảo vệ Shared I2C Bus:** Bus I2C0 dùng chung cho 4 thiết bị (`BH1750`, `SHT30`, `SCD40`, `OLED`) nhưng không có `SemaphoreHandle_t` (`xSemaphoreCreateMutex`). Có nguy cơ xung đột bus khi `sensor_task` (Core 1) và `ota_remote_cfg` (`drv_i2c_probe_device`) hoặc task khác truy cập đồng thời. |
| **[CRITICAL]** | `main/app_config.h:165-168` & `main/drv_adc_sensors.c:50-53` | **Nguy cơ trùng chân GPIO trên kênh `ADC1_CH3..CH6`:** Trên ESP32-S3, `ADC1_CH3` là **GPIO 4**, `ADC1_CH4` là **GPIO 5**, `ADC1_CH5` là **GPIO 6**, `ADC1_CH6` là **GPIO 7**. Hiện tại `GPIO 4, 5, 6` đang dùng cho **Micro INMP441 (I2S0)** và `GPIO 7` đang dùng cho **Loa MAX98357A (I2S1)**! Nếu gọi `adc1_config_channel_atten` và `adc1_get_raw` trên các kênh này sẽ xung đột trực tiếp với I2S0/I2S1. |
| **[HIGH]** | `main/app_config.h:162` & `HARDWARE_MAP.md:37` | **Dùng Strapping Pin `GPIO 3` cho `ADC1_CH2` (Sharp PM2.5):** `GPIO 3` là Strapping pin (chọn nguồn JTAG) trên ESP32-S3. Cần kiểm tra điện áp cầu phân áp lúc boot để tránh ảnh hưởng trạng thái strapping. Ngoài ra, `sdkconfig` hiện cấu hình 16MB Flash và **chưa bật Octal PSRAM** cho bản **N8R8** (khi bật Octal PSRAM bắt buộc giữ trống `GPIO 33–37`). |
| **[HIGH]** | `main/audio_i2s.c:204-206`, `265`, `276-278` | **Xử lý Mutex không an toàn trong `audio_dsp_task`:** Gọi `xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(5))` nhưng **không kiểm tra giá trị trả về `pdTRUE`** trước khi ghi dữ liệu dùng chung và vẫn gọi `xSemaphoreGive()` ở dòng 277. Đồng thời giữ `s_audio_mutex` suốt cả vòng lặp lọc Biquad và gọi `led_alert_update_level()` (lấy thêm `s_led_mutex`) bên trong, gây rủi ro khóa chéo / tăng độ trễ. |
| **[MEDIUM]** | `main/main.c:217` & `main/drv_i2c_sensors.c:299, 335` | **Trôi chu kỳ (Cycle Drift) do `vTaskDelay`:** `sensor_task` dùng `vTaskDelay(pdMS_TO_TICKS(1000))` thay vì `vTaskDelayUntil()`, cộng dồn thời gian chờ I2C (`15ms` SHT30 + `3ms` SCD40 + OLED flush) khiến chu kỳ lấy mẫu bị trễ dần. |
| **[MEDIUM]** | `main/mock_sensor.c:138-140` | **Cập nhật OLED mỗi 1 giây:** `drv_oled_update(data)` đẩy toàn bộ framebuffer qua I2C 100 kHz mỗi 1 giây, gây chiếm dụng bus I2C không cần thiết và làm chậm `sensor_task`. |
| **[MEDIUM]** | `main/ota_remote_cfg.c:195` | **`wifi_ota_task` không ghim lõi (`xTaskCreate`):** Priority 6 (bằng `audio_dsp_task`) và không ghim Core 0, có thể bị scheduler chạy trên Core 1 gây gián đoạn luồng đọc cảm biến & DSP thời gian thực. |
| **[MEDIUM]** | `main/drv_adc_sensors.c:70-87` | **Xung kích Sharp PM2.5 (`ets_delay_us(280)`) không được bảo vệ khỏi preemption:** Nếu `audio_dsp_task` (Priority 6 > `sensor_task` Priority 5) ngắt ngang trong cửa sổ 280µs, thời điểm lấy mẫu ADC sẽ bị sai lệch so với đỉnh tán xạ bụi. |
| **[LOW]** | `main/drv_i2c_sensors.c:2`, `main/audio_i2s.c:5`, `main/drv_adc_sensors.c:3-4` | **API ESP-IDF v4.4 cũ & thiếu giám sát Stack:** Đang dùng `driver/i2c.h`, `driver/i2s.h`, `driver/adc.h` (cần lộ trình nâng cấp lên `i2c_master.h`, `i2s_std.h`, `adc_oneshot.h` cho ESP-IDF v5.x). Chưa có log `uxTaskGetStackHighWaterMark()` để theo dõi dự phòng stack. |

---

## 3. Proposed Optimization Plan

1. **Giải quyết ngay xung đột phần cứng ADC1 vs I2S (`CRITICAL`):**
   - Kiểm tra lại sơ đồ mạch thực tế cho 4 kênh `ADC_CH_GAS_SO2`, `NO2`, `VOC`, `UPS_BATTERY`: trên ESP32-S3 chỉ có `ADC1_CH0..CH9` (`GPIO 1..10`). Vì `GPIO 1, 2` (LED), `GPIO 3` (Sharp), `GPIO 4, 5, 6` (INMP441), `GPIO 7` (MAX98357A), `GPIO 8, 9` (I2C), `GPIO 10` (Sharp Pulse) đã kín hết 10 chân ADC1, cần **vô hiệu hóa/chuyển sang I2C ADC rời (vd: ADS1115)** hoặc điều chỉnh `sdkconfig`/pinmap nếu không cắm các module khí AFE/UPS trên PCB hiện tại.
2. **Bảo vệ Shared I2C Bus bằng Mutex & Bus Recovery (`CRITICAL`):**
   - Thêm `s_i2c_mutex = xSemaphoreCreateMutex()` trong `drv_i2c_sensors.c`, bọc mọi hàm `drv_i2c_probe_device`, `drv_bh1750_read_lux`, `drv_sht30_read_temp_rh`, `drv_scd40_read_measurement`, `drv_oled_update` với timeout `pdMS_TO_TICKS(100)`.
   - Bổ sung hàm phục hồi bus khi I2C bị treo (`ESP_ERR_TIMEOUT` liên tiếp).
3. **Sửa lỗi đồng bộ & Core Pinning (`HIGH` / `MEDIUM`):**
   - Trong `audio_dsp_task` (`audio_i2s.c`): Chỉ lock `s_audio_mutex` khi cập nhật biến snapshot/ring buffer (sau khi tính xong Biquad), kiểm tra `== pdTRUE` trước khi ghi và gọi `led_alert_update_level()` **sau khi** đã nhả `s_audio_mutex`.
   - Ghim `wifi_ota_task` về **Core 0 (`CORE_PROTOCOL`)** bằng `xTaskCreatePinnedToCore`.
   - Thay `vTaskDelay` trong `sensor_task` bằng `vTaskDelayUntil()` để giữ chu kỳ 1s chính xác tuyệt đối; giảm tần suất cập nhật OLED xuống mỗi `5s` hoặc chỉ khi giá trị thay đổi.
   - Bọc đoạn đo xung 320µs của Sharp GP2Y10 (`drv_adc_sensors.c`) bằng `portENTER_CRITICAL` / `portEXIT_CRITICAL` (hoặc điều chỉnh timing) để không bị preempt giữa 280µs.
4. **Cấu hình N8R8 & Chuẩn hóa ESP-IDF v5.x (theo yêu cầu dự án):**
   - Cập nhật `sdkconfig` khớp phần cứng **ESP32-S3-DevKitC-1 N8R8** (8MB Flash + 8MB Octal PSRAM) nếu chuyển sang bo mạch N8R8.
   - Bổ sung kiểm tra `uxTaskGetStackHighWaterMark(NULL)` định kỳ và xác nhận `idf.py build` sạch lỗi.

---

## 4. Gate Status & Next Action

- [x] **Phase 1: Audit Completed**
- [x] **Phase 2: Refactor Completed**
- [x] **Phase 3: Debug & Profiling Instrumented**
- [x] **Phase 4: Build Verified**

**Trạng thái sẵn sàng nạp mạch:**  
Firmware đã biên dịch sạch (`Project build complete`, `0` lỗi). Khi cắm mạch ESP32-S3 qua USB-JTAG, chạy lệnh sau để nạp và theo dõi log hiệu năng:
```powershell
idf.py -p COMx flash monitor
```
*(Thay `COMx` bằng cổng COM thực tế, ví dụ `COM3`. Sau khi thu log `[PERF]` / `PERF_SNS` xong, có thể đặt `ENABLE_PERF_PROFILING` về `0` trong `main/app_config.h` cho bản production.)*

---

## 6. Phase 3 — Profiling Instrumentation & Verification

| Thành phần | Chỉ số đo được | Chu kỳ log | File |
| :--- | :--- | :--- | :--- |
| **Cấu hình Profiling** | `ENABLE_PERF_PROFILING` (`1`), `PERF_LOG_PERIOD_SEC` (`30`) | — | `main/app_config.h` |
| **`sensor_task`** | `exec_us`, `max_exec_us`, `period_ms` (kiểm tra jitter `vTaskDelayUntil`), `HWM` (bytes), `free_heap`, `min_free_heap` | Mỗi `30s` | `main/main.c` |
| **`publisher_task`** | `HWM` (bytes), `pub_count` | Mỗi `6` gói tin | `main/main.c` |
| **`audio_dsp_task`** | `avg_frame` (µs/frame 16ms), `max_frame` (µs), `HWM` (bytes) | Mỗi `30s` | `main/audio_i2s.c` |
| **`led_alert_task`** | `HWM` (bytes) | Mỗi `30s` | `main/led_alert.c` |
| **Cảm biến & OLED** | `lux_us`, `oled_us`, `scd40_us`, `sht30_us`, `pm25_us` (`[PERF_SNS]`) | Mỗi `30s` | `main/mock_sensor.c` |

**Kiểm chứng biên dịch Phase 3:** `idf.py build` thành công với `0` lỗi (`main.bin` = `0xe4e50` bytes, còn trống `55%` phân vùng app).  
**Bước chạy đo thực tế khi cắm mạch ESP32-S3:**
1. Nạp & mở monitor: `idf.py -p COM3 flash monitor`
2. Quan sát các dòng `[PERF]` và `PERF_SNS` mỗi 30 giây; khi hoàn tất nghiệm thu sản xuất có thể đặt `ENABLE_PERF_PROFILING` về `0` trong `main/app_config.h`.

---

## 5. Changelog (Phase 2)

| File | Tóm tắt thay đổi |
| :--- | :--- |
| `main/app_config.h` | Thêm macro `ENABLE_CONFLICTING_ADC1_GAS_UPS` (mặc định `0`) để vô hiệu hóa các kênh `ADC1_CH3..CH6` (`GPIO 4..7`) đang trùng phần cứng với I2S0 (`INMP441`) và I2S1 (`MAX98357A`), kèm ghi chú chuyển sang I2C ADC rời (như ADS1115) khi gắn module Gas/UPS. |
| `main/drv_adc_sensors.c` | - Chỉ cấu hình `ADC1_CH2` (`GPIO 3` - Sharp PM2.5) khi `ENABLE_CONFLICTING_ADC1_GAS_UPS == 0`; `drv_gas_sensors_read()` và `drv_ups_power_read()` trả giá trị an toàn (`0.0f` / `AC 100%`) không đụng `GPIO 4..7`.<br>- Bọc cửa sổ xung kích `280µs + 40µs` của Sharp GP2Y1014AU0F bằng `portENTER_CRITICAL(&s_sharp_spinlock)` / `portEXIT_CRITICAL(&s_sharp_spinlock)` để tránh bị `audio_dsp_task` preempt giữa xung lấy mẫu. |
| `main/drv_i2c_sensors.c` | - Thêm `s_i2c_mutex` (`xSemaphoreCreateMutex`) với timeout `pdMS_TO_TICKS(100)` bảo vệ toàn bộ truy cập bus I2C (`drv_i2c_probe_device`, `drv_i2c_scan_bus`, `drv_bh1750_read_lux`, `drv_sht30_read_temp_rh`, `drv_sht30_set_heater`, `drv_scd40_read_measurement`, `drv_oled_update`).<br>- Thêm cơ chế `i2c_recover_bus_locked()`: tự động phát hiện `ESP_ERR_TIMEOUT` liên tiếp (>= 3 lần), gỡ driver, phát tối đa 9 xung SCL + điều kiện STOP để giải phóng slave treo SDA, rồi cài đặt lại bus và khởi động lại BH1750/SCD40. |
| `main/audio_i2s.c` | - Tách vòng lặp lọc Biquad A-weighting & tính toán năng lượng ra ngoài `s_audio_mutex`; chỉ khóa `s_audio_mutex` (kiểm tra `== pdTRUE`) khi cập nhật biến snapshot dùng chung (`s_snap_inst_db`, `s_snap_laeq_db`, `s_snap_peak_db`, `s_snap_tier2_flag`) và `s_audio_ring`.<br>- Đưa các lời gọi `led_alert_update_level()` ra **sau khi** đã nhả `s_audio_mutex` để tránh nguy cơ khóa chéo.<br>- Kiểm tra kết quả `xSemaphoreTake() == pdTRUE` trong `audio_i2s_get_snapshot()` trước khi `xSemaphoreGive()`. |
| `main/ota_remote_cfg.c` | Chuyển `wifi_ota_task` từ `xTaskCreate` (unpinned) sang `xTaskCreatePinnedToCore(..., CORE_PROTOCOL)` để ghim vào Core 0, không làm gián đoạn DSP/cảm biến trên Core 1. |
| `main/mock_sensor.c` | Đưa `drv_oled_update(data)` vào trong nhánh chu kỳ `LUX_SAMPLE_PERIOD_SEC` (mỗi 5 giây) thay vì cập nhật mỗi 1 giây, giảm tải cho bus I2C 100 kHz. |
| `main/main.c` | - Thay `vTaskDelay()` trong `sensor_task` bằng `vTaskDelayUntil(&last_wake_time, ...)` để loại bỏ trôi chu kỳ (cycle drift).<br>- Bổ sung log giám sát `uxTaskGetStackHighWaterMark(NULL)` mỗi 60 giây trong `sensor_task`. |

**Kiểm chứng biên dịch:** `idf.py build` (ESP-IDF v4.4.8) thành công với `0` lỗi (`main.bin` = `0xe4780` bytes, còn trống `55%` phân vùng app). *Lưu ý `sdkconfig` giữ nguyên `CONFIG_ESPTOOLPY_FLASHSIZE_DETECT=y` và chưa bật Octal PSRAM để tương thích an toàn cả phần cứng không có PSRAM cho tới khi chốt bo mạch N8R8 thực tế.*

---

## 7. Verification Result

- **Lệnh kiểm chứng:** `idf.py build` & `idf.py size` (ESP-IDF `v4.4.8-1-ga9d0f22193a`, target `esp32s3`)
- **Kết quả:** `Project build complete.` (`0` lỗi, `0` warning trong mã nguồn dự án)
- **Dung lượng Flash & RAM sử dụng:**
  - **App binary (`main.bin`):** `0xe4e50` bytes (`937,552` bytes) / phân vùng `0x200000` (2 MB) — còn trống `0x11b1b0` bytes (`55%` free)
  - **Bootloader (`bootloader.bin`):** `0x5180` bytes (`36%` free)
  - **Used static IRAM:** `78,786` bytes (`283,454` bytes remain, `21.7%` used)
  - **Used stat D/IRAM:** `34,117` bytes (`311,739` bytes remain, `9.9%` used — `.data`: `15,605` B, `.bss`: `18,512` B)
  - **Used Flash size:** `850,942` bytes (`.text`: `692,307` B, `.rodata`: `158,379` B) — Total image size: `945,333` bytes
