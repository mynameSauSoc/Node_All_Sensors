# HỆ THỐNG AIoT QUAN TRẮC MÔI TRƯỜNG & ÂM HỌC THƯ VIỆN TẠ QUANG BỬU (`Node_All_Sensors` — Firmware `v1.2.5`)

> **Firmware Nhúng ESP32-S3-DevKitC-1 N8R8 (ESP-IDF v4.4.8 / FreeRTOS Dual-Core SMP)** · **Đồng bộ hệ thống `AIoTLibTQB` (`tranchau07/AIoTLibTQB` @ `09c5045`)**  
> *Đồ án Tốt nghiệp Kỹ sư — Trường Điện - Điện tử, Đại học Bách Khoa Hà Nội (HUST)*

---

## 1. Tài liệu Bàn giao & Định hướng mới nhất (07/12/2026)

| Tài liệu | Mục đích |
|---|---|
| 👉 **[`BAN_GIAO_CAP_NHAT_CHO_CHAU.md`](./BAN_GIAO_CAP_NHAT_CHO_CHAU.md)** | Tổng hợp 5 mục cần chỉnh sửa phía **Backend / Frontend / Docker (`AIoTLibTQB`)**, thỏa thuận UPS phần cứng, ngưỡng tích hợp `65 dBA` và cấu hình chạy **LAN nội bộ tại trường**. |
| 👉 **[`FIRMWARE_HANDOFF.md`](./FIRMWARE_HANDOFF.md)** | Tài liệu bàn giao Firmware **`v1.2.5`**: đối chiếu 15/15 chân `Node1.PcbDoc`, kiến trúc FreeRTOS 2 nhân, kết quả build sạch và quy trình bring-up khi cắm mạch thật. |
| 👉 **[`HUONG_PHAT_TRIEN_SAU.md`](./HUONG_PHAT_TRIEN_SAU.md)** | Ý tưởng & lộ trình phát triển sau: đo dung lượng pin Li-ion (`MAX17048` + phát hiện mất AC), hiệu chuẩn micro & ngưỡng riêng từng phòng, Octal PSRAM + TinyML và PCB Rev 2. |
| 👉 **[`CHANGELOG_FIRMWARE.md`](./CHANGELOG_FIRMWARE.md)** | Nhật ký thay đổi chi tiết qua các phiên bản `v1.2.4` $\rightarrow$ `v1.2.5`. |

---

## 2. Firmware ESP32-S3 `v1.2.5` (`./main/`) — Khớp 100% PCB `Node1.PcbDoc`

Chi tiết kiến trúc 4 tầng và hướng dẫn mở rộng dành cho khóa sau xem tại **[`main/README.md`](./main/README.md)**.

### Điểm nổi bật của bản `v1.2.5`
1. **Khớp phần cứng thật & Màn hình OLED 1.3" SH1106:**
   - Cấu hình `sdkconfig` chuẩn **8 MB Flash** cho kit **ESP32-S3-DevKitC-1 N8R8** (tương thích `partitions.csv` gồm 2 phân vùng OTA 2MB + SPIFFS 1MB).
   - Bật `OLED_DRIVER_SH1106 = 1` (offset cột `0x02`) cho màn hình 1.3" và hiển thị trực tiếp trạng thái mạng `W:OK M:OK` + cảnh báo + `LAeq / CO2 / PM2.5 / T / RH / Lux`.
   - Dọn bỏ toàn bộ code thừa 4 kênh ADC ảo (`SO2/NO2/VOC/UPS_BATTERY` trên `ADC1_CH3..CH6`), giữ cấu trúc lưu đệm Flash nhị phân `offline_record_64b_t` đúng `64 bytes`.
