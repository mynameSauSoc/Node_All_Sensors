# BÀN GIAO CẬP NHẬT BACKEND / FRONTEND / DOCKER CHO CHÂU

> **Ngày cập nhật:** 07/12/2026  
> **Đối chiếu repo:** `tranchau07/AIoTLibTQB` tại `origin/main` (`09c5045`), `origin/chore/oracle-free-deploy` (`0429646`), `origin/fix/rbac-zone-hardening` (`cc69090`)  
> **Đồng bộ với Firmware:** `Node_All_Sensors` `v1.2.5` (ESP32-S3 N8R8, OLED 1.3" SH1106, PCB `Node1.PcbDoc` 100% khớp chân)  
> **Mục tiêu lắp đặt thực tế:** Server chạy mạng **LAN nội bộ tại trường** (và bản Cloud để demo).

---

## 1. Các hạng mục BẮT BUỘC sửa phía Server (`AIoTLibTQB`) để mạch thật chạy thông

| STT | Mức độ | File chịu ảnh hưởng | Vấn đề hiện tại trên `origin/main` (`09c5045`) & Cách xử lý |
|---:|---|---|---|
| **1** | **BLOCKER** | `docker-compose.yml:96`, `docker-compose.yml:83`, `mosquitto/config/acl.conf` | **Mở cổng MQTT cho mạng LAN & đồng bộ `DEV_ID`:**<br>- Đổi `"127.0.0.1:1883:1883"` $\rightarrow$ **`"1883:1883"`** (nếu không, mạch ESP32-S3 từ ngoài LAN/Internet sẽ bị từ chối TCP port `1883`).<br>- Thống nhất tài khoản thiết bị: hoặc dùng sẵn `DEV_ID` đang có (`ESP32S3_ZONE_A_001`, `ESP32_ROOM_101`...), hoặc thêm tài khoản onboarding chung (`Node_All_Sensors` với quyền `devices/+/telemetry`, `status`, `audio-event`, `command` trong `acl.conf` và `DEV_ID`). |
| **2** | **BLOCKER** | `tools/iot-simulator/src/index.js:123` | **Sửa lệch key JSON lệnh LED 2 tầng:**<br>Backend gửi `"command": "SET_LED_STATE"` (`DeviceCommandPayload.java`), nhưng Simulator lại đọc `cmd.action === 'SET_LED_STATE'`. Sửa thành:<br>`const cmdName = cmd?.command || cmd?.action || cmd?.cmd;` |
| **3** | **MAJOR** | `TelemetryPayload.java`, `EnvironmentMetrics.java`, `TelemetrySanitizerService.java`, `frontend/src/app/kiosk/page.tsx:73-80` | **Bổ sung nhận, lưu và hiển thị `co2` (ppm) từ cảm biến SCD40:**<br>Hiện tại trên `origin/main` (`09c5045`), `git grep -i co2` không có trường `co2` trong `TelemetryPayload` lẫn `KIOSK_LAYERS`. Mạch thật có gắn cảm biến CO2 Sensirion SCD40 (`0x62`, gửi `data.environment.co2` trong dải `300..5000 ppm`), cần đảm bảo đã merge & push code nhận + hiển thị `co2` lên GitHub. |
| **4** | **MAJOR** | `MqttMessageDispatcherService.java:293-304` | **Chặn gói xả bù lịch sử `is_replay: true` ghi đè màn hình Live:**<br>Khi rớt Wi-Fi, ESP32-S3 lưu đệm SPIFFS rồi xả bù kèm `"is_replay": true`. Hiện tại `MqttMessageDispatcherService` vẫn ghi đè gói replay vào `latestTelemetryCache`, làm số liệu Live trên Web nhảy lùi về quá khứ. Cần bỏ qua `latestTelemetryCache.putRoomTelemetry(...)` và bỏ qua tạo Alert mới khi `Boolean.TRUE.equals(payload.getIsReplay())`. |
| **5** | **INFO / SYNC** | Backend & Frontend hiển thị UPS | **Thỏa thuận mới về khối `"ups"` (Pin Li-ion 18650):**<br>Trên PCB `Node1.PcbDoc` đã in, mạch `MOD_UPS_5V` + pin 18650 chuyển nguồn OR-ing tự động 100% bằng phần cứng, **không có IC/chân ADC đo % pin về ESP32-S3** (đã đưa vào hướng phát triển sau). Firmware hiện gửi mặc định `"ups":{"power_mode":1,"battery_pct":100}`. Backend/Frontend **tạm không hiển thị `% pin` như số đo thực** (có thể ẩn hoặc hiện *"UPS phần cứng / Không giám sát % pin"*). |

---

## 2. Cấu hình triển khai Mạng LAN tại trường & Đồng bộ nhánh GitHub

1. **Hợp nhất nhánh trên GitHub (`tranchau07/AIoTLibTQB`):**
   - Hiện `main` (`09c5045`), `chore/oracle-free-deploy` (`0429646`), và `fix/rbac-zone-hardening` (`cc69090`) đang tách rời nhau. Cần merge `fix/rbac-zone-hardening` và `chore/oracle-free-deploy` vào `main` để bản chạy thật có đủ RBAC/STOMP zone isolation.
2. **Khi chạy thật ở thư viện bằng mạng LAN:**
   - Khuyến nghị dùng 1 Router Wi-Fi cục bộ nối LAN với máy chủ Docker (đặt IP LAN tĩnh, mở port `1883`, `8080`, `3000` trên Firewall) thay vì đi qua Wi-Fi công cộng trường (thường có AP Isolation / Captive Portal).
   - Build Frontend LAN với `NEXT_PUBLIC_API_BASE_URL=http://<IP_LAN_SERVER>:8080/api/v1` và `NEXT_PUBLIC_WS_URL=ws://<IP_LAN_SERVER>:8080/ws-aiot` để máy thủ thư & màn hình Kiosk khác trong LAN truy cập được.
3. **Thống nhất ngưỡng test tích hợp:**
   - Firmware giữ ngưỡng `NOISE_LIMIT_ALERT_DB = 65.0` dBA và `NOISE_PEAK_INSTANT_DB = 85.0` dBA khớp với `RoomThresholdConfig` (`STUDY_ROOM`) để test tích hợp đồng bộ 2 tầng. Việc hiệu chuẩn micro & tách ngưỡng riêng từng loại phòng sẽ thực hiện sau khi lắp đặt đo thực địa (xem `HUONG_PHAT_TRIEN_SAU.md`).
4. **Tối ưu hiệu năng Frontend (khuyến nghị thêm):**
   - Tách đồng hồ `setInterval(..., 1000)` ra component `<KioskClock />` riêng trong `frontend/src/app/kiosk/page.tsx` để tránh re-render toàn trang Kiosk mỗi giây.

---

## 3. Hợp đồng JSON chuẩn Firmware `v1.2.5` gửi lên Server

- **Topic Telemetry (QoS 1, chu kỳ 5 giây hoặc ngay lập tức khi có cảnh báo):** `devices/{hardwareId}/telemetry`
  ```json
  {
    "hardware_id": "Node_All_Sensors",
    "timestamp": 1765065600000,
    "wifi_rssi": -55,
    "data": {
      "acoustics": { "noise": 42.1, "noise_avg": 41.8, "noise_peak": 46.2 },
      "air_quality": { "pm1_0": 7.4, "pm2_5": 13.5, "pm4_0": 15.5, "pm10": 18.2 },
      "environment": { "temperature": 24.8, "humidity": 54.0, "lux": 465.0, "co2": 580 }
    },
    "ups": { "power_mode": 1, "battery_pct": 100 }
  }
  ```
- **Topic Command chiều xuống (Backend $\rightarrow$ Node):** `devices/{hardwareId}/command`
  ```json
  {
    "command": "SET_LED_STATE",
    "hardware_id": "Node_All_Sensors",
    "led_state": "NORMAL | WARN_PULSE | CRITICAL_BLINK | STAFF_DISPATCHED",
    "reason": "STAFF_CLAIMED_ALERT"
  }
  ```
