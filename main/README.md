# Cẩm Nang Kiến Trúc & Phát Triển Firmware ESP32-S3 (`AIoTLibTQB — Node 1`)

> Tài liệu hướng dẫn dành cho sinh viên / kỹ sư khóa sau kế thừa và phát triển tiếp Firmware cho trạm quan trắc môi trường & âm học Thư viện Tạ Quang Bửu (ESP32-S3, ESP-IDF v4.4.8, FreeRTOS).

---

## 1. Kiến Trúc Phân Tầng (4 Tầng Rõ Rệt)

```text
main/
├── [Tầng 1 - Config & SSOT]
│   ├── app_config.h         # Toàn bộ sơ đồ chân GPIO, hằng số thời gian, ngưỡng Sanitizer, helper app_clampf()
│   └── secrets.example.h    # Mẫu tạo main/secrets.h (Wi-Fi & MQTT credentials local, không push Git)
│
├── [Tầng 2 - Hardware Drivers]
│   ├── audio_i2s.h / .c     # I2S0 Rx (INMP441 16kHz, lọc A-weighting IEC 61672-1) + I2S1 Tx (MAX98357A Loa 1W)
│   ├── led_alert.h / .c     # PWM 3 màu (50Hz) lai 2 tầng: Tầng 1 biên tự trị + Tầng 2 lệnh SET_LED_STATE từ Server
│   ├── drv_i2c_sensors.h/.c # Shared I2C Bus (100kHz): BH1750 (0x23), SHT30 (0x44), SCD40 (0x62), OLED 1.3" SH1106 (0x3C)
│   └── drv_adc_sensors.h/.c # ADC1_CH2: Bụi Sharp GP2Y1014AU0F (xung 280us/320us + cầu phân áp 10k:20k x1.5)
│
├── [Tầng 3 - System Services]
│   ├── ota_remote_cfg.h / .c# Flash NVS, I2C Plug-and-Play scan, lệnh MQTT, HTTP OTA, Web Portal 192.168.4.1
│   ├── offline_storage.h/.c # Bộ đệm nhị phân 64-byte trên SPIFFS 1MB (~14.680 bản ghi), xả bù Replay qua MQTT
│   └── mock_sensor.h / .c   # Điều phối đọc cảm biến đa tốc độ (1s / 5s / 10s / 30s) hoặc giả lập Gaussian
│
└── [Tầng 4 - Application & FreeRTOS]
    └── main.c               # app_main, Dual-Core SMP task pinning, đóng gói JSON theo sensor_mask, Wi-Fi/MQTT
```

### Phân Bổ 2 Nhân ESP32-S3 (Dual-Core SMP)

| Nhân CPU | Tên Task / Ngăn xếp | Priority | Nhiệm vụ |
|---|---|---:|---|
| **Core 1** (`CORE_APP_DSP`) | `audio_dsp_task` | `6` | Đọc I2S DMA 16ms/khung, lọc A-weighting 3 tầng Biquad, tính $L_{\text{Aeq},1\text{s}}$ & $L_{\text{peak}}$ |
| **Core 1** (`CORE_APP_DSP`) | `sensor_task` | `5` | Đọc I2C/ADC đa chu kỳ (1s/5s/10s/30s) và đẩy `sensor_data_t` vào `s_sensor_queue` |
| **Core 1** (`CORE_APP_DSP`) | `led_alert_task` | `4` | Cập nhật PWM 3 đèn LED mỗi 20ms (3 Hz khi `RED_ALERT`, Cyan thở khi `STAFF_DISPATCHED`) |
| **Core 0** (`CORE_PROTOCOL`) | `publisher_task` | `5` | Nhận từ `s_sensor_queue`, tạo JSON theo `sensor_mask`, gửi MQTT QoS 1 hoặc lưu SPIFFS |
| **Core 0** (`CORE_PROTOCOL`) | Wi-Fi / LWIP / MQTT / HTTPD | Hệ thống | Xử lý kết nối mạng & Web Captive Portal `http://192.168.4.1/` |

---

## 2. Hợp Đồng Giao Tiếp Với Backend (`AIoTLibTQB`)

1. **Xác thực Mosquitto (`allow_anonymous false` + ACL `%u`)**:
   - Broker yêu cầu `mqtt_user` **phải trùng** với `hardware_id` (vd: `Node_All_Sensors` hoặc `ESP32_ROOM_101`).
   - Mật khẩu mặc định dev trong `app_config.h` là `"CHANGE_ME_LOCAL_DEV_DEVICE"` (khớp `MQTT_DEVICE_PASSWORD` trong `.env` của Server).
