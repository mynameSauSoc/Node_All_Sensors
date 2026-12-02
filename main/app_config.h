#pragma once
#include <stdint.h>
#include <stdbool.h>

#if __has_include("secrets.h")
#include "secrets.h"
#endif

/**
 * @file app_config.h
 * @brief Cấu hình Trung tâm & Hợp đồng Hệ thống (Single Source of Truth)
 *        Dự án: Hệ thống AIoT Giám sát Môi trường & Âm học Thư viện Tạ Quang Bửu (HUST)
 *
 * =============================================================================
 * KIẾN TRÚC PHÂN TẦNG FIRMWARE (4 TẦNG RÕ RỆT - DỄ ĐỌC, DỄ MỞ RỘNG):
 *   - Tầng 1 (Config):   app_config.h, secrets.h
 *   - Tầng 2 (Drivers):  audio_i2s.*, led_alert.*, drv_i2c_sensors.*, drv_adc_sensors.*
 *   - Tầng 3 (Services): ota_remote_cfg.*, offline_storage.*, mock_sensor.*
 *   - Tầng 4 (App/RTOS): main.c (Dual-Core SMP: Core 0 Protocol/MQTT | Core 1 DSP/Sensors)
 *
 * HẠ TẦNG KẾT NỐI:
 *   - ESP32-S3 (ESP-IDF v4.4 / FreeRTOS)
 *   - Broker: Eclipse Mosquitto 2.0 (TCP 1883 / TLS 8883, ACL theo %u = hardware_id)
 *   - Backend: Spring Boot 3.5.8 (Java 21 Virtual Threads) + MongoDB 8.0 TimeSeries
 *   - Web Dashboard: Next.js 15 (Port 3000)
 * =============================================================================
 */

// =============================================================================
// 1. CHẾ ĐỘ VẬN HÀNH & ĐỊNH DANH THIẾT BỊ
// =============================================================================
/**
 * @brief Công tắc chuyển đổi chế độ lấy mẫu khi chưa có NVS:
 *        - 0 (MẶC ĐỊNH SẢN XUẤT): Đọc 100% cảm biến thật trên PCB.
 *        - 1 (MÔ PHỎNG / TEST):   Sinh số liệu môi trường giả lập Gaussian.
 */
#define USE_MOCK_SENSOR_MODE        0

/**
 * @brief Bật/tắt công cụ đo hiệu năng & giám sát Stack/Heap (Phase 3 Profiling).
 */
#define ENABLE_PERF_PROFILING       1
#define PERF_LOG_PERIOD_SEC         30

/**
 * @brief Tạm tắt xử lý AI âm thanh Tầng 2 (gửi audio-event / Ring Buffer 2s)
 *        - 0: Chạy Tầng 1 tại biên (LAeq, Peak, LED, Loa), tiết kiệm 64 KB SRAM.
 *        - 1: Bật gửi đặc trưng sự kiện âm thanh lên topic audio-event.
 */
#define ENABLE_TIER2_AUDIO_EVENT    0

// Vai trò trạm mặc định (1: Bàn đọc | 2: Cột | 3: Kệ sách | 4: Node All Sensors)
#define NODE_ROLE_CURRENT           4

// Định danh mặc định: Đặt "Node_All_Sensors" để khớp sẵn với tài khoản Mosquitto & Backend.
// Nếu muốn mạch tự sinh mã theo địa chỉ Factory MAC (vd: ESP32_S3_4A8F1C), chỉ cần nhập "AUTO"
// trên trang Web Portal (http://192.168.4.1) hoặc lệnh MQTT config (vẫn dùng mqtt_user = Node_All_Sensors để thông thẳng vào Backend).
#ifdef SECRET_HARDWARE_ID
#define DEFAULT_HARDWARE_ID         SECRET_HARDWARE_ID
#else
#define DEFAULT_HARDWARE_ID         "Node_All_Sensors"
#endif
#define FIRMWARE_VERSION            "1.2.4"

