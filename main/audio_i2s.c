#include "app_config.h"
#include "audio_i2s.h"
#include "led_alert.h"
#include "ota_remote_cfg.h"
#include "driver/i2s.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <math.h>
#include <string.h>

/**
 * @file audio_i2s.c
 * @brief Driver I2S DMA & Bộ xử lý âm học 2 tầng chuẩn IEC 61672-1 trên ESP32-S3 (Core 1).
 *
 * Kiến trúc:
 *  - I2S0 Rx lấy mẫu liên tục 16 kHz / 256 mẫu mỗi khung (16 ms, 100% duty cycle).
 *  - Bộ lọc trọng số A (IEC 61672-1 Class-1 A-weighting) gồm 3 tầng Biquad nối tiếp (SOS1..SOS3).
 *  - Tầng 1 (Fast Path < 20 ms, độc lập Wi-Fi): Tính mức tức thời & tích phân năng lượng LAeq 1s,
 *    điều khiển LED tại chỗ (<=45 Xanh, 45-65 Lam/Vàng, >65 Đỏ) & còi loa MAX98357A.
 *  - Ring Buffer 2 giây (32,000 mẫu PCM16) trích xuất đặc trưng Crest Factor & Zero-Crossing Rate
 *    cho Tầng 2 (Slow Path YAMNet / Feature Classifier trên Server).
 */

static const char *TAG = "DRV_AUDIO_I2S";
static bool s_i2s_hw_ready = false;
static float s_dc_offset   = 0.0f;
static SemaphoreHandle_t s_audio_mutex = NULL;

// Snapshot 1s chia sẻ an toàn giữa Core 1 (DSP) và Sensor/Publisher Tasks
static float s_snap_laeq_db      = 41.5f;
static float s_snap_peak_db      = 44.5f;
static float s_snap_inst_db      = 41.5f;
static bool  s_snap_tier2_flag   = false;
static float s_laeq_sim_ema      = 41.5f;

// Khởi tạo buffer vòng 2s chỉ khi bật Tầng 2 (tiết kiệm 64 KB SRAM khi tạm tắt AI)
#if ENABLE_TIER2_AUDIO_EVENT
static int16_t  s_audio_ring[AUDIO_RING_BUFFER_SAMPLES];
static uint32_t s_ring_head   = 0;
static uint32_t s_ring_filled = 0;
#endif

// =============================================================================
// BỘ LỌC TRỌNG SỐ A (IEC 61672-1 A-WEIGHTING @ 16 kHz) - 3 TẦNG BIQUAD TDF-II
// =============================================================================
typedef struct {
    float b0, b1, b2, a1, a2;
    float w1, w2;
} biquad_t;

static biquad_t s_a_weight_sos[3] = {
    // SOS1: High-pass 20.6 Hz (2 cực thực tại -2*pi*f1)
    { 0.9919596059f, -1.9839192118f, 0.9919596059f, -1.9838867573f, 0.9839516664f, 0.0f, 0.0f },
    // SOS2: Mid-band shaping (107.7 Hz & 737.9 Hz)
    { 0.8553743023f, -1.7107486045f, 0.8553743023f, -1.7055096337f, 0.7159875753f, 0.0f, 0.0f },
    // SOS3: Low-pass 12.2 kHz (Matched-z @ 16 kHz, chuẩn hóa 0 dB tại 1 kHz)
    { 1.2255583374f,  0.0000000000f, 0.0000000000f, -0.0166472434f, 0.0000692827f, 0.0f, 0.0f }
};

static inline float biquad_step(biquad_t *s, float x) {
    float y = s->b0 * x + s->w1;
    s->w1 = s->b1 * x - s->a1 * y + s->w2;
    s->w2 = s->b2 * x - s->a2 * y;
    return y;
}

static inline float a_weight_process(float x) {
    float y = biquad_step(&s_a_weight_sos[0], x);
    y = biquad_step(&s_a_weight_sos[1], y);
    y = biquad_step(&s_a_weight_sos[2], y);
    return y;
}

static float random_range(float min, float max) {
    uint32_t r = esp_random();
    float ratio = (float)r / (float)UINT32_MAX;
    return min + ratio * (max - min);
}

