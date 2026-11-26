#pragma once
#include "app_config.h"
#include <stdint.h>
#include <stdbool.h>

/**
 * @file mock_sensor.h
 * @brief Bộ điều phối Cảm biến Đa tốc độ & Cơ chế Plug-and-Play (Sensor Manager):
 *        - Khi USE_MOCK_SENSOR_MODE = 1: Tự sinh số liệu môi trường giả lập.
 *        - Khi USE_MOCK_SENSOR_MODE = 0: Đọc trực tiếp 100% cảm biến phần cứng thật trên PCB.
 *        - Firmware chỉ thu nhận & gửi số đo thô; Backend tính toàn bộ điểm tiện nghi (Comfort Score).
 */

void mock_sensor_init(sensor_data_t *data);

// Cập nhật dữ liệu cảm biến theo tick 1 giây
// Trả về true nếu phát hiện đổi trạng thái hoặc vượt ngưỡng cần gửi MQTT ngay
bool mock_sensor_update_multirate(sensor_data_t *data, uint32_t tick_sec);