// =============================================================================
// 2. CẤU HÌNH MẠNG WI-FI, PORTAL CÀI ĐẶT & MQTT BROKER (KHÔNG HARDCODE SECRET THẬT)
// =============================================================================
#ifdef SECRET_WIFI_SSID
#define WIFI_SSID_DEFAULT           SECRET_WIFI_SSID
#else
#define WIFI_SSID_DEFAULT           ""
#endif

#ifdef SECRET_WIFI_PASS
#define WIFI_PASS_DEFAULT           SECRET_WIFI_PASS
#else
#define WIFI_PASS_DEFAULT           ""
#endif

#ifdef SECRET_MQTT_URI
#define MQTT_BROKER_URI_DEFAULT     SECRET_MQTT_URI
#else
#define MQTT_BROKER_URI_DEFAULT     "mqtt://192.168.1.100:1883"
#endif

#ifdef SECRET_MQTT_USER
#define MQTT_USERNAME_DEFAULT       SECRET_MQTT_USER
#else
// Mosquitto acl.conf dùng pattern `devices/%u/...` nên username mặc định phải trùng Hardware ID.
#define MQTT_USERNAME_DEFAULT       DEFAULT_HARDWARE_ID
#endif

#ifdef SECRET_MQTT_PASS
#define MQTT_PASSWORD_DEFAULT       SECRET_MQTT_PASS
#else
// Khớp mặc định biến MQTT_DEVICE_PASSWORD trong .env / docker-compose.yml môi trường dev.
#define MQTT_PASSWORD_DEFAULT       "CHANGE_ME_LOCAL_DEV_DEVICE"
#endif

#ifdef SECRET_AP_SETUP_PASS
#define AP_SETUP_PASS_DEFAULT       SECRET_AP_SETUP_PASS
#else
#define AP_SETUP_PASS_DEFAULT       "TQB_Setup_2026"
#endif

// Tùy chọn MQTT TLS (0: TCP 1883 test LAN; 1: MQTTS TLS 8883)
#define MQTT_TLS_ENABLED_DEFAULT    0

// Định dạng Topic MQTT chuẩn hóa: devices/{hardwareId}/...
#define MQTT_TOPIC_TELEMETRY_FMT    "devices/%s/telemetry"
#define MQTT_TOPIC_STATUS_FMT       "devices/%s/status"
#define MQTT_TOPIC_COMMAND_FMT      "devices/%s/command"
#define MQTT_TOPIC_AUDIO_EVENT_FMT  "devices/%s/audio-event"

// Ghim nhân Dual-Core SMP trên ESP32-S3:
// - Core 0: Giao thức Wi-Fi, TCP/IP, MQTT, Web Portal, OTA
// - Core 1: DSP âm thanh I2S DMA, cảm biến I2C/ADC, điều khiển PWM LED
#define CORE_PROTOCOL               0
#define CORE_APP_DSP                1

// =============================================================================
// 3. SƠ ĐỒ CHÂN PHẦN CỨNG (KHỚP 100% SCHEMATIC & PCB ALTIUM DESIGNER 26)
// =============================================================================
/**
 * --- A. Cụm 3 Đèn LED Đơn Sắc Rời (Active HIGH qua trở hạn dòng, PWM 5 kHz) ---
 * - GPIO 1  : G_LED (Xanh lá   - An toàn <= 45 dBA)
 * - GPIO 2  : B_LED (Xanh dương - Nhắc nhở 45 - 65 dBA hoặc WARN_PULSE)
 * - GPIO 42 : R_LED (Đỏ        - Báo động > 65 dBA, nháy 3 Hz)
 */
#define LED_GREEN_PIN               1
#define LED_BLUE_PIN                2
#define LED_RED_PIN                 42

/**
 * --- B. Shared I2C Bus (Trở kéo R5 = 4.7 kΩ, R6 = 4.7 kΩ lên +3.3V LDO) ---
 */
#define I2C_MASTER_NUM              0
#define I2C_MASTER_SDA_IO           8
#define I2C_MASTER_SCL_IO           9
#define I2C_MASTER_FREQ_HZ          100000  // 100 kHz Standard Mode

