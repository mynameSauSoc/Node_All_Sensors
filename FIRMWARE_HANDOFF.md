# FIRMWARE HANDOFF — `Node_All_Sensors` (`ESP32-S3-DevKitC-1 N8R8`, `v1.2.5`)

> **Cập nhật:** 07/12/2026 · **Trạng thái:** Build sạch (`0` lỗi), khớp 100% PCB `Node1.PcbDoc` (`Goi_Gui_Ben_Han_Mach_Node1.zip`), sẵn sàng nạp & test mạch thật  
> **Mục tiêu phần cứng:** `ESP32-S3-DevKitC-1 N8R8` (`8 MB` Flash, `512 KB` SRAM nội) · **Màn hình:** OLED 1.3" `SH1106` (`0x3C`) · **ESP-IDF:** `v4.4.8`

---

## 1. Sơ đồ chân Phần cứng Đã Đối Chiếu (`Node1.PcbDoc` ↔ `main/app_config.h`)

Toàn bộ **15/15 chân tín hiệu** trong [main/app_config.h](./main/app_config.h) đã đối chiếu khớp 100% với **28 net** của file thiết kế mạch đã gửi in `Node1.PcbDoc`:

| Bus / Phân hệ | Thiết bị / Module | Chân ESP32-S3 | Net trên PCB | Ghi chú phần cứng |
| :--- | :--- | :--- | :--- | :--- |
| **I2C0 Master** | **BH1750** (`0x23`), **SHT30** (`0x44`), **SCD40** (`0x62`), **OLED 1.3" SH1106** (`0x3C`) | `GPIO 8` (SDA), `GPIO 9` (SCL) | `I2C_SDA`, `I2C_SCL` | `100 kHz`, trở kéo `R5/R6 = 4.7kΩ` lên `+3V3` (LDO `U1` LM1117-3.3). `OLED_DRIVER_SH1106 = 1` (offset cột `0x02`). |
| **I2S0 Rx (DMA)** | **Micro MEMS INMP441** | `GPIO 4` (SCK), `GPIO 5` (WS), `GPIO 6` (SD) | `I2S_SCK`, `I2S_WS`, `I2S_SD` | `16 kHz`, `32-bit` slot (`256` mẫu/khung), `L/R` nối GND (`ONLY_LEFT`). |
| **I2S1 Tx (DMA)** | **Amply MAX98357A + Loa** | `GPIO 15` (BCLK), `GPIO 16` (LRC), `GPIO 7` (DIN) | `I2S_BCLK`, `I2S_LRC`, `I2S_DIN` | `16 kHz`, `16-bit`, nguồn `+5V_BUS`. |
| **ADC1 + GPIO** | **Bụi Sharp GP2Y1014AU0F** | `GPIO 10` (Pulse), `GPIO 3` (`ADC1_CH2`) | `DUST_PULSE`, `DUST_ADC` | BJT `Q_DUST` SS8050 (`1=E, 2=B, 3=C`), xung `280µs/320µs`, cầu phân áp `R2=10k : R3=20k` + `Cf=1nF` (hệ số `1.5x`). |
| **LEDC PWM** | **3 LED Cảnh báo** (`G`, `B`, `R`) | `GPIO 1`, `GPIO 2`, `GPIO 42` | `NetR7_2`, `NetR8_2`, `NetR9_2` | `5 kHz`, Active HIGH (`R7=330Ω`, `R8=100Ω`, `R9=330Ω`). |
| **Nguồn & UPS** | `JACK1` + `F1` + `MOD_UPS_5V` + `J_BAT` (18650) | — (không qua GPIO/ADC) | `+5V_IN`, `NetJ_BAT_1`, `NetD_BAT_1`, `+5V_BUS` | Chuyển mạch OR-ing tự động bằng 2 diode `D_DC`, `D_BAT` (`SS34`). Không đọc `% pin` ở bản này. |
| **USB-JTAG** | Console Log & Nạp Firmware | `GPIO 19` (D-), `GPIO 20` (D+) | — | Native USB-Serial/JTAG. |

