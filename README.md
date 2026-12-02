# HỆ THỐNG AIoT QUAN TRẮC MÔI TRƯỜNG & ÂM HỌC THƯ VIỆN TẠ QUANG BỬU (`Node_All_Sensors` — Firmware `v1.2.2`)

> **Firmware Nhúng ESP32-S3 (ESP-IDF v4.4.8 / FreeRTOS Dual-Core SMP)** · **Tương thích Backend `AIoTLibTQB` (`c7ba3f3`)**  
> *Đồ án Tốt nghiệp Kỹ sư — Trường Điện - Điện tử, Đại học Bách Khoa Hà Nội (HUST)*

---

## 1. Dành cho Châu: Tài liệu Cập nhật Backend Đồng bộ với Firmware `v1.2.2`

Toàn bộ phần phân tích chênh lệch và đoạn **`diff` copy-paste chi tiết** để cập nhật phía **Backend Spring Boot / Docker / Mosquitto / Simulator (`c7ba3f3`)** đồng bộ tối ưu với Firmware mới nằm tại:

👉 **[`DE_XUAT_CAP_NHAT_BACKEND_DONG_BO_FIRMWARE_GUI_CHAU.md`](./DE_XUAT_CAP_NHAT_BACKEND_DONG_BO_FIRMWARE_GUI_CHAU.md)**

### Tóm tắt 5 điểm cần cập nhật bên Backend (`AIoTLibTQB` @ `c7ba3f3`)

| STT | Mức độ | File Backend cần sửa | Nội dung cần chỉnh |
|---:|---|---|---|
| **1** | **BLOCKER** | `docker-compose.yml`, `mosquitto/docker-entrypoint.sh` | Đổi port MQTT `"127.0.0.1:1883:1883"` $\rightarrow$ `"1883:1883"` để ESP32-S3 thật kết nối được qua Wi-Fi LAN; thêm `Node_All_Sensors` vào danh sách `DEV_ID`; bổ sung `JAVA_OPTS` cho Virtual Thread Pool. |
| **2** | **BLOCKER** | `tools/iot-simulator/src/index.js` | Backend gửi `"command": "SET_LED_STATE"` (`DeviceCommandPayload.java`), nhưng Simulator lại đọc `cmd.action === 'SET_LED_STATE'` $\rightarrow$ sửa nhận `(cmd.command \|\| cmd.action \|\| cmd.cmd)`. |
| **3** | **MAJOR** | `TelemetryPayload.java`, `EnvironmentMetrics.java`, `TelemetrySanitizerService.java`, `MqttMessageDispatcherService.java`, `ComfortScoreService.java` | Bổ sung lại `co2` (`300–5000 ppm`) của cảm biến SCD40, cờ `is_replay` (không ghi đè `latestTelemetryCache` và không kích Alert giả khi Flash SPIFFS xả bù), cùng bộ lọc tắt đèn ban đêm cho Comfort Score. |
| **4** | **MAJOR** | `TelemetrySanitizerService.java` | Sửa `NoiseSlidingWindow` sang trung bình năng lượng logarit chuẩn IEC 61672-1 ($10 \log_{10}$) và bảo đảm `noisePeak >= noiseAvg` ở nhánh tương thích ngược. |
| **5** | **MAJOR** | `UserResponse.java`, `DeviceResponse.java`, `DeviceRegistrationResponse.java` | Thêm `@JsonProperty("isActive")` trên trường `boolean isActive` để sửa lỗi toàn bộ tài khoản (kể cả `admin`) bị hiển thị badge đỏ **"Đã khóa" / "Đã vô hiệu hóa"** trên UI. |

---

## 2. Firmware ESP32-S3 `v1.2.2` (`./main/`) — Clean Code & Kiến trúc 4 Tầng

Chi tiết kiến trúc, sơ đồ nhiệm vụ 2 nhân và hướng dẫn mở rộng dành cho sinh viên khóa sau được trình bày đầy đủ tại:

👉 **[`main/README.md`](./main/README.md)**

### Các nâng cấp đã hoàn thiện & biên dịch sạch (`0` lỗi, `0` cảnh báo)
1. **Điều khiển LED Lai 2 Tầng (`main/led_alert.h`, `main/led_alert.c`)**:
   - **Tầng 1 (Biên tự trị `< 20ms`)**: Đọc I2S DMA 16 kHz từ INMP441, lọc A-weighting IEC 61672-1, điều khiển 3 đèn LED (`GREEN_NORMAL`, `BLUE_WARNING`, `RED_ALERT` nháy `3 Hz` với Hysteresis `3 dB`).
   - **Tầng 2 (Đồng bộ Server `SET_LED_STATE`)**: Tiếp nhận lệnh JSON `{"command":"SET_LED_STATE","led_state":"NORMAL|WARN_PULSE|CRITICAL_BLINK|STAFF_DISPATCHED"}` từ Backend trên topic `devices/{hardwareId}/command`. Khi thủ thư bấm *"Nhận xử lý"* (`STAFF_DISPATCHED`), đèn chuyển sang **Cyan dịu** và tự **ngắt còi bíp**.
   - **Cơ chế Fail-safe**: Tự động trả quyền về FSM tại biên khi rớt Wi-Fi/MQTT, hết TTL `180s`, hoặc xuất hiện xung nổ đột ngột $\ge 85\text{ dBA}$ tại chỗ.