#define I2C_ADDR_BH1750             0x23
#define I2C_ADDR_OLED_DEFAULT       0x3C
#define I2C_ADDR_OLED_ALT           0x3D
#define I2C_ADDR_SHT30              0x44
#define I2C_ADDR_SCD40              0x62

/**
 * --- C. Bus Âm thanh Số I2S DMA Kép (Micro INMP441 & Amply MAX98357A) ---
 * Lưu ý: Cấm dùng GPIO 35, 36, 37 (chiếm dụng bởi Octal PSRAM trên N16R8).
 */
#define I2S_MIC_PORT                0
#define I2S_MIC_SCK_PIN             4
#define I2S_MIC_WS_PIN              5
#define I2S_MIC_SD_PIN              6

#define I2S_SPK_PORT                1
#define I2S_SPK_BCLK_PIN            15
#define I2S_SPK_LRC_PIN             16
#define I2S_SPK_DIN_PIN             7

/**
 * --- D. Cụm Cảm biến Bụi Sharp GP2Y1014AU0F & Kênh ADC1 ---
 * - GPIO 10: Xung kích BJT NPN SS8050 (280us lấy mẫu, tổng xung 320us).
 * - GPIO 3 : ADC1_CH2 đọc qua cầu phân áp 10k:20k -> Nhân ngược 1.5x.
 */
#define SHARP_LED_Trigger_PIN       10
#define ADC_CH_SHARP_PM25           2   // ADC1_CHANNEL_2 (GPIO 3)
#define SHARP_DIVIDER_FACTOR        1.5f

/**
 * @brief Bật/tắt đọc 4 kênh ADC1_CH3..CH6 (Gas SO2/NO2/VOC & Pin UPS).
 *        CẢNH BÁO PHẦN CỨNG: Trên ESP32-S3, ADC1_CH3..CH6 tương ứng GPIO 4..7,
 *        đang trùng với I2S0 (GPIO 4, 5, 6 - INMP441) và I2S1 (GPIO 7 - MAX98357A).
 *        Mặc định = 0 để tránh xung đột phần cứng I2S; khi gắn Gas/UPS cần dùng
 *        ADC I2C rời (vd: ADS1115) hoặc chuyển chân vật lý trên PCB.
 */
#define ENABLE_CONFLICTING_ADC1_GAS_UPS 0

#define ADC_CH_GAS_SO2              3
#define ADC_CH_GAS_NO2              4
#define ADC_CH_GAS_VOC              5
#define ADC_CH_UPS_BATTERY          6

// =============================================================================
// 4. CHU KỲ ĐO ĐA TỐC ĐỘ, DSP ÂM HỌC & TRUYỀN TIN MQTT
// =============================================================================
#define AUDIO_SAMPLE_RATE_HZ        16000   // Tần số lấy mẫu INMP441 (16 kHz)
#define AUDIO_DMA_FRAME_SAMPLES     256     // 256 mẫu / khung DMA = 16 ms
#define AUDIO_LAEQ_WINDOW_FRAMES    62      // 62 khung (~1.0 giây) tích phân LAeq
#define AUDIO_RING_BUFFER_SECONDS   2
#define AUDIO_RING_BUFFER_SAMPLES   (AUDIO_SAMPLE_RATE_HZ * AUDIO_RING_BUFFER_SECONDS)
#define AUDIO_TIER2_TRIGGER_DB      65.0f
#define AUDIO_TIER2_PEAK_TRIGGER_DB 75.0f
#define AUDIO_TIER2_COOLDOWN_SEC    15

#define AUDIO_FAST_LOOP_MS          1000    // 1 giây/lần : Đồng bộ snapshot & cảm biến
#define LUX_SAMPLE_PERIOD_SEC       5       // 5 giây/lần : BH1750
#define ENV_GAS_SAMPLE_PERIOD_SEC   10      // 10 giây/lần: SHT30, SCD40, Gas, UPS
#define PM25_SAMPLE_PERIOD_SEC      30      // 30 giây/lần: Bụi Sharp GP2Y10