2. **Topics MQTT**:
   - Publish Telemetry (QoS 1): `devices/{hardwareId}/telemetry`
   - Publish Online / LWT Offline (QoS 1): `devices/{hardwareId}/status`
   - Subscribe Lệnh từ Server (QoS 1): `devices/{hardwareId}/command`
3. **Lệnh LED 2 Tầng chiều xuống (`devices/{hardwareId}/command`)**:
   ```json
   {
     "command": "SET_LED_STATE",
     "hardware_id": "Node_All_Sensors",
     "led_state": "NORMAL | WARN_PULSE | CRITICAL_BLINK | STAFF_DISPATCHED",
     "reason": "STAFF_CLAIMED_ALERT"
   }
   ```
   - Khi nhận `STAFF_DISPATCHED`, đèn chuyển màu **Cyan dịu** (Xanh lá + Xanh dương) và **tắt còi loa** để không làm phiền bạn đọc trong lúc thủ thư đi tới.
   - Nếu mất Wi-Fi/MQTT hoặc quá TTL `180s` (`SERVER_LED_OVERRIDE_TTL_SEC`) hoặc có xung ồn đột ngột $\ge 85\text{ dBA}$, mạch tự trả quyền về FSM tại biên (Fail-safe).
4. **Giới hạn Vật lý Sanitizer**:
   - Toàn bộ giá trị gửi lên Server được kẹp qua `app_clampf()` theo các hằng số `SANITIZER_*` trong `app_config.h`:
     - `noise` / `noise_avg`: `[30.0, 110.0]` dBA (`noise_peak`: `[noise_avg, 130.0]`)
     - `pm1_0`, `pm2_5`, `pm4_0`, `pm10`: `[0.0, 1000.0]` µg/m³
     - `temperature`: `[0.0, 60.0]` °C · `humidity`: `[0.0, 100.0]` %RH · `lux`: `[0.0, 65535.0]` · `co2`: `[300, 5000]` ppm.
   - Khi chạy phần cứng thật (`USE_MOCK_SENSOR_MODE = 0`), cảm biến nào không cắm sẽ bị tắt bit trong `sensor_mask` và `build_telemetry_json()` sẽ tự động **bỏ qua key JSON** đó thay vì gửi số giả.

---

## 3. Hướng Dẫn Nhanh Cho Khóa Sau Khi Phát Triển Tiếp

### A. Cấu hình Wi-Fi & MQTT không cần sửa code
1. Cấp nguồn ESP32-S3 → dùng điện thoại/laptop bắt Wi-Fi AP tên **`TQB_NODE_SETUP`** (mật khẩu mặc định `TQB_Setup_2026`).
2. Mở trình duyệt truy cập **`http://192.168.4.1/`**.
3. Nhập SSID Wi-Fi, IP Mosquitto Broker (`mqtt://<IP_LAN_SERVER>:1883`), `Hardware ID`, `MQTT Username` (= `Hardware ID`), `MQTT Password` và chọn chế độ phần cứng thật/mô phỏng → Nhấn **Lưu Cấu Hình & Kết Nối Lại**.

### B. Muốn đổi chân GPIO hoặc ngưỡng cảnh báo
- Chỉ cần sửa tập trung trong **`main/app_config.h`** (Mục 3 cho Pinout, Mục 5 cho Ngưỡng âm học/vi khí hậu). Không sửa rải rác trong file `.c`.

### C. Muốn thêm một cảm biến mới (ví dụ cảm biến I2C mới)
1. Khai báo địa chỉ I2C và bit mask mới (`SENSOR_MASK_...`) trong `app_config.h` và `ota_remote_cfg.h`.
2. Thêm hàm khởi tạo/đọc vào `drv_i2c_sensors.c` (kèm kẹp ngưỡng vật lý bằng `app_clampf()`).
3. Gọi hàm đọc theo chu kỳ phù hợp (5s/10s/30s) trong `mock_sensor_update_multirate()` (`mock_sensor.c`).
4. Cập nhật `build_telemetry_json()` trong `main.c` và `offline_record_64b_t` (nếu cần lưu offline).

### D. Lệnh Build & Nạp Firmware (ESP-IDF v4.4.8)
```powershell
# Mở ESP-IDF PowerShell / CMD tại thư mục d:\esp\Node_All_Sensors
idf.py build
idf.py -p COM3 flash monitor
```