2. **Điều khiển LED Lai 2 Tầng (`main/led_alert.h/.c`):**
   - **Tầng 1 (Biên tự trị `< 20ms`):** Thu I2S0 DMA 16 kHz từ INMP441, lọc A-weighting 3 tầng Biquad IEC 61672-1, điều khiển 3 LED (`<= 45 dBA` Xanh lá, `45–65 dBA` Xanh dương, `> 65 dBA` Đỏ nháy `3 Hz` với Hysteresis `3 dB`; đỉnh `>= 85 dBA` báo Đỏ tức thời).
   - **Tầng 2 (Server Override `SET_LED_STATE`):** Nhận lệnh JSON `{"command":"SET_LED_STATE","led_state":"NORMAL|WARN_PULSE|CRITICAL_BLINK|STAFF_DISPATCHED"}` trên topic `devices/{hardwareId}/command`. Khi nhận `STAFF_DISPATCHED`, LED chuyển **Cyan dịu** và tắt còi loa MAX98357A.
   - **Fail-safe:** Tự trả quyền về FSM tại biên khi mất Wi-Fi/MQTT, hết TTL `180s` hoặc gặp xung nổ `>= 85 dBA`.
3. **Shared I2C Bus Mutex, Timing & Lưu đệm mất mạng SPIFFS:**
   - Bảo vệ bus `I2C0` bằng `s_i2c_mutex` + tự động `Bus Recovery` 9 xung SCL khi slave treo; `vTaskDelayUntil` chống trôi chu kỳ `1s`; bọc xung `280µs/320µs` bụi Sharp bằng `portENTER_CRITICAL`.
   - Khi mất mạng, ghi nhị phân `64 bytes/bản ghi` vào Flash SPIFFS (`14.680` bản ghi) và xả bù FIFO với `"is_replay": true` khi có kết nối lại.

---

## 3. Sơ đồ Chân Phần cứng Bo mạch Node 1 (`Node1.PcbDoc` — 100% Khớp Firmware)

| Chân ESP32-S3 | Thiết bị / Module ngoại vi | Chuẩn giao tiếp | Chức năng |
|---|---|---|---|
| **GPIO 1 / 2 / 42** | LED Xanh lá / Xanh dương / Đỏ | PWM 5 kHz (`R7=330Ω, R8=100Ω, R9=330Ω`) | Đèn báo 2 tầng (Biên + Server Override) |
| **GPIO 8 / 9** | Shared I2C Bus (`SDA` / `SCL`) | I2C Master `100 kHz` (`R5/R6=4.7kΩ`) | BH1750 (`0x23`), SHT30 (`0x44`), SCD40 (`0x62`), OLED 1.3" SH1106 (`0x3C`) |
| **GPIO 4, 5, 6** | Micro MEMS INMP441 (`SCK, WS, SD`) | I2S0 DMA Rx (`16 kHz`, `L/R=GND`) | Thu âm số 24-bit tính $L_{\text{Aeq}}$ & $L_{\text{peak}}$ |
| **GPIO 15, 16, 7** | Amply MAX98357A (`BCLK, LRC, DIN`) | I2S1 DMA Tx (`+5V_BUS`) | Phát âm bíp cảnh báo ra Loa |
| **GPIO 10 / GPIO 3** | Sharp GP2Y1014AU0F (`PULSE` / `ADC`) | BJT SS8050 + `ADC1_CH2` (`x1.5`) | Đo bụi mịn PM2.5 qua cầu phân áp `10k:20k` + `Cf=1nF` |
| **Nguồn & UPS phần cứng** | `JACK1` + `F1` + `MOD_UPS_5V` + `J_BAT` (18650) | 2 Diode OR-ing `D_DC`, `D_BAT` (`SS34`) | Tự động cấp nguồn `+5V_BUS` khi mất điện lưới (không qua ADC) |

---

## 4. Cấu trúc Thư mục Dự án