> **Lưu ý cơ khí khi lắp bo Rev 1:** Footprint `U2` trên PCB vẽ khoảng cách 2 hàng `22.86 mm`, hẹp hơn kit `ESP32-S3-DevKitC-1` (`25.4 mm`). Khi lắp thật dùng dây Dupont ngắn nối đúng 15 chân tín hiệu + `5V0` + `GND` vào 2 thanh rào cái `U2` (hoặc board chuyển `22.86 <-> 25.4 mm`), đồng thời kiểm tra đúng thứ tự chân `[1: +3V3 | 2: SDA | 3: SCL | 4: GND]` trên 4 module I2C.

---

## 2. Kiến trúc FreeRTOS Dual-Core SMP & Đồng bộ

| Task | File | Core Pinning | Priority | Stack | Chu kỳ / Chức năng |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `audio_dsp_task` | `main/audio_i2s.c` | Core 1 (`CORE_APP_DSP`) | `6` | `6144 B` | Thu I2S0 DMA (16ms), lọc Biquad A-weighting IEC 61672-1, tính LAeq 1s, đẩy FSM LED |
| `sensor_task` | `main/main.c` | Core 1 (`CORE_APP_DSP`) | `5` | `4096 B` | `vTaskDelayUntil` 1s: đọc BH1750/OLED (`5s`), SHT30/SCD40 (`10s`), Sharp PM2.5 (`30s`), gửi mỗi `5s` |
| `led_alert_task` | `main/led_alert.c` | Core 1 (`CORE_APP_DSP`) | `4` | `3072 B` | Cập nhật PWM 3 LED mỗi `20ms` (`50 Hz`), hỗ trợ override `SET_LED_STATE` TTL `180s` |
| `publisher_task` | `main/main.c` | Core 0 (`CORE_PROTOCOL`) | `5` | `6144 B` | Đóng gói JSON theo `sensor_mask`, gửi MQTT QoS 1 hoặc lưu SPIFFS `64B/record` |
| `wifi_ota_task` | `main/ota_remote_cfg.c` | Core 0 (`CORE_PROTOCOL`) | `6` | `8192 B` | OTA HTTP/HTTPS (khi có lệnh MQTT `ota`) |

---

## 3. Các cải tiến đã hoàn tất ở bản `v1.2.5`

1. **Khớp phần cứng N8R8 & OLED 1.3" SH1106:** Đổi `sdkconfig` sang `8MB` Flash; bật `OLED_DRIVER_SH1106 = 1` (offset cột `0x02`); dòng 1 OLED hiển thị trạng thái kết nối trực tiếp `W:OK M:OK NORM/WARN/ALERT/STAFF`.
2. **Dọn sạch code thừa 4 kênh ADC ảo:** Xóa bỏ hoàn toàn mã nguồn `SO2/NO2/VOC` và `drv_ups_power_read()` trên `ADC1_CH3..CH6` (vốn không tồn tại trên PCB và từng gây cảnh báo giả xung đột `GPIO 4..7`); thay bằng `reserved[12]` giữ nguyên cấu trúc `offline_record_64b_t` đúng `64 bytes` (`_Static_assert`).
3. **Giữ đồng bộ Server để test tích hợp:** Giữ ngưỡng LED `<= 45 dBA` (Xanh lá), `45–65 dBA` (Xanh dương), `> 65 dBA` (Đỏ nháy 3 Hz, đỉnh `>= 85 dBA`) khớp với `RoomThresholdConfig` (`STUDY_ROOM`) trên Backend; chu kỳ gửi `5 giây/lần` (`PUBLISH_PERIOD_AC_SEC = 5`).
4. **Bảo vệ Bus & Timing (từ v1.2.4):** Mutex `s_i2c_mutex` + tự phục hồi bus `9` xung SCL; tách tính toán DSP ra ngoài `s_audio_mutex`; bọc xung `280µs/320µs` Sharp bằng `portENTER_CRITICAL`; profiling `[PERF]` và `[PERF_SNS]` mỗi `30s`.

---

## 4. Kết quả kiểm chứng Build (`idf.py build` & `idf.py size`)

- **Trạng thái:** `Project build complete.` (`0` lỗi, `0` warning trong mã nguồn dự án)
- **App binary (`main.bin`):** `0xe4d40` bytes (`937,280` bytes) / phân vùng `0x200000` (2 MB) — còn trống `55%` (`0x11b2c0` bytes)
- **Static IRAM:** `78,786` bytes (`21.7%` used, còn `283,454` bytes) · **Static D/IRAM:** `34,117` bytes (`9.9%` used, còn `311,739` bytes)
- **Used Flash size:** `850,666` bytes (Total image size: `945,057` bytes)