#define PUBLISH_PERIOD_AC_SEC       5       // Có điện lưới AC: Gửi MQTT mỗi 5 giây
#define PUBLISH_PERIOD_UPS_SEC      30      // Chạy pin dự phòng UPS: Gửi mỗi 30 giây

#define OFFLINE_STORAGE_MAX_RECORDS 14680   // ~14,680 bản ghi x 64 bytes trên SPIFFS 1MB
#define OFFLINE_REPLAY_BATCH_SIZE   5

// =============================================================================
// 5. NGƯỠNG ÂM HỌC, CHỐNG DỘI (HYSTERESIS) & ĐIỀU KHIỂN LED 2 TẦNG
// =============================================================================
#define NOISE_LIMIT_SAFE_DB         45.0f   // <= 45 dBA: Yên tĩnh (Xanh lá dịu rồi tắt dần)
#define NOISE_LIMIT_WARN_DB         55.0f   // 45 - 65 dBA: Nhắc nhở (Xanh dương theo mức ồn)
#define NOISE_LIMIT_ALERT_DB        65.0f   // > 65 dBA: Báo động (Đỏ nhấp nháy 3 Hz)
#define NOISE_HYST_DB               3.0f    // Trễ ngưỡng 3 dB (thoát Đỏ < 62, thoát Lam < 42)
#define NOISE_ENTER_HOLD_MS         1500    // Vượt ngưỡng liên tục 1.5s mới kích hoạt
#define NOISE_EXIT_HOLD_MS          4000    // Dưới ngưỡng thoát liên tục 4.0s mới hạ cảnh báo
#define NOISE_PEAK_INSTANT_DB       85.0f   // Xung đỉnh >= 85 dBA -> kích hoạt Đỏ ngay

#define LED_BLINK_FREQ_HZ           3       // Tần số nhấp nháy LED Đỏ: 3 Hz
#define LED_TASK_PERIOD_MS          20      // Chu kỳ cập nhật PWM của led_alert_task (50 Hz)
#define LED_GREEN_FADE_MS           5000    // Sau 5s yên tĩnh hoàn toàn, LED Xanh lá tắt dần
#define SPEAKER_MIN_HOLD_MS         3000    // Chỉ phát loa bíp nếu Đỏ kéo dài >= 3s
#define SPEAKER_COOLDOWN_MS         30000   // Nghỉ tối thiểu giữa 2 lần bíp loa (30s)

// Thời gian hiệu lực tối đa của lệnh LED từ Backend (3 phút).
// Nếu quá TTL mà không nhận lệnh mới hoặc mất MQTT, tự trả quyền cho FSM biên.
#define SERVER_LED_OVERRIDE_TTL_SEC 180

#define CO2_LIMIT_ALERT_PPM         1000
#define RH_LIMIT_ALERT_PERCENT      65.0f
#define PM25_LIMIT_ALERT_UGM3       35.0f

// =============================================================================
// 6. GIỚI HẠN VẬT LÝ SANITIZER (KHỚP 100% TelemetrySanitizerService.java)
// =============================================================================
// Dữ liệu gửi lên Server PHẢI nằm trong các cận này để không bị gắn cờ SENSOR_MALFUNCTION.
#define SANITIZER_NOISE_MIN_DB      30.0f
#define SANITIZER_NOISE_AVG_MAX_DB  110.0f
#define SANITIZER_NOISE_PEAK_MAX_DB 130.0f
#define SANITIZER_PM_MIN_UGM3       0.0f
#define SANITIZER_PM_MAX_UGM3       1000.0f
#define SANITIZER_TEMP_MIN_C        0.0f
#define SANITIZER_TEMP_MAX_C        60.0f
#define SANITIZER_RH_MIN_PCT        0.0f
#define SANITIZER_RH_MAX_PCT        100.0f
#define SANITIZER_LUX_MIN           0.0f
#define SANITIZER_LUX_MAX           65535.0f
#define SANITIZER_CO2_MIN_PPM       300
#define SANITIZER_CO2_MAX_PPM       5000

