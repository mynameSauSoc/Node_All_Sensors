#include "app_config.h"
#include "mock_sensor.h"
#include "ota_remote_cfg.h"
#include "audio_i2s.h"
#include "led_alert.h"
#include "offline_storage.h"
#include "drv_i2c_sensors.h"
#include "drv_adc_sensors.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

/**
 * @file mock_sensor.c
 * @brief Điều phối Thu thập Cảm biến Đa tốc độ & Quản lý Cảnh báo Biên:
 *        - Chu kỳ 1s : Đồng bộ âm học I2S, máy trạng thái LED 2 tầng, loa bíp răn đe.
 *        - Chu kỳ 5s : Ánh sáng BH1750 & cập nhật màn hình OLED tại chỗ.
 *        - Chu kỳ 10s: Nhiệt/ẩm SHT30, CO2 SCD40, khí độc & trạng thái nguồn UPS.
 *        - Chu kỳ 30s: Bụi mịn Sharp GP2Y1014AU0F.
 *
 *        Firmware chỉ thu nhận số đo thô đã kẹp chuẩn vật lý Sanitizer;
 *        Backend Spring Boot tính toàn bộ Điểm Tiện Nghi (Comfort Score).
 */

static int64_t s_last_spk_beep_us = 0;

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

void mock_sensor_init(sensor_data_t *data) {
    if (!data) return;
    memset(data, 0, sizeof(sensor_data_t));

    data->laeq_db        = 41.5f;
    data->laeq_bg_db     = 40.2f;
    data->spl_peak_db    = 44.8f;
    data->inst_db        = 41.5f;
    data->tier2_anomaly  = false;
    data->librarian_spk  = 0;

    data->temp           = 24.8f;
    data->rh             = 54.0f;
    data->lux            = 465.0f;
    data->co2_ppm        = 580;

    data->pm1_0          = 7.4f;
    data->pm25           = 13.5f;
    data->pm4_0          = 15.5f;
    data->pm10           = 18.2f;

    data->so2_ppb        = 3.1f;
    data->no2_ppb        = 4.2f;
    data->voc_ppb        = 112.0f;

    data->power_mode     = 1; // AC
    data->battery_pct    = 98;
    data->offline_cached = 0;
    data->wifi_rssi      = -55;

    data->alert_flag     = 0;
    strcpy(data->status, "GREEN_NORMAL");
    strcpy(data->alert_msg, "He thong hoat dong binh thuong - Khong gian yen tinh dat chuan");
}