static float random_gaussian(float mean, float stddev) {
    float u1 = ((float)esp_random() + 1.0f) / ((float)UINT32_MAX + 1.0f);
    float u2 = ((float)esp_random() + 1.0f) / ((float)UINT32_MAX + 1.0f);
    float z0 = sqrtf(-2.0f * logf(u1)) * cosf(2.0f * (float)M_PI * u2);
    return mean + z0 * stddev;
}

static float clamp_f(float val, float min_v, float max_v) {
    if (val < min_v) return min_v;
    if (val > max_v) return max_v;
    return val;
}

// =============================================================================
// 1. KHỞI TẠO NGOẠI VI I2S0 (MICRO INMP441) VÀ I2S1 (LOA MAX98357A)
// =============================================================================
void audio_i2s_init(void) {
    if (s_audio_mutex == NULL) {
        s_audio_mutex = xSemaphoreCreateMutex();
    }

    // --- A. Cấu hình I2S0 Rx: Micro MEMS INMP441 (32-bit slot, 24-bit data, 16kHz) ---
    i2s_config_t mic_conf = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
        .sample_rate = AUDIO_SAMPLE_RATE_HZ,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT, // Chân L/R của INMP441 nối GND -> Kênh Trái
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 6,
        .dma_buf_len = AUDIO_DMA_FRAME_SAMPLES,
        .use_apll = false
    };
    i2s_pin_config_t mic_pins = {
        .bck_io_num = I2S_MIC_SCK_PIN,
        .ws_io_num = I2S_MIC_WS_PIN,
        .data_out_num = I2S_PIN_NO_CHANGE,
        .data_in_num = I2S_MIC_SD_PIN
    };

    // --- B. Cấu hình I2S1 Tx: Mạch giải mã MAX98357A Class-D + Loa 1W (16-bit, 16kHz) ---
    i2s_config_t spk_conf = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
        .sample_rate = AUDIO_SAMPLE_RATE_HZ,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 4,
        .dma_buf_len = AUDIO_DMA_FRAME_SAMPLES,
        .use_apll = false,
        .tx_desc_auto_clear = true
    };
    i2s_pin_config_t spk_pins = {
        .bck_io_num = I2S_SPK_BCLK_PIN,
        .ws_io_num = I2S_SPK_LRC_PIN,
        .data_out_num = I2S_SPK_DIN_PIN,
        .data_in_num = I2S_PIN_NO_CHANGE
    };

    if (i2s_driver_install((i2s_port_t)I2S_MIC_PORT, &mic_conf, 0, NULL) == ESP_OK &&
        i2s_set_pin((i2s_port_t)I2S_MIC_PORT, &mic_pins) == ESP_OK &&
        i2s_driver_install((i2s_port_t)I2S_SPK_PORT, &spk_conf, 0, NULL) == ESP_OK &&
        i2s_set_pin((i2s_port_t)I2S_SPK_PORT, &spk_pins) == ESP_OK) {
        s_i2s_hw_ready = true;
        ESP_LOGI(TAG, "Da khoi tao I2S DMA Dual-Tier: INMP441 (16kHz, 16ms frame) & MAX98357A");
    } else {
        ESP_LOGE(TAG, "Loi khoi tao Driver I2S!");
    }
}

// =============================================================================
// 2. PHÁT SÓNG ÂM BÁO ĐỘNG BÍP ~1000 HZ RA LOA 1W
// =============================================================================
void audio_i2s_play_alert_tone(void) {
    if (!s_i2s_hw_ready) return;

    int16_t tone_buf[256];
    for (int i = 0; i < 256; i++) {
        tone_buf[i] = ((i / 8) % 2 == 0) ? 6500 : -6500;
    }

    size_t bytes_written = 0;
    for (int cycle = 0; cycle < 10; cycle++) {
        i2s_write((i2s_port_t)I2S_SPK_PORT, tone_buf, sizeof(tone_buf), &bytes_written, pdMS_TO_TICKS(20));
    }
}

