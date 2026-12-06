# HARDWARE MAP - HỆ THỐNG QUAN TRẮC MÔI TRƯỜNG THƯ VIỆN TẠ QUANG BỬU (ESP32-S3)

> **Single Source of Truth (SSOT) cho Phần Cứng & Sơ Đồ Chân**  
> Mọi thay đổi chân GPIO, chuẩn bus, hoặc linh kiện bắt buộc phải cập nhật tài liệu này trước khi chỉnh sửa mã nguồn.

---

## 1. THÔNG SỐ VI ĐIỀU KHIỂN TRUNG TÂM
- **Chipset**: ESP32-S3 (`ESP32-S3-DevKitC-1 N8R8`)
- **Bộ nhớ Flash**: 8 MB SPI Flash (Quad SPI, 80 MHz) — khớp `sdkconfig` (`CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y`)
- **Bộ nhớ RAM**: 512 KB Internal SRAM (đủ dùng cho cấu hình Tầng 1 hiện tại; giữ trống `GPIO 33–37` sẵn sàng bật Octal PSRAM khi cần)
- **Cổng nạp & Console Log**: Native USB-Serial/JTAG (`COMx`, VID:PID `303A:1001`, GPIO 19 D-, GPIO 20 D+)
- **Nguồn cấp vận hành**: 5V DC (`JACK1` + cầu chì PPTC `F1` 2A) và mạch UPS 5V dự phòng (`MOD_UPS_5V` + pin 18650 `J_BAT`) ghép tự động bằng 2 diode Schottky OR-ing (`D_DC`, `D_BAT`) vào `+5V_BUS` (hoạt động hoàn toàn bằng phần cứng, không dùng chân ADC của ESP32)

---

## 2. BẢNG PHÂN BỔ SƠ ĐỒ CHÂN (PIN MAPPING TABLE)

| Chân ESP32-S3 | Tên Ngoại Vi / Module | Chuẩn Giao Tiếp | Mức Điện Áp | Thông Số / Địa Chỉ I2C / Kênh ADC | Chức Năng Chi Tiết |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **GPIO 1** | Bóng LED Đơn Sắc Xanh Lá (`G_LED`) | GPIO Output (PWM) | 3.3V | Active HIGH (qua trở `R7` 330Ω) | Báo trạng thái an toàn: Tiếng ồn $\le$ 45 dBA |
| **GPIO 2** | Bóng LED Đơn Sắc Xanh Dương (`B_LED`) | GPIO Output (PWM) | 3.3V | Active HIGH (qua trở `R8` 100Ω) | Báo mức nhắc nhở: Tiếng ồn 45 – 65 dBA hoặc lệnh `WARN_PULSE` |
| **GPIO 42** | Bóng LED Đơn Sắc Đỏ (`R_LED`) | GPIO Output (PWM) | 3.3V | Active HIGH (qua trở `R9` 330Ω) | Báo động nghiêm trọng: Tiếng ồn > 65 dBA (nháy 3 Hz) hoặc đỉnh $\ge$ 85 dBA |
| **GPIO 8** | Shared I2C Bus (SDA) | I2C Data | 3.3V | Tần số 100 kHz (Pull-up `R5` 4.7kΩ) | Đường dữ liệu I2C cho toàn bộ cảm biến số & OLED |
| **GPIO 9** | Shared I2C Bus (SCL) | I2C Clock | 3.3V | Tần số 100 kHz (Pull-up `R6` 4.7kΩ) | Đường xung nhịp I2C cho toàn bộ cảm biến số & OLED |
| *I2C Bus* | **BH1750** (`J_BH1750`) | I2C Slave | 3.3V | **Địa chỉ: `0x23`** | Đo độ rọi bàn đọc (Lux), chu kỳ 5 giây |
| *I2C Bus* | **SHT30 / SHT31** (`J_SHT30`) | I2C Slave | 3.3V | **Địa chỉ: `0x44`** | Đo nhiệt độ (°C) và độ ẩm (%RH), chu kỳ 10 giây |
| *I2C Bus* | **SCD40 (NDIR)** (`J_SCD40`) | I2C Slave | 3.3V | **Địa chỉ: `0x62`** | Đo nồng độ khí CO2 thực tế (ppm), chu kỳ 10 giây |
| *I2C Bus* | **OLED 1.3" SH1106** (`J_OLED`) | I2C Display | 3.3V | **Địa chỉ: `0x3C`** (`OLED_DRIVER_SH1106=1`, offset cột 2) | Màn hình 128×64 hiển thị Wi-Fi/MQTT, trạng thái, dBA, CO2, PM2.5, T/RH/Lux |
| **GPIO 4** | Micro INMP441 (SCK/BCLK) | I2S0 Rx Clock | 3.3V | 32-bit slot, 16 kHz DMA (`J_MIC.3`) | Xung nhịp bit thu âm từ micro số MEMS |
| **GPIO 5** | Micro INMP441 (WS/LRCLK) | I2S0 Rx Word Sel | 3.3V | 16 kHz DMA (`J_MIC.4`, L/R nối GND) | Chọn kênh trái tín hiệu âm thanh thu |
| **GPIO 6** | Micro INMP441 (SD) | I2S0 Rx Serial Data | 3.3V | Dữ liệu PCM (`J_MIC.5`) | Đường dữ liệu âm thanh số từ micro vào ESP32-S3 |
| **GPIO 15** | Mạch Loa MAX98357A (BCLK) | I2S1 Tx Clock | 5V (`+5V_BUS`) | 16-bit, 16 kHz DMA (`J_SPK.3`) | Xung nhịp bit phát âm thanh cảnh báo |
| **GPIO 16** | Mạch Loa MAX98357A (LRC) | I2S1 Tx Word Sel | 5V (`+5V_BUS`) | 16-bit, 16 kHz DMA (`J_SPK.4`) | Chọn kênh phát âm thanh ra Amply Class-D |
| **GPIO 7** | Mạch Loa MAX98357A (DIN) | I2S1 Tx Serial Data | 5V (`+5V_BUS`) | Dữ liệu PCM phát (`J_SPK.5`) | Dữ liệu âm thanh phát ra Amply và Loa |
| **GPIO 10** | Sharp GP2Y1014AU0F (LED) | GPIO Output | 3.3V $\rightarrow$ BJT `Q_DUST` SS8050 | Xung 320µs qua `R_B` 1kΩ (`J_DUST.3`) | Kích xung phát LED hồng ngoại đo bụi mịn PM2.5 |
| **GPIO 3** | Sharp GP2Y1014AU0F (Vo) | ADC Input | 0 – 2.8V | **ADC1_CHANNEL_2** (Atten 12dB, `R2=10k`, `R3=20k`, `Cf=1nF`, x1.5) | Đọc điện áp tán xạ đo nồng độ bụi PM2.5 |
| **GPIO 19** | Native USB D- | USB JTAG | 3.3V | USB D- Differential Pair | Nạp firmware và xuất log console tốc độ cao |
| **GPIO 20** | Native USB D+ | USB JTAG | 3.3V | USB D+ Differential Pair | Nạp firmware và xuất log console tốc độ cao |