2. **Xác thực Mosquitto ACL `%u` & Web Captive Portal `192.168.4.1` (`main/ota_remote_cfg.h/.c`)**:
   - Mở rộng buffer NVS (`node_id[64]`, `mqtt_user[64]`, `mqtt_pass[64]`) đủ chứa API Key / Secret $\ge 32$ ký tự.
   - Bổ sung ô nhập **MQTT Username** và **MQTT Password** trên Web Portal AP `TQB_NODE_SETUP` (`http://192.168.4.1/`) và tự đồng bộ `mqtt_user = node_id` khi đổi `Hardware ID`.
3. **Đóng gói JSON thông minh & Kẹp ngưỡng vật lý `SANITIZER_*` (`main/app_config.h`, `main/main.c`, `main/offline_storage.c`, `main/drv_*.c`)**:
   - Gom toàn bộ cận vật lý khớp `TelemetrySanitizerService.java` vào `app_config.h` (`app_clampf()`, `NOISE [30..110 / 130]`, `PM [0..1000]`, `TEMP [0..60]`, `RH [0..100]`, `LUX [0..65535]`, `CO2 [300..5000]`).
   - Khi chạy phần cứng thật (`USE_MOCK_SENSOR_MODE = 0`), `build_telemetry_json()` chỉ gửi nhóm cảm biến có mặt trong `sensor_mask`, không gửi số giả.
   - Khi xả bù `is_replay: true` từ Flash SPIFFS 1MB, chỉ trừ bộ đếm sau khi `esp_mqtt_client_publish(...) >= 0`.

---

## 3. Cấu trúc Thư mục & Tài liệu Kỹ thuật

| Thành phần | Đường dẫn | Vai trò |
|---|---|---|
| **Tài liệu sửa Backend cho Châu** | [`DE_XUAT_CAP_NHAT_BACKEND_DONG_BO_FIRMWARE_GUI_CHAU.md`](./DE_XUAT_CAP_NHAT_BACKEND_DONG_BO_FIRMWARE_GUI_CHAU.md) | 5 mục chỉnh sửa kèm `diff` chi tiết |
| **Nhật ký tối ưu Firmware (`v1.2.4`)** | [`CHANGELOG_FIRMWARE.md`](./CHANGELOG_FIRMWARE.md) & [`FIRMWARE_HANDOFF.md`](./FIRMWARE_HANDOFF.md) | Chi tiết tối ưu ADC1/I2C Mutex, Dual-Core, Profiling & kết quả build |
| **Mã nguồn Firmware ESP32-S3** | [`main/`](./main/) & [`main/README.md`](./main/README.md) | Firmware 4 tầng, ESP-IDF v4.4.8 |
| **Cấu hình mẫu Wi-Fi / MQTT** | [`main/secrets.example.h`](./main/secrets.example.h) | Copy thành `main/secrets.h` khi build local |
| **Sơ đồ chân phần cứng (SSOT)** | [`HARDWARE_MAP.md`](./HARDWARE_MAP.md) | Pinout PCB Altium Designer 26 (0 DRC) |
| **Kiến trúc phần mềm hệ thống** | [`SOFTWARE_ARCH.md`](./SOFTWARE_ARCH.md) | Dual-Core FreeRTOS, MongoDB Hot/Cold, RBAC |
| **Báo cáo kỹ thuật đồng bộ** | [`BAO_CAO_TOI_UU_DONG_BO_FIRMWARE_SERVER.md`](./BAO_CAO_TOI_UU_DONG_BO_FIRMWARE_SERVER.md) | Tài liệu Markdown tham khảo |

---

## 4. Sơ đồ Chân Phần cứng Bo mạch Node 1 (Altium Designer 26)

| Chân ESP32-S3 | Thiết bị / Module ngoại vi | Chuẩn giao tiếp | Chức năng |
|---|---|---|---|
| **GPIO 1 / 2 / 42** | LED Xanh lá / Xanh dương / Đỏ | PWM 5 kHz (Active HIGH) | Đèn báo 2 tầng (Biên + Server Override) |
| **GPIO 8 / 9** | Shared I2C Bus (`SDA` / `SCL`) | I2C Master 100 kHz | BH1750 (`0x23`), SHT30 (`0x44`), SCD40 (`0x62`), OLED (`0x3C`) |
| **GPIO 4, 5, 6** | Micro MEMS INMP441 (`SCK, WS, SD`) | I2S0 DMA Rx (16 kHz) | Thu âm số 24-bit tính $L_{\text{Aeq}}$ & $L_{\text{peak}}$ |
| **GPIO 15, 16, 7** | Amply MAX98357A (`BCLK, LRC, DIN`) | I2S1 DMA Tx | Phát âm bíp cảnh báo ra Loa 1W |
| **GPIO 10 / GPIO 3** | Sharp GP2Y1014AU0F (`PULSE` / `ADC`) | GPIO + ADC1_CH2 (x1.5) | Đo bụi mịn PM2.5 qua cầu phân áp `10k:20k` |

---

## 5. Hướng dẫn Build & Nạp Firmware (ESP-IDF v4.4.8)

```powershell
# 1. (Tuỳ chọn) Copy main/secrets.example.h thành main/secrets.h để điền sẵn Wi-Fi & MQTT
Copy-Item main\secrets.example.h main\secrets.h

# 2. Biên dịch và nạp vào mạch ESP32-S3
idf.py build
idf.py -p COM3 flash monitor
```

> Nếu không tạo `main/secrets.h`, sau khi nạp firmware bạn chỉ cần bắt Wi-Fi AP **`TQB_NODE_SETUP`** (mật khẩu `TQB_Setup_2026`) và mở **`http://192.168.4.1/`** để cấu hình Wi-Fi, IP Mosquitto Broker, `Hardware ID`, `MQTT Username` và `MQTT Password`.