// =============================================================================
// 7. CẤU TRÚC BẢN GHI LƯU TRỮ FLASH SPIFFS KHI MẤT MẠNG (ĐÚNG 64 BYTES)
// =============================================================================
typedef struct __attribute__((packed)) {
    uint32_t timestamp;      // Unix Epoch (giây) - 4 bytes
    float    laeq_db;        // Độ ồn LAeq (dBA) - 4 bytes
    float    laeq_bg_db;     // Độ ồn nền LAeq,bg (dBA) - 4 bytes
    float    spl_peak_db;    // Áp suất âm đỉnh (dBA) - 4 bytes
    float    temp;           // Nhiệt độ (°C) - 4 bytes
    float    rh;             // Độ ẩm (%RH) - 4 bytes
    float    lux;            // Ánh sáng (Lux) - 4 bytes
    float    pm25;           // Bụi mịn PM2.5 (ug/m3) - 4 bytes
    float    so2_ppb;        // Khí SO2 (ppb) - 4 bytes
    float    no2_ppb;        // Khí NO2 (ppb) - 4 bytes
    float    voc_ppb;        // Khí VOCs (ppb) - 4 bytes
    uint16_t co2_ppm;        // Khí CO2 (ppm) - 2 bytes
    uint8_t  librarian_spk;  // Trạng thái Loa (0/1) - 1 byte
    uint8_t  alert_flag;     // Cờ cảnh báo khẩn (0/1) - 1 byte
    uint8_t  power_mode;     // Nguồn (1: AC, 0: Pin UPS) - 1 byte
    uint8_t  battery_pct;    // % Pin dự phòng - 1 byte
    char     status[14];     // Mã trạng thái LED - 14 bytes (Tổng = 64 bytes)
} offline_record_64b_t;

// =============================================================================
// 8. CẤU TRÚC DỮ LIỆU ĐO CẢM BIẾN NODE (CHỈ CHỨA SỐ ĐO THÔ - BACKEND TÍNH LCS)
// =============================================================================
typedef struct {
    // --- Âm học I2S (INMP441 + MAX98357A) ---
    float    laeq_db;        // Độ ồn tích phân năng lượng LAeq 1s (dBA)
    float    laeq_bg_db;     // Độ ồn nền LAeq,bg (dBA)
    float    spl_peak_db;    // Áp suất âm đỉnh thực tế Lpeak (dBA)
    float    inst_db;        // Mức tức thời 16ms (dBA)
    bool     tier2_anomaly;  // Cờ dự phòng khi bật lại Tầng 2
    int      librarian_spk;  // 1: Loa đang phát cảnh báo, 0: Tắt

    // --- Vi khí hậu & Ánh sáng I2C (SHT30, BH1750, SCD40) ---
    float    temp;           // Nhiệt độ (°C)
    float    rh;             // Độ ẩm (%RH)
    float    lux;            // Ánh sáng (Lux)
    uint16_t co2_ppm;        // Nồng độ CO2 (ppm)

    // --- Bụi mịn & Khí độc (Sharp GP2Y10 + ADC) ---
    float    pm1_0;
    float    pm25;
    float    pm4_0;
    float    pm10;
    float    so2_ppb;
    float    no2_ppb;
    float    voc_ppb;

    // --- Quản lý Nguồn Pin & Lưu trữ ---
    int      power_mode;     // 1: AC, 0: Pin UPS
    int      battery_pct;    // % Pin (0 - 100%)
    uint32_t offline_cached; // Số gói tin lưu trong Flash chờ đồng bộ
    int      wifi_rssi;      // Cường độ sóng Wi-Fi (dBm)

    // --- Cảnh báo tại chỗ & Hiển thị OLED ---
    int      alert_flag;     // 1: Cảnh báo khẩn cấp, 0: Bình thường
    char     status[24];     // "GREEN_NORMAL", "BLUE_WARNING", "RED_ALERT", "STAFF_DISPATCHED"
    char     alert_msg[256]; // Thông báo log
} sensor_data_t;

/**
 * @brief Kẹp một giá trị float vào đoạn [lo, hi] (dùng chung cho mọi driver/service).
 */
static inline float app_clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}