---

## 3. THIẾT KẾ NGUỒN ĐIỆN & LƯU Ý PHẦN CỨNG (POWER & HARDWARE NOTES)

1. **Phân chia điện áp (Voltage Rails)**:
   - **Đường 3.3V**: Cấp nguồn cho ESP32-S3, OLED SSD1306, SHT30, BH1750, Micro INMP441. Cần tụ lọc $\ge 100\mu\text{F}$ song song tụ gốm $0.1\mu\text{F}$ chống sụt áp tức thời.
   - **Đường 5V**: Cấp cho Amply MAX98357A (để đạt công suất lớn cho Loa 1W), cảm biến bụi Sharp GP2Y1014AU0F (đèn phát hồng ngoại cần 5V), và cấp chân VIN của SCD40.
2. **Bảo vệ ngõ vào ADC**:
   - Tín hiệu Analog Out ($V_o$) của cảm biến Sharp có thể lên tới 3.7V - 4.2V khi nồng độ bụi cực đại. **Bắt buộc** đi qua mạch cầu phân áp điện trở ($10\text{k}\Omega : 20\text{k}\Omega$) để đưa điện áp về dưới $3.1\text{V}$ trước khi vào `GPIO 3` (ADC1_CH2).
3. **Cơ chế Cắm-Và-Chạy (Plug-and-Play Resilience)**:
   - Tất cả Driver I2C và ADC được lập trình cơ chế non-blocking: tự động thăm dò I2C ACK khi khởi động.
   - Nếu bất kỳ cảm biến nào chưa cắm (hoặc bị lỏng dây), hệ thống tự chuyển giá trị cảm biến đó sang `0` hoặc giữ trạng thái chờ, **tuyệt đối không treo chip, không crash bus I2C, không kích hoạt loa báo giả**.
4. **Cấu hình Brownout & Bootloader**:
   - Đã tắt Brownout Detector trong firmware (`CONFIG_ESP32S3_BROWNOUT_DET=n`) để tránh hiện tượng khởi động lại khi cắm cáp USB chất lượng kém hoặc dòng khởi động đỉnh của cảm biến NDIR SCD40 (đạt 205mA).
