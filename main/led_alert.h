#pragma once
#include "app_config.h"
#include <stdbool.h>
#include <stddef.h>

/**
 * @file led_alert.h
 * @brief Bộ điều khiển LED Lai 2 Tầng PWM (Core 1, 50 Hz) cho ESP32-S3:
 *
 * - TẦNG 1 (Edge Autonomous FSM — Phản xạ tức thời < 20ms không cần Wi-Fi):
 *   + GPIO 1  (G_LED): Sáng dịu khi yên tĩnh <= 45 dBA rồi tắt dần sau 5s ổn định.
 *   + GPIO 2  (B_LED): Độ sáng tỷ lệ mức ồn 45 - 65 dBA; dịu dần khi tiếng ồn giảm.
 *   + GPIO 42 (R_LED): Nhấp nháy 3 Hz khi vượt 65 dBA (Hysteresis 3 dB, Hold 1.5s/4s).
 *
 * - TẦNG 2 (Server Command Override — Đồng bộ DeviceCommandPublisher Backend):
 *   + Nhận lệnh JSON {"command":"SET_LED_STATE","led_state":"..."} qua MQTT.
 *   + Hỗ trợ 4 trạng thái: NORMAL | WARN_PULSE | CRITICAL_BLINK | STAFF_DISPATCHED.
 *   + Cơ chế Fail-safe: Tự động nhả quyền về Tầng 1 nếu mất MQTT, hết TTL (180s)
 *     hoặc có xung tiếng ồn cực đại (>= 85 dBA) tại chỗ.
 */

// Khởi tạo LEDC PWM 10-bit (5 kHz) cho 3 chân LED G/B/R và Mutex bảo vệ trạng thái
void led_alert_init(void);

// Khởi chạy led_alert_task riêng trên Core 1 (chỉ task này được ghi ra phần cứng LED)
void led_alert_start_task(void);

// Cập nhật mức ồn LAeq/Peak vào máy trạng thái biên & lấy mã trạng thái hiện hành
void led_alert_update_level(float laeq_db, float peak_db, char *status_out);

// Hàm tương thích ngược
void led_alert_set_state(float laeq, char *status_out);

// Lấy chuỗi trạng thái hiện tại an toàn luồng (đã xét cả Server Override nếu đang hiệu lực)
void led_alert_get_status(char *status_out, size_t max_len);

// Kiểm tra xem trạng thái RED_ALERT đã kéo dài đủ lâu để phát loa bíp hay chưa
// (Tự động tắt loa nếu đang ở trạng thái STAFF_DISPATCHED)
bool led_alert_should_beep(void);

// Áp dụng lệnh điều khiển LED từ Backend ("NORMAL", "WARN_PULSE", "CRITICAL_BLINK", "STAFF_DISPATCHED")
void led_alert_apply_server_command(const char *led_state, const char *reason);

// Xóa chế độ ghi đè từ Server (gọi khi mất kết nối MQTT để trả quyền cho FSM biên)
void led_alert_clear_server_override(void);
