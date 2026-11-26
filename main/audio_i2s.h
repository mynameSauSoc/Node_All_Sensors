#pragma once
#include "app_config.h"

/**
 * @file audio_i2s.h
 * @brief Driver Bus Âm thanh I2S DMA Kép trên ESP32-S3 (Kiến trúc Phản xạ 2 Tầng):
 *        1. Micro INMP441 (I2S0 Rx DMA): SCK=GPIO4, WS=GPIO5, SD=GPIO6.
 *           Thu âm liên tục 24-bit @ 16 kHz (khung DMA 16ms), lọc A-weighting IIR bậc 6 (IEC 61672-1),
 *           tích phân năng lượng LAeq 1 giây & true Lpeak, lưu Ring Buffer 2 giây (32,000 mẫu).
 *        2. Mạch giải mã MAX98357A Class-D + Loa 1W (I2S1 Tx DMA): BCLK=GPIO15, LRC=GPIO16, DIN=GPIO7.
 *           Phản xạ Tầng 1 (< 20ms, độc lập Wi-Fi): chớp LED Đỏ & phát âm khi vượt 65 dBA.
 */

// Khởi tạo ngoại vi I2S0 Rx (Micro) và I2S1 Tx (Loa) + Mutex bảo vệ snapshot
void audio_i2s_init(void);

// Khởi chạy Task DSP âm học liên tục trên Core 1 (CORE_APP_DSP, Priority 6)
void audio_i2s_start_dsp_task(void);

// Lấy snapshot 1s mới nhất từ Task DSP (laeq, peak, tức thời 16ms, cờ kích hoạt Tầng 2)
void audio_i2s_get_snapshot(float *laeq_out, float *spl_peak_out, float *inst_out, bool *anomaly_out);

// Trích xuất đặc trưng từ Ring Buffer 2s phục vụ Tầng 2 (Slow Path YAMNet / Feature Classifier)
bool audio_i2s_export_ring_summary(float *crest_factor_db_out, float *zcr_out, float *laeq_out, float *peak_out);

// Đọc nhanh mức âm học hiện hành (tương thích ngược)
void audio_i2s_read_levels(float *laeq_out, float *spl_peak_out);

// Hàm điều phối xử lý âm thanh (chạy phần cứng thật từ Task DSP Core 1 hoặc chế độ mô phỏng)
void audio_i2s_process(sensor_data_t *data, bool is_mock);

// Tương thích ngược với tên hàm cũ
void audio_i2s_mock_process(sensor_data_t *data);

// Phát chuỗi âm báo động bíp ~1000Hz ra Loa 1W
void audio_i2s_play_alert_tone(void);