// =============================================================================
// 3. TASK DSP ÂM HỌC LIÊN TỤC TRÊN CORE 1 (16ms FRAME, 100% DUTY CYCLE)
// =============================================================================
static void audio_dsp_task(void *pvParameters) {
    int32_t i2s_raw[AUDIO_DMA_FRAME_SAMPLES];
    double sec_energy_sum = 0.0;
    uint32_t sec_sample_count = 0;
    float sec_peak_abs = 0.0f;
    uint32_t frame_counter = 0;
    int64_t last_beep_us = 0;
#if ENABLE_PERF_PROFILING
    int64_t perf_dsp_sum_us = 0;
    int64_t perf_dsp_max_us = 0;
    uint32_t perf_frames = 0;
#endif

    ESP_LOGI(TAG, "Audio DSP Task bat dau tren Core %d (IEC 61672-1 A-weighting + LAeq 1s)", xPortGetCoreID());

    while (1) {
        const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
        bool is_mock = (cfg != NULL) ? (cfg->use_mock_mode != 0) : (USE_MOCK_SENSOR_MODE != 0);

        if (!s_i2s_hw_ready || is_mock) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        size_t bytes_read = 0;
        if (i2s_read((i2s_port_t)I2S_MIC_PORT, i2s_raw, sizeof(i2s_raw), &bytes_read, pdMS_TO_TICKS(50)) != ESP_OK || bytes_read == 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        int samples = (int)(bytes_read / sizeof(int32_t));
#if ENABLE_PERF_PROFILING
        int64_t frame_t0_us = esp_timer_get_time();
#endif
        double frame_energy_sum = 0.0;
        float frame_peak_abs = 0.0f;

        for (int i = 0; i < samples; i++) {
            // Dữ liệu 24-bit của INMP441 nằm ở 24 bit cao của khung 32-bit
            int32_t s24 = (i2s_raw[i] >> 8);
            float norm_x = (float)s24 / 8388608.0f;

            // Lọc thông cao bậc 1 loại bỏ thành phần DC và trôi điểm 0
            s_dc_offset = 0.995f * s_dc_offset + 0.005f * norm_x;
            float clean = norm_x - s_dc_offset;

#if ENABLE_TIER2_AUDIO_EVENT
            // Lưu PCM16 vào Ring Buffer 2 giây cho Tầng 2
            float pcm_scaled = clamp_f(clean * 32767.0f, -32768.0f, 32767.0f);
            if (s_audio_mutex != NULL && xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(2)) == pdTRUE) {
                s_audio_ring[s_ring_head] = (int16_t)pcm_scaled;
                s_ring_head = (s_ring_head + 1U) % AUDIO_RING_BUFFER_SAMPLES;
                if (s_ring_filled < AUDIO_RING_BUFFER_SAMPLES) {
                    s_ring_filled++;
                }
                xSemaphoreGive(s_audio_mutex);
            }
#endif

            // Áp dụng bộ lọc trọng số A IEC 61672-1
            float y_a = a_weight_process(clean);
            frame_energy_sum += (double)(y_a * y_a);
            float abs_y = fabsf(y_a);
            if (abs_y > frame_peak_abs) {
                frame_peak_abs = abs_y;
            }
        }

        // Quy đổi độ nhạy INMP441 (-26 dBFS @ 94 dB SPL => 0 dBFS = 120 dB SPL)
        double frame_mean_sq = frame_energy_sum / (double)samples;
        float inst_db = (frame_mean_sq > 1e-12) ? (10.0f * log10f((float)frame_mean_sq) + 120.0f) : 30.0f;
        float frame_peak_db = (frame_peak_abs > 1e-6f) ? (20.0f * log10f(frame_peak_abs) + 120.0f) : 30.0f;
        inst_db = clamp_f(inst_db, 30.0f, 110.0f);
        frame_peak_db = clamp_f(frame_peak_db, inst_db, 130.0f);

        if (frame_peak_abs > sec_peak_abs) {
            sec_peak_abs = frame_peak_abs;
        }
        sec_energy_sum += frame_energy_sum;
        sec_sample_count += (uint32_t)samples;
        frame_counter++;

        bool have_1s_update = false;
        float laeq_1s = 30.0f;
        float peak_1s = 30.0f;
        bool tier2_flag = false;

        if (frame_counter >= AUDIO_LAEQ_WINDOW_FRAMES && sec_sample_count > 0) {
            double sec_mean_sq = sec_energy_sum / (double)sec_sample_count;
            laeq_1s = (sec_mean_sq > 1e-12) ? (10.0f * log10f((float)sec_mean_sq) + 120.0f) : 30.0f;
            peak_1s = (sec_peak_abs > 1e-6f) ? (20.0f * log10f(sec_peak_abs) + 120.0f) : 30.0f;

            laeq_1s = clamp_f(laeq_1s, 30.0f, 110.0f);
            peak_1s = clamp_f(peak_1s, laeq_1s, 130.0f);
            tier2_flag = (ENABLE_TIER2_AUDIO_EVENT != 0) &&
                         ((laeq_1s >= AUDIO_TIER2_TRIGGER_DB) || (peak_1s >= AUDIO_TIER2_PEAK_TRIGGER_DB));
            have_1s_update = true;

            sec_energy_sum = 0.0;
            sec_sample_count = 0;
            sec_peak_abs = 0.0f;
            frame_counter = 0;
        }

        // Chỉ giữ s_audio_mutex trong thời gian cực ngắn để cập nhật snapshot dùng chung
        float snap_laeq_for_peak = s_snap_laeq_db;
        if (s_audio_mutex != NULL && xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            s_snap_inst_db = inst_db;
            if (have_1s_update) {
                s_snap_laeq_db = laeq_1s;
                s_snap_peak_db = peak_1s;
                s_snap_tier2_flag = tier2_flag;
            }
            snap_laeq_for_peak = s_snap_laeq_db;
            xSemaphoreGive(s_audio_mutex);
        }

        // Gọi led_alert_update_level() SAU KHI đã nhả s_audio_mutex để tránh khóa chéo
        if (have_1s_update) {
            led_alert_update_level(laeq_1s, peak_1s, NULL);
        } else if (frame_peak_db >= NOISE_PEAK_INSTANT_DB) {
            // Xung đỉnh lớn đột ngột -> báo ngay cho led_alert_task trong < 20ms
            led_alert_update_level(snap_laeq_for_peak, frame_peak_db, NULL);
        }
#if ENABLE_PERF_PROFILING
        int64_t dsp_us = esp_timer_get_time() - frame_t0_us;
        perf_dsp_sum_us += dsp_us;
        if (dsp_us > perf_dsp_max_us) {
            perf_dsp_max_us = dsp_us;
        }
        perf_frames++;
        if (perf_frames >= (uint32_t)(PERF_LOG_PERIOD_SEC * AUDIO_LAEQ_WINDOW_FRAMES)) {
            ESP_LOGI(TAG, "[PERF][audio_dsp_task] avg_frame=%lldus max_frame=%lldus | HWM=%uB",
                     (long long)(perf_dsp_sum_us / (int64_t)perf_frames),
                     (long long)perf_dsp_max_us,
                     (unsigned int)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
            perf_dsp_sum_us = 0;
            perf_dsp_max_us = 0;
            perf_frames = 0;
        }
#endif
        (void)last_beep_us;
    }
}

void audio_i2s_start_dsp_task(void) {
    xTaskCreatePinnedToCore(
        audio_dsp_task,
        "audio_dsp_task",
        6144,
        NULL,
        6,
        NULL,
        CORE_APP_DSP
    );
}

void audio_i2s_get_snapshot(float *laeq_out, float *spl_peak_out, float *inst_out, bool *anomaly_out) {
    bool locked = (s_audio_mutex != NULL && xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(20)) == pdTRUE);
    if (laeq_out) *laeq_out = s_snap_laeq_db;
    if (spl_peak_out) *spl_peak_out = s_snap_peak_db;
    if (inst_out) *inst_out = s_snap_inst_db;
    if (anomaly_out) *anomaly_out = s_snap_tier2_flag;
    if (locked) {
        xSemaphoreGive(s_audio_mutex);
    }
}