---

## 5. Quy trình Bring-up & Test khi có mạch thật

1. **Kiểm tra nguội phần cứng:** Đo không chập `+5V_BUS ↔ GND` và `+3V3 ↔ GND`; thử cấp adapter `5V` vào `JACK1` và thử rút adapter kiểm tra `MOD_UPS_5V` + pin 18650 giữ nguồn `+5V_BUS`.
2. **Nạp Firmware & xem log:**
   ```powershell
   idf.py -p COMx flash monitor
   ```
   Kiểm tra log `I2C SCAN` thấy đủ `0x23` (BH1750), `0x3C` (OLED), `0x44` (SHT30), `0x62` (SCD40).
3. **Cấu hình mạng LAN qua Captive Portal:** Bắt Wi-Fi AP **`TQB_NODE_SETUP`** (pass `TQB_Setup_2026`), mở **`http://192.168.4.1/`**, nhập Wi-Fi LAN, `mqtt://<IP_LAN_SERVER>:1883`, `Hardware ID` và `MQTT Username/Password` khớp `DEV_ID` bên Server của Châu.
4. **Kiểm thử End-to-End:** Kiểm tra OLED hiện `W:OK M:OK`, dữ liệu `LAeq`, `PM2.5`, `CO2`, `T`, `RH`, `Lux` lên Web Dashboard/Floorplan/Kiosk, thử kích hoạt tiếng ồn `> 65 dBA` và bấm *Nhận xử lý* trên Web để xác nhận LED chuyển Cyan (`STAFF_DISPATCHED`) và tắt còi.
5. **Tài liệu liên quan:**
   - Bàn giao cho Châu: [`BAN_GIAO_CAP_NHAT_CHO_CHAU.md`](./BAN_GIAO_CAP_NHAT_CHO_CHAU.md)
   - Ý tưởng phát triển tiếp theo: [`HUONG_PHAT_TRIEN_SAU.md`](./HUONG_PHAT_TRIEN_SAU.md)

---

## 6. Bản đồ Workspace cho Phiên làm việc mới (Next Session Context)

| Khu vực | Đường dẫn / Repo | Trạng thái hiện tại (07/12/2026) |
|---|---|---|
| **Firmware ESP32-S3 (`v1.2.5`)** | `d:\esp\Node_All_Sensors` (`mynameSauSoc/Node_All_Sensors`, nhánh `main`) | Đã build sạch (`idf.py build` 0 lỗi, `0xe4d40` B), khớp 100% `Node1.PcbDoc`, ESP32-S3 N8R8 (`8MB` Flash), OLED 1.3" SH1106. |
| **Server / Web (`AIoTLibTQB`)** | `D:\AIoTLibTQB` (`tranchau07/AIoTLibTQB`) | Đã rebase `main` lên `origin/main` (`09c5045`) + giữ commit local `12576c1` (`acl.conf`); có sẵn `origin/chore/oracle-free-deploy` (`0429646`) và `origin/fix/rbac-zone-hardening` (`cc69090`). Container Docker đã dừng sạch (`docker compose down`). |
| **Báo cáo Đồ án (HUST 2019)** | `d:\ĐỒ ÁN TỐT NGHIỆP\docs\report\report_thesis_tqb.md` $\rightarrow$ `03_TAI_LIEU_BAO_CAO_CHINH_THUC\DO_AN_TOT_NGHIEP_HE_THONG_IOT_QUAN_LY_TIENG_ON_VA_VI_KHI_HAU_THU_VIEN_TQB.docx` | Đã đồng bộ & biên dịch lại `.docx` (`6` chương, `32` hình, `7` bảng, `6` công thức); đã xóa các bản nháp cũ. |
| **Việc cần làm ở phiên mới** | 1) Chạy `git fetch` ở `D:\AIoTLibTQB` kiểm tra các bản vá Châu đã push (`1883:1883`, `co2`, `is_replay`, simulator `cmd.command`).<br>2) Khởi chạy lại Docker (`docker compose up -d`) & test tích hợp khi có mạch ESP32-S3 thật (`idf.py -p COMx flash monitor`). | Chỉ cần đọc file này + `BAN_GIAO_CAP_NHAT_CHO_CHAU.md` là tiếp tục được ngay. |
