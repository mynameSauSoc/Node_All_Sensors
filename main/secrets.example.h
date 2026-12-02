#pragma once

/**
 * @file secrets.example.h
 * @brief Mẫu file cấu hình mật khẩu Wi-Fi & MQTT Broker (copy thành main/secrets.h để build local).
 *
 * LƯU Ý BẢO MẬT & MOSQUITTO ACL:
 * - File main/secrets.h nằm trong .gitignore, TUYỆT ĐỐI KHÔNG push lên Git.
 * - Mosquitto bật `allow_anonymous false` và quy tắc ACL `devices/%u/...`:
 *   + SECRET_MQTT_USER PHẢI trùng khớp với Hardware ID của trạm (vd: Node_All_Sensors hoặc ESP32_ROOM_101).
 *   + SECRET_MQTT_PASS PHẢI khớp với `MQTT_DEVICE_PASSWORD` trên Mosquitto (mặc định dev: CHANGE_ME_LOCAL_DEV_DEVICE).
 * - Có thể bỏ qua bước tạo secrets.h và cấu hình trực tiếp qua Wi-Fi AP "TQB_NODE_SETUP" tại http://192.168.4.1/.
 */

// Tùy chọn: Để trống hoặc bỏ comment nếu muốn gắn tên cố định (vd "Node_All_Sensors") khi build local.
// Nếu không khai báo, mạch tự lấy địa chỉ MAC gốc của chip (vd "ESP32_S3_A1B2C3").
// #define SECRET_HARDWARE_ID    "Node_All_Sensors"
#define SECRET_WIFI_SSID      "TEN_WIFI_THU_VIEN"
#define SECRET_WIFI_PASS      "MAT_KHAU_WIFI_THU_VIEN"
#define SECRET_MQTT_URI       "mqtt://192.168.1.100:1883"
#define SECRET_MQTT_USER      "Node_All_Sensors"
#define SECRET_MQTT_PASS      "CHANGE_ME_LOCAL_DEV_DEVICE"
#define SECRET_AP_SETUP_PASS  "TQB_Setup_2026"