bool audio_i2s_export_ring_summary(float *crest_factor_db_out, float *zcr_out, float *laeq_out, float *peak_out) {
#if !ENABLE_TIER2_AUDIO_EVENT
    if (crest_factor_db_out) *crest_factor_db_out = 0.0f;
    if (zcr_out) *zcr_out = 0.0f;
    if (laeq_out) *laeq_out = s_snap_laeq_db;
    if (peak_out) *peak_out = s_snap_peak_db;
    return false;
#else
    if (s_audio_mutex != NULL) {
        xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(30));
    }

    uint32_t n = s_ring_filled;
    float laeq = s_snap_laeq_db;
    float peak_db = s_snap_peak_db;

    if (n < 64) {
        if (s_audio_mutex != NULL) {
            xSemaphoreGive(s_audio_mutex);
        }
        if (crest_factor_db_out) *crest_factor_db_out = fmaxf(0.0f, peak_db - laeq);
        if (zcr_out) *zcr_out = 0.10f;
        if (laeq_out) *laeq_out = laeq;
        if (peak_out) *peak_out = peak_db;
        return false;
    }

    double sum_sq = 0.0;
    int32_t max_abs = 0;
    uint32_t zero_crossings = 0;
    uint32_t start = (s_ring_head + AUDIO_RING_BUFFER_SAMPLES - n) % AUDIO_RING_BUFFER_SAMPLES;
    int16_t prev = s_audio_ring[start];
    sum_sq += (double)prev * (double)prev;
    max_abs = (prev >= 0) ? prev : -prev;

    for (uint32_t i = 1; i < n; i++) {
        uint32_t idx = (start + i) % AUDIO_RING_BUFFER_SAMPLES;
        int16_t cur = s_audio_ring[idx];
        sum_sq += (double)cur * (double)cur;
        int32_t a = (cur >= 0) ? cur : -cur;
        if (a > max_abs) max_abs = a;
        if ((prev >= 0 && cur < 0) || (prev < 0 && cur >= 0)) {
            zero_crossings++;
        }
        prev = cur;
    }

    if (s_audio_mutex != NULL) {
        xSemaphoreGive(s_audio_mutex);
    }

    double rms = sqrt(sum_sq / (double)n);
    float crest = (rms > 1.0 && (double)max_abs >= rms) ? (20.0f * log10f((float)max_abs / (float)rms)) : 0.0f;
    float zcr = (float)zero_crossings / (float)(n - 1);

    if (crest_factor_db_out) *crest_factor_db_out = crest;
    if (zcr_out) *zcr_out = zcr;
    if (laeq_out) *laeq_out = laeq;
    if (peak_out) *peak_out = peak_db;
    return true;