bool mock_sensor_update_multirate(sensor_data_t *data, uint32_t tick_sec) {
    if (!data) return false;

    int prev_alert = data->alert_flag;
    char prev_status[24];
    snprintf(prev_status, sizeof(prev_status), "%s", data->status);

    const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
    uint16_t mask = (cfg != NULL) ? cfg->sensor_mask : ROLE_MASK_ALL_SENSORS;
    bool is_mock  = (cfg != NULL) ? (cfg->use_mock_mode != 0) : (USE_MOCK_SENSOR_MODE != 0);
#if ENABLE_PERF_PROFILING
    int64_t t_lux_us = 0, t_oled_us = 0, t_scd_us = 0, t_sht_us = 0, t_pm_us = 0;
#endif

    // -------------------------------------------------------------------------
    // 1. NHÓM ĐO TỨC THỜI (MỖI 1 GIÂY): Âm thanh I2S INMP441 & LED 2 tầng
    // -------------------------------------------------------------------------
    if (mask & SENSOR_MASK_INMP441) {
        audio_i2s_process(data, is_mock);
    } else {
        data->laeq_db       = SANITIZER_NOISE_MIN_DB;
        data->spl_peak_db   = SANITIZER_NOISE_MIN_DB;
        data->inst_db       = SANITIZER_NOISE_MIN_DB;
        data->tier2_anomaly = false;
        data->librarian_spk = 0;
    }

    if (mask & SENSOR_MASK_LED3) {
        if (is_mock) {
            led_alert_update_level(data->laeq_db, data->spl_peak_db, data->status);
        } else {
            // Phần cứng thật: audio_dsp_task đã nạp vào led_alert_update_level, ở đây chỉ đọc trạng thái
            led_alert_get_status(data->status, sizeof(data->status));
        }
    } else {
        strcpy(data->status, "GREEN_NORMAL");
    }

    // Loa 1W phát bíp răn đe ngoài luồng DMA (cooldown 30s; tự tắt khi STAFF_DISPATCHED)
    if ((mask & SENSOR_MASK_SPK) && led_alert_should_beep()) {
        int64_t now_us = esp_timer_get_time();
        if (s_last_spk_beep_us == 0 || (now_us - s_last_spk_beep_us) >= (int64_t)SPEAKER_COOLDOWN_MS * 1000LL) {
            s_last_spk_beep_us = now_us;
            audio_i2s_play_alert_tone();
        }
    }

    // -------------------------------------------------------------------------
    // 2. NHÓM ĐO MỖI 5 GIÂY: Độ rọi ánh sáng BH1750 (I2C 0x23) & OLED
    // -------------------------------------------------------------------------
    if (tick_sec % LUX_SAMPLE_PERIOD_SEC == 0) {
        if (mask & SENSOR_MASK_BH1750) {
            if (!is_mock) {
#if ENABLE_PERF_PROFILING
                int64_t t0 = esp_timer_get_time();
#endif
                float read_lux = 0.0f;
                if (drv_bh1750_read_lux(&read_lux) == ESP_OK) {
                    data->lux = app_clampf(read_lux, SANITIZER_LUX_MIN, SANITIZER_LUX_MAX);
                }
#if ENABLE_PERF_PROFILING
                t_lux_us = esp_timer_get_time() - t0;
#endif
            } else {
                data->lux = app_clampf(roundf(random_gaussian(465.0f, 8.0f)),
                                       SANITIZER_LUX_MIN, SANITIZER_LUX_MAX);
            }
        }

        if (mask & SENSOR_MASK_OLED) {
#if ENABLE_PERF_PROFILING
            int64_t t0 = esp_timer_get_time();
#endif
            drv_oled_update(data);
#if ENABLE_PERF_PROFILING
            t_oled_us = esp_timer_get_time() - t0;
#endif
        }
    }

    // -------------------------------------------------------------------------
    // 3. NHÓM ĐO MỖI 10 GIÂY: Vi khí hậu SHT30, CO2 SCD40, Khí độc & Nguồn UPS
    // -------------------------------------------------------------------------
    if (tick_sec % ENV_GAS_SAMPLE_PERIOD_SEC == 0) {
        if (mask & SENSOR_MASK_SCD40) {
            if (!is_mock) {
#if ENABLE_PERF_PROFILING
                int64_t t0 = esp_timer_get_time();
#endif
                uint16_t read_co2 = 0;
                float scd_t = 0.0f, scd_rh = 0.0f;
                if (drv_scd40_read_measurement(&read_co2, &scd_t, &scd_rh) == ESP_OK && read_co2 > 0) {
                    data->co2_ppm = read_co2;
                    if (!(mask & SENSOR_MASK_SHT30) && scd_t > 0.0f) {
                        data->temp = app_clampf(scd_t, SANITIZER_TEMP_MIN_C, SANITIZER_TEMP_MAX_C);
                        data->rh   = app_clampf(scd_rh, SANITIZER_RH_MIN_PCT, SANITIZER_RH_MAX_PCT);
                    }
                }
#if ENABLE_PERF_PROFILING
                t_scd_us = esp_timer_get_time() - t0;
#endif
            } else {
                float sim_co2 = app_clampf(random_gaussian(580.0f, 15.0f),
                                           (float)SANITIZER_CO2_MIN_PPM, (float)SANITIZER_CO2_MAX_PPM);
                data->co2_ppm = (uint16_t)sim_co2;
            }
        }

        if (mask & SENSOR_MASK_SHT30) {
            if (!is_mock) {
#if ENABLE_PERF_PROFILING
                int64_t t0 = esp_timer_get_time();
#endif
                float t = 0.0f, rh = 0.0f;
                if (drv_sht30_read_temp_rh(&t, &rh) == ESP_OK) {
                    data->temp = app_clampf(t, SANITIZER_TEMP_MIN_C, SANITIZER_TEMP_MAX_C);
                    data->rh   = app_clampf(rh, SANITIZER_RH_MIN_PCT, SANITIZER_RH_MAX_PCT);
                    drv_sht30_set_heater(rh > 90.0f);
                }
#if ENABLE_PERF_PROFILING
                t_sht_us = esp_timer_get_time() - t0;
#endif
            } else {
                float t_sim = 24.8f + 0.4f * sinf((float)tick_sec * 0.02f) + random_range(-0.1f, 0.1f);
                float rh_sim = 53.5f + 1.2f * cosf((float)tick_sec * 0.015f) + random_range(-0.3f, 0.3f);
                data->temp = app_clampf(roundf(t_sim * 10.0f) / 10.0f, SANITIZER_TEMP_MIN_C, SANITIZER_TEMP_MAX_C);
                data->rh   = app_clampf(roundf(rh_sim * 10.0f) / 10.0f, SANITIZER_RH_MIN_PCT, SANITIZER_RH_MAX_PCT);
            }
        }

        if (mask & SENSOR_MASK_GAS) {
            if (!is_mock) {
                drv_gas_sensors_read(&data->so2_ppb, &data->no2_ppb, &data->voc_ppb);
            } else {
                data->so2_ppb = random_range(2.8f, 4.0f);
                data->no2_ppb = random_range(3.5f, 4.8f);
                data->voc_ppb = random_range(105.0f, 125.0f);
            }
        }

        if (!is_mock) {
            drv_ups_power_read(&data->power_mode, &data->battery_pct);
        } else {
            data->power_mode  = 1;
            data->battery_pct = 98;
        }
    }

    // -------------------------------------------------------------------------
    // 4. NHÓM ĐO MỖI 30 GIÂY: Bụi mịn Sharp GP2Y1014AU0F
    // -------------------------------------------------------------------------
    if (tick_sec % PM25_SAMPLE_PERIOD_SEC == 0) {
        if (mask & SENSOR_MASK_PM25) {
            if (!is_mock) {
#if ENABLE_PERF_PROFILING
                int64_t t0 = esp_timer_get_time();
#endif
                drv_dust_read_all_fractions(&data->pm1_0, &data->pm25, &data->pm4_0, &data->pm10);
#if ENABLE_PERF_PROFILING
                t_pm_us = esp_timer_get_time() - t0;
#endif
            } else {
                float sim_pm25 = app_clampf(random_gaussian(13.2f, 1.5f),
                                            SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
                data->pm25  = roundf(sim_pm25 * 10.0f) / 10.0f;
                data->pm1_0 = app_clampf(roundf(data->pm25 * 0.55f * 10.0f) / 10.0f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
                data->pm4_0 = app_clampf(roundf(data->pm25 * 1.15f * 10.0f) / 10.0f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
                data->pm10  = app_clampf(roundf(data->pm25 * 1.35f * 10.0f) / 10.0f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
            }
        }
    }

#if ENABLE_PERF_PROFILING
    if (tick_sec % PERF_LOG_PERIOD_SEC == 0) {
        ESP_LOGI("PERF_SNS", "lux=%lldus oled=%lldus scd40=%lldus sht30=%lldus pm25=%lldus",
                 (long long)t_lux_us, (long long)t_oled_us,
                 (long long)t_scd_us, (long long)t_sht_us, (long long)t_pm_us);
    }
#endif

    // -------------------------------------------------------------------------
    // 5. KIỂM TRA NGƯỠNG CẢNH BÁO TẠI BIÊN (CHỐNG DỘI SPAM MQTT)
    // -------------------------------------------------------------------------
    data->offline_cached = offline_storage_get_count();

    bool is_red_state = (strcmp(data->status, "RED_ALERT") == 0);
    bool env_exceed   = (((mask & SENSOR_MASK_SCD40) && data->co2_ppm > CO2_LIMIT_ALERT_PPM) ||
                         ((mask & (SENSOR_MASK_SHT30 | SENSOR_MASK_SCD40)) && data->rh > RH_LIMIT_ALERT_PERCENT) ||
                         ((mask & SENSOR_MASK_PM25) && data->pm25 > PM25_LIMIT_ALERT_UGM3));

    const char *node_id = (cfg != NULL && strlen(cfg->node_id) > 0) ? cfg->node_id : "ESP32_S3_NODE";

    if (is_red_state) {
        data->alert_flag = 1;
        snprintf(data->alert_msg, sizeof(data->alert_msg),
                 "[CANH BAO DO - %s] Do on %.1f dBA / Dinh %.1f dBA (> 65 dBA) -> LED Do nhay %d Hz!",
                 node_id, data->laeq_db, data->spl_peak_db, LED_BLINK_FREQ_HZ);
    } else if (env_exceed) {
        data->alert_flag = 1;
        snprintf(data->alert_msg, sizeof(data->alert_msg),
                 "[CANH BAO VI KHI HAU - %s] CO2=%u ppm, Am=%.1f%%, PM2.5=%.1f ug/m3",
                 node_id, data->co2_ppm, data->rh, data->pm25);
    } else if (strcmp(data->status, "STAFF_DISPATCHED") == 0) {
        data->alert_flag = 0;
        snprintf(data->alert_msg, sizeof(data->alert_msg),
                 "[DA TIEP NHAN - %s] Thu thu dang xu ly su co (%.1f dBA)",
                 node_id, data->laeq_db);
    } else if (strcmp(data->status, "BLUE_WARNING") == 0) {
        data->alert_flag = 0;
        snprintf(data->alert_msg, sizeof(data->alert_msg),
                 "[NHAC NHO - %s] Do on %.1f dBA (45-65 dBA) - LED Xanh duong canh bao",
                 node_id, data->laeq_db);
    } else {
        data->alert_flag = 0;
        snprintf(data->alert_msg, sizeof(data->alert_msg),
                 "[AN TOAN - %s] Moi truong yen tinh (%.1f dBA)",
                 node_id, data->laeq_db);
    }

    bool status_changed = (strcmp(prev_status, data->status) != 0);
    if (status_changed || (data->alert_flag == 1 && prev_alert == 0)) {
        return true; // Chỉ bắn gói khẩn khi chuyển trạng thái
    }
    return false;
}
