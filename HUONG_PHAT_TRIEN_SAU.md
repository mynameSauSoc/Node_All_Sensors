# HƯỚNG PHÁT TRIỂN TIẾP THEO (ROADMAP SAU PHIÊN BẢN v1.2.5)

> **Tài liệu lưu trữ định hướng nâng cấp phần cứng, firmware và vận hành sau khi hoàn tất tích hợp mạch thật `Node 1` (`v1.2.5`) với hệ thống `AIoTLibTQB`.**

---

## 1. Giám sát dung lượng Pin Li-ion 18650 & Trạng thái Mất điện lưới (Hardware + Firmware + Web)

- **Hiện trạng (`v1.2.5`):** Bo mạch PCB Rev 1 đã tích hợp đầy đủ mạch sạc/boost `MOD_UPS_5V` (TP4056 + DW01A + Boost 5V), đế pin 18650 (`J_BAT`) và 2 diode Schottky OR-ing (`D_DC`, `D_BAT`) tự động cấp nguồn `+5V_BUS` khi mất điện. Tuy nhiên, không có dây tín hiệu hay IC đo dung lượng pin nối về ESP32-S3 (`ADC1` đã dùng hết cho I2S và bụi Sharp).
- **Hướng nâng cấp:**
  1. Bổ sung **IC Fuel-Gauge I2C `MAX17048`** (địa chỉ `0x36`, 1 cell Li-ion) nối song song lên bus `I2C0` sẵn có (`GPIO 8/9`, không tốn thêm GPIO) để đọc chính xác `% SoC` và điện áp cell pin thực tế.
  2. Bổ sung cầu chia áp `100kΩ / 150kΩ` từ `+5V_IN` (trước diode `D_DC`) đưa vào một chân GPIO còn trống (`GPIO 11–14`) để phát hiện mất điện lưới AC tức thời.
  3. Khi mất điện AC (`power_mode = 0`), kích hoạt lại chu kỳ gửi tiết kiệm pin (`PUBLISH_PERIOD_UPS_SEC = 30s`) và gửi cảnh báo mất nguồn AC lên Dashboard thủ thư.

---

## 2. Hiệu chuẩn Micro thực địa & Ngưỡng động theo từng Loại phòng

- **Hiện trạng (`v1.2.5`):** Firmware giữ ngưỡng chuẩn `NOISE_LIMIT_ALERT_DB = 65.0 dBA` và `NOISE_PEAK_INSTANT_DB = 85.0 dBA` khớp với cấu hình mặc định `STUDY_ROOM` trên Server để test tích hợp. Độ nhạy micro INMP441 đang dùng giá trị danh định datasheet (`-26 dBFS @ 94 dB SPL`, hệ số `+120.0`).
- **Hướng nâng cấp:**
  1. Khi lắp mạch thật tại Thư viện Tạ Quang Bửu, đặt song song với máy đo âm chuẩn (Class 1/2) để xác định độ lệch từng trạm và thêm hằng số hiệu chuẩn `MIC_CAL_OFFSET_DB` (lưu trong NVS).
  2. Cho phép Server đẩy bộ ngưỡng riêng theo từng loại không gian (`STUDY_ROOM`, `BOOK_STORAGE`, `CIRCULATION_HALL`) xuống node thông qua lệnh MQTT `config` để đồng bộ hai tầng cảnh báo cho từng phòng cụ thể.

---

## 3. Tối ưu Cơ khí PCB Rev 2 & Kích hoạt Edge AI (Octal PSRAM + TinyML)

- **Chuẩn hóa footprint đế cắm `U2` (PCB Rev 2):**
  - Mở rộng khoảng cách 2 hàng rào chân `U2` từ `22.86 mm` (`900 mil`) lên chuẩn **`25.4 mm` (`1000 mil`)** khớp trực tiếp kit `ESP32-S3-DevKitC-1 N8R8` mà không cần dây nối chuyển đổi.
  - Bổ sung jumper/cổng mở rộng cho IC đo pin `MAX17048` và chân dò nguồn AC.
- **Kích hoạt Octal PSRAM & Tầng 2 AI (`ENABLE_TIER2_AUDIO_EVENT`):**
  - Bật `CONFIG_ESP32S3_SPIRAM_SUPPORT=y` (Octal PSRAM 8MB trên N8R8, giữ trống `GPIO 33–37` — hiện PCB đã tuân thủ đúng, không dùng các chân này).
  - Bật `ENABLE_TIER2_AUDIO_EVENT = 1` để chạy mô hình TinyML phân loại âm thanh tại biên (phân biệt tiếng nói chuyện lớn tiếng với tiếng kéo ghế/rơi sách mà không lưu hay truyền giọng nói thô, đảm bảo quyền riêng tư).
- **Vỏ bảo vệ 3D & PoE / HVAC:**
  - Thiết kế vỏ in 3D chuyên dụng có buồng tán âm cho INMP441, khe thông gió tách nhiệt cho `SHT30` / `SCD40` tránh nhiệt từ `LM1117-3.3` và `MOD_UPS_5V`.
  - Nghiên cứu biến thể PoE cho khu vực kho sách kín sóng Wi-Fi và tích hợp điều khiển thông gió HVAC tự động khi $CO_2$ vượt ngưỡng.