#endif
}

void audio_i2s_read_levels(float *laeq_out, float *spl_peak_out) {
    audio_i2s_get_snapshot(laeq_out, spl_peak_out, NULL, NULL);
}

// =============================================================================
// 4. ĐIỀU PHỐI ÂM THANH (PHẦN CỨNG THẬT CORE 1 VS GIẢ LẬP KIỂM THỬ)
// =============================================================================
void audio_i2s_process(sensor_data_t *data, bool is_mock) {
    if (!data) return;

    if (!is_mock && s_i2s_hw_ready) {
        audio_i2s_get_snapshot(&data->laeq_db, &data->spl_peak_db, &data->inst_db, &data->tier2_anomaly);
        data->laeq_bg_db = 40.5f;
        data->librarian_spk = led_alert_should_beep() ? 1 : 0;
        return;
    }

    // --- CHẾ ĐỘ MÔ PHỎNG / TEST: Tích phân năng lượng LAeq trên miền tuyến tính ---
    float sim_inst = random_gaussian(42.2f, 1.8f);
    sim_inst = clamp_f(sim_inst, 30.0f, 110.0f);

    double e_prev = pow(10.0, 0.1 * (double)s_laeq_sim_ema);
    double e_inst = pow(10.0, 0.1 * (double)sim_inst);
    s_laeq_sim_ema = (float)(10.0 * log10(0.85 * e_prev + 0.15 * e_inst));
    s_laeq_sim_ema = clamp_f(s_laeq_sim_ema, 30.0f, 110.0f);

    data->inst_db     = sim_inst;
    data->laeq_db     = s_laeq_sim_ema;
    data->laeq_bg_db  = 40.2f;
    data->spl_peak_db = clamp_f(fmaxf(sim_inst, s_laeq_sim_ema) + random_range(1.5f, 4.0f), data->laeq_db, 130.0f);
    data->tier2_anomaly = (ENABLE_TIER2_AUDIO_EVENT != 0) &&
                          ((data->laeq_db >= AUDIO_TIER2_TRIGGER_DB) || (data->spl_peak_db >= AUDIO_TIER2_PEAK_TRIGGER_DB));
    data->librarian_spk = led_alert_should_beep() ? 1 : 0;
}

void audio_i2s_mock_process(sensor_data_t *data) {
    const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
    bool is_mock = (cfg != NULL) ? (cfg->use_mock_mode != 0) : false;
    audio_i2s_process(data, is_mock);
}