| Thành phần | Đường dẫn | Vai trò |
|---|---|---|
| **Mã nguồn Firmware ESP32-S3** | [`main/`](./main/) & [`main/README.md`](./main/README.md) | Firmware 4 tầng, ESP-IDF `v4.4.8` |
| **Cấu hình mẫu Wi-Fi / MQTT** | [`main/secrets.example.h`](./main/secrets.example.h) | Copy thành `main/secrets.h` khi build local (không commit Git) |
| **Sơ đồ chân phần cứng (SSOT)** | [`HARDWARE_MAP.md`](./HARDWARE_MAP.md) | Pinout PCB `Node1.PcbDoc` + N8R8 + OLED 1.3" |
| **Kiến trúc phần mềm hệ thống** | [`SOFTWARE_ARCH.md`](./SOFTWARE_ARCH.md) | Dual-Core FreeRTOS, MongoDB Time-Series, RBAC |
| **Bàn giao sửa Backend cho Châu** | [`BAN_GIAO_CAP_NHAT_CHO_CHAU.md`](./BAN_GIAO_CAP_NHAT_CHO_CHAU.md) | Danh sách cần đồng bộ trên repo `tranchau07/AIoTLibTQB` |
| **Bàn giao Firmware & Bring-up** | [`FIRMWARE_HANDOFF.md`](./FIRMWARE_HANDOFF.md) | Trạng thái build `v1.2.5` & hướng dẫn test mạch thật |
| **Hướng phát triển sau** | [`HUONG_PHAT_TRIEN_SAU.md`](./HUONG_PHAT_TRIEN_SAU.md) | Đo % pin `MAX17048`, hiệu chuẩn phòng, TinyML & PCB Rev 2 |
| **Hồ sơ BOM linh kiện Node 1** | [`BANG_BOM_CHI_TIET_MUA_LINH_KIEN_NODE_1.xlsx`](./BANG_BOM_CHI_TIET_MUA_LINH_KIEN_NODE_1.xlsx) | Danh mục linh kiện chi tiết |
| **Bản snapshot Server tham chiếu** | [`server_aiotlibtqb/`](./server_aiotlibtqb/) | Bản tham chiếu cục bộ (repo phát triển chính tại `tranchau07/AIoTLibTQB`) |

---

## 5. Kết quả Kiểm tra Tự động gần nhất (07/12/2026)

| Thành phần | Môi trường / Lệnh | Kết quả |
|---|---|---|
| **Firmware ESP32-S3 (`v1.2.5`)** | `idf.py build` (ESP-IDF `v4.4.8`, `esp32s3` 8MB Flash) | **PASS** — `0` lỗi, `main.bin` = `0xe4d40` bytes (`55%` app partition free) |
| **Backend Spring Boot 3** (`AIoTLibTQB @ 09c5045`) | `.\mvnw.cmd test` | **PASS** — **293/293** tests |
| **Frontend Next.js 15** (`AIoTLibTQB @ 09c5045`) | `npm.cmd test -- --run` | **PASS** — **196/196** tests (21 suites) |
| **IoT Simulator** (`AIoTLibTQB @ 09c5045`) | `npm.cmd test` | **PASS** — **8/8** tests |

---

## 6. Hướng dẫn Build, Nạp Firmware & Cấu hình nhanh

```powershell
# 1. (Tuỳ chọn) Tạo cấu hình Wi-Fi & MQTT cục bộ
Copy-Item main\secrets.example.h main\secrets.h

# 2. Biên dịch và nạp vào kit ESP32-S3-DevKitC-1 N8R8
idf.py build
idf.py -p COMx flash monitor
```

> Nếu không dùng `main/secrets.h`, sau khi cấp nguồn chỉ cần bắt Wi-Fi AP **`TQB_NODE_SETUP`** (mật khẩu `TQB_Setup_2026`), mở **`http://192.168.4.1/`** và nhập Wi-Fi LAN, `mqtt://<IP_LAN_SERVER>:1883`, `Hardware ID`, `MQTT Username` (= `Hardware ID`) và `MQTT Password`.
