#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "app_config.h"

/**
 * @file ota_remote_cfg.h
 * @brief Quản lý Cấu hình Từ xa, NVS Flash, Web Captive Portal & MQTT Commands.
 *
 * Chức năng chính:
 *  1. Lưu/khôi phục cấu hình vận hành trong Flash NVS (không mất khi mất điện).
 *  2. Tự động thăm dò cảm biến I2C đang cắm khi khởi động (Plug-and-Play Bitmask).
 *  3. Tiếp nhận lệnh điều khiển qua MQTT topic `devices/{hardwareId}/command`:
 *     - Lệnh 2 tầng Backend: `{"command":"SET_LED_STATE","led_state":"..."}`.
 *     - Lệnh quản trị từ xa: `{"cmd":"ota"|"config"|"wifi", ...}`.
 *  4. Mở Wi-Fi AP "TQB_NODE_SETUP" kèm Web Portal tại http://192.168.4.1/
 *     để kỹ thuật viên nạp Wi-Fi, Broker URI, MQTT User/Pass, Hardware ID, Vai trò trạm.
 *     (Việc gán Node vào Phòng nào được thực hiện trên giao diện Web Dashboard của Server).
 */

#define SENSOR_MASK_INMP441     (1 << 0)  // Micro I2S INMP441
#define SENSOR_MASK_BH1750      (1 << 1)  // Cảm biến ánh sáng I2C BH1750 (0x23)
#define SENSOR_MASK_LED3        (1 << 2)  // 3 Đèn LED đơn sắc rời (GPIO 1, 2, 42)
#define SENSOR_MASK_SCD40       (1 << 3)  // Cảm biến CO2 Sensirion SCD40 (0x62)
#define SENSOR_MASK_SHT30       (1 << 4)  // Cảm biến Nhiệt ẩm SHT30 (0x44)
#define SENSOR_MASK_PM25        (1 << 5)  // Cảm biến Bụi Sharp GP2Y1014AU0F (GPIO 10, GPIO 3 x1.5)
#define SENSOR_MASK_SPK         (1 << 7)  // Mạch Amply I2S MAX98357A + Loa 1W
#define SENSOR_MASK_OLED        (1 << 8)  // Màn hình OLED 1.3" SH1106 / 0.96" SSD1306 (0x3C)

#define ROLE_MASK_NODE1_TABLE   (SENSOR_MASK_INMP441 | SENSOR_MASK_BH1750 | SENSOR_MASK_LED3)
#define ROLE_MASK_NODE2_COLUMN  (SENSOR_MASK_SCD40 | SENSOR_MASK_BH1750 | SENSOR_MASK_INMP441 | SENSOR_MASK_SPK | SENSOR_MASK_OLED)
#define ROLE_MASK_NODE3_SHELF   (SENSOR_MASK_SHT30 | SENSOR_MASK_BH1750 | SENSOR_MASK_PM25)
#define ROLE_MASK_ALL_SENSORS   (SENSOR_MASK_INMP441 | SENSOR_MASK_BH1750 | SENSOR_MASK_LED3 | SENSOR_MASK_SCD40 | SENSOR_MASK_SHT30 | SENSOR_MASK_PM25 | SENSOR_MASK_SPK | SENSOR_MASK_OLED)

typedef struct {
    char     node_id[64];       // Hardware ID duy nhất (tự sinh từ MAC `ESP32_S3_XXXXXX` hoặc đặt qua NVS)
    uint8_t  node_role;         // 1: Bàn | 2: Cột | 3: Kệ | 4: All Sensors
    uint16_t sensor_mask;       // Bitmask các cảm biến đang kích hoạt
    uint8_t  use_mock_mode;     // 1: Giả lập kiểm thử | 0: Phần cứng thật
    char     wifi_ssid[32];     // Tên mạng Wi-Fi
    char     wifi_pass[64];     // Mật khẩu Wi-Fi
    char     mqtt_uri[128];     // URI Mosquitto Broker (vd: "mqtt://192.168.1.100:1883")
    char     mqtt_user[64];     // MQTT Username (PHẢI trùng node_id theo Mosquitto ACL %u)
    char     mqtt_pass[64];     // MQTT Password / Secret (đủ chỗ cho khóa >= 32 ký tự)
    uint8_t  mqtt_tls_enabled;  // 0: TCP 1883 | 1: MQTTS TLS 8883
} node_runtime_cfg_t;

esp_err_t ota_remote_cfg_init(void);

const node_runtime_cfg_t* ota_remote_cfg_get(void);

void ota_remote_cfg_handle_mqtt_cmd(const char *json_str, int len);

void ota_remote_start_wifi_update(const char *firmware_url);

void ota_remote_start_ap_web_portal(void);
