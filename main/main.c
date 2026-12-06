#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_sntp.h"
#include "mqtt_client.h"

#include "app_config.h"
#include "led_alert.h"
#include "audio_i2s.h"
#include "drv_i2c_sensors.h"
#include "drv_adc_sensors.h"
#include "mock_sensor.h"
#include "offline_storage.h"
#include "ota_remote_cfg.h"

/**
 * @file main.c
 * @brief Điểm khởi chạy chính Trạm Cảm biến Node 1 (ESP32-S3) — Thư viện Tạ Quang Bửu.
 *
 * KIẾN TRÚC ĐA NHIỆM FREERTOS DUAL-CORE SMP:
 *   - Core 1 (CORE_APP_DSP - Real-time / Edge):
 *     + audio_dsp_task  (Pri 6): Đọc I2S DMA 16 kHz, lọc A-weighting IEC 61672-1, tính LAeq 1s.
 *     + sensor_task     (Pri 5): Đọc cảm biến đa chu kỳ (1s / 5s / 10s / 30s).
 *     + led_alert_task  (Pri 4): Điều khiển PWM 3 đèn LED lai 2 tầng (Edge FSM + Server Override).
 *   - Core 0 (CORE_PROTOCOL - Mạng & MQTT):
 *     + publisher_task  (Pri 5): Đóng gói JSON chuẩn Sanitizer, gửi MQTT QoS 1, dự phòng Flash SPIFFS.
 *     + Wi-Fi STA/AP + Captive Portal (192.168.4.1) + MQTT Client.
 */

static const char *TAG = "APP_MAIN";
static QueueHandle_t s_sensor_queue = NULL;
static esp_mqtt_client_handle_t s_mqtt_client = NULL;
static bool s_is_connected = false;
static uint32_t s_boot_timestamp = 0;

static int64_t get_epoch_millis(void) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) == 0 && tv.tv_sec > 1577836800L) { // Sau 2020-01-01
        return (int64_t)tv.tv_sec * 1000LL + (tv.tv_usec / 1000LL);
    }
    return 0; // Chưa đồng bộ NTP -> Backend tự gắn Instant.now()
}

// Hàm nối chuỗi an toàn vào buffer JSON (chống tràn buffer khi mở rộng cảm biến)
static void json_appendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
    if (!buf || !pos || *pos >= cap) return;
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buf + *pos, cap - *pos, fmt, args);
    va_end(args);
    if (written > 0) {
        size_t adv = (size_t)written;
        *pos = (*pos + adv < cap) ? (*pos + adv) : (cap - 1);
    }
}

/**
 * @brief Đóng gói JSON Telemetry theo đúng sensor_mask và dải vật lý Sanitizer Backend.
 *        Trả về độ dài chuỗi JSON (> 0), hoặc 0 nếu không có nhóm cảm biến nào hợp lệ.
 */
static size_t build_telemetry_json(
    char *out_buf,
    size_t out_cap,
    const char *hw_id,
    int64_t ts_ms,
    const sensor_data_t *rx,
    const node_runtime_cfg_t *cfg
) {
    if (!out_buf || out_cap == 0 || !hw_id || !rx) return 0;

    uint16_t mask = (cfg != NULL) ? cfg->sensor_mask : ROLE_MASK_ALL_SENSORS;
    bool is_mock  = (cfg != NULL) ? (cfg->use_mock_mode != 0) : (USE_MOCK_SENSOR_MODE != 0);

    // Khi chạy phần cứng thật: chỉ gửi những nhóm cảm biến đang gắn trên bus
    bool has_acoustics = is_mock || ((mask & SENSOR_MASK_INMP441) != 0);
    bool has_air       = is_mock || ((mask & SENSOR_MASK_PM25) != 0);
    bool has_temp_rh   = is_mock || ((mask & (SENSOR_MASK_SHT30 | SENSOR_MASK_SCD40)) != 0);
    bool has_lux       = is_mock || ((mask & SENSOR_MASK_BH1750) != 0);
    bool has_co2       = (is_mock || ((mask & SENSOR_MASK_SCD40) != 0)) && (rx->co2_ppm > 0);
    bool has_env       = has_temp_rh || has_lux || has_co2;

    if (!has_acoustics && !has_air && !has_env) {
        return 0;
    }

    size_t pos = 0;
    json_appendf(out_buf, out_cap, &pos, "{\"hardware_id\":\"%s\",", hw_id);
    if (ts_ms > 0) {
        json_appendf(out_buf, out_cap, &pos, "\"timestamp\":%lld,", (long long)ts_ms);
    }
    json_appendf(out_buf, out_cap, &pos, "\"wifi_rssi\":%d,\"data\":{", rx->wifi_rssi);

    bool need_comma = false;

    if (has_acoustics) {
        float noise_avg  = app_clampf(rx->laeq_db, SANITIZER_NOISE_MIN_DB, SANITIZER_NOISE_AVG_MAX_DB);
        float noise_peak = app_clampf(rx->spl_peak_db, noise_avg, SANITIZER_NOISE_PEAK_MAX_DB);
        float noise_inst = (rx->inst_db >= SANITIZER_NOISE_MIN_DB)
                           ? app_clampf(rx->inst_db, SANITIZER_NOISE_MIN_DB, SANITIZER_NOISE_PEAK_MAX_DB)
                           : noise_avg;

        json_appendf(out_buf, out_cap, &pos,
                     "%s\"acoustics\":{\"noise\":%.1f,\"noise_avg\":%.1f,\"noise_peak\":%.1f}",
                     need_comma ? "," : "", noise_inst, noise_avg, noise_peak);
        need_comma = true;
    }

    if (has_air) {
        float pm1_0 = app_clampf(rx->pm1_0, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm2_5 = app_clampf(rx->pm25,  SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm4_0 = app_clampf(rx->pm4_0, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm10  = app_clampf(rx->pm10,  SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);

        json_appendf(out_buf, out_cap, &pos,
                     "%s\"air_quality\":{\"pm1_0\":%.1f,\"pm2_5\":%.1f,\"pm4_0\":%.1f,\"pm10\":%.1f}",
                     need_comma ? "," : "", pm1_0, pm2_5, pm4_0, pm10);
        need_comma = true;
    }

    if (has_env) {
        json_appendf(out_buf, out_cap, &pos, "%s\"environment\":{", need_comma ? "," : "");
        bool env_comma = false;
        if (has_temp_rh) {
            float temp = app_clampf(rx->temp, SANITIZER_TEMP_MIN_C, SANITIZER_TEMP_MAX_C);
            float rh   = app_clampf(rx->rh, SANITIZER_RH_MIN_PCT, SANITIZER_RH_MAX_PCT);
            json_appendf(out_buf, out_cap, &pos, "\"temperature\":%.1f,\"humidity\":%.1f", temp, rh);
            env_comma = true;
        }
        if (has_lux) {
            float lux = app_clampf(rx->lux, SANITIZER_LUX_MIN, SANITIZER_LUX_MAX);
            json_appendf(out_buf, out_cap, &pos, "%s\"lux\":%.1f", env_comma ? "," : "", lux);
            env_comma = true;
        }
        if (has_co2) {
            uint16_t co2 = rx->co2_ppm;
            if (co2 < SANITIZER_CO2_MIN_PPM) co2 = SANITIZER_CO2_MIN_PPM;
            if (co2 > SANITIZER_CO2_MAX_PPM) co2 = SANITIZER_CO2_MAX_PPM;
            json_appendf(out_buf, out_cap, &pos, "%s\"co2\":%u", env_comma ? "," : "", (unsigned int)co2);
        }
        json_appendf(out_buf, out_cap, &pos, "}");
    }

    json_appendf(out_buf, out_cap, &pos, "},\"ups\":{\"power_mode\":%d,\"battery_pct\":%d}}",
                 rx->power_mode, rx->battery_pct);
    return pos;
}

static void send_online_status(esp_mqtt_client_handle_t client, const char *hardware_id, const char *reason) {
    if (!client) return;

    char status_topic[128];
    snprintf(status_topic, sizeof(status_topic), MQTT_TOPIC_STATUS_FMT, hardware_id);

    char status_payload[256];
    int64_t ts = get_epoch_millis();
    uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    if (ts > 0) {
        snprintf(status_payload, sizeof(status_payload),
                 "{\"hardware_id\":\"%s\",\"status\":\"online\",\"reason\":\"%s\","
                 "\"firmware_version\":\"%s\",\"uptime_seconds\":%u,\"timestamp\":%lld}",
                 hardware_id, reason, FIRMWARE_VERSION, (unsigned int)uptime_sec, (long long)ts);
    } else {
        snprintf(status_payload, sizeof(status_payload),
                 "{\"hardware_id\":\"%s\",\"status\":\"online\",\"reason\":\"%s\","
                 "\"firmware_version\":\"%s\",\"uptime_seconds\":%u}",
                 hardware_id, reason, FIRMWARE_VERSION, (unsigned int)uptime_sec);
    }

    ESP_LOGI(TAG, "Gui Online Status -> [%s]: %s", status_topic, status_payload);
    esp_mqtt_client_publish(client, status_topic, status_payload, 0, 1, 0);
}

// =============================================================================
// TIẾN TRÌNH THU THẬP CẢM BIẾN ĐA TỐC ĐỘ (CORE 1)
// =============================================================================
void sensor_task(void *pvParameters) {
    sensor_data_t data;
    uint32_t tick_sec = 0;
    uint32_t last_publish_sec = 0;
#if ENABLE_PERF_PROFILING
    int64_t prev_wake_us = esp_timer_get_time();
    int64_t max_exec_us = 0;
#endif

    mock_sensor_init(&data);
    TickType_t last_wake_time = xTaskGetTickCount();

    while (1) {
        tick_sec++;
#if ENABLE_PERF_PROFILING
        int64_t t0_us = esp_timer_get_time();
        int64_t period_us = t0_us - prev_wake_us;
        prev_wake_us = t0_us;
#endif

        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            data.wifi_rssi = ap_info.rssi;
            data.wifi_connected = true;
        } else {
            data.wifi_connected = false;
        }
        data.mqtt_connected = s_is_connected;

        bool urgent_alert = mock_sensor_update_multirate(&data, tick_sec);
        uint32_t publish_period = (data.power_mode == 1) ? PUBLISH_PERIOD_AC_SEC : PUBLISH_PERIOD_UPS_SEC;

        if (urgent_alert || (tick_sec - last_publish_sec >= publish_period)) {
            last_publish_sec = tick_sec;

            if (urgent_alert) {
                ESP_LOGW(TAG, "⚡ [SU KIEN KHAN CAP] Doi trang thai / Vuot nguong -> Gui goi tin tuc thoi!");
            }

            if (s_sensor_queue != NULL) {
                xQueueSend(s_sensor_queue, &data, pdMS_TO_TICKS(100));
            }
        }

#if ENABLE_PERF_PROFILING
        int64_t exec_us = esp_timer_get_time() - t0_us;
        if (exec_us > max_exec_us) {
            max_exec_us = exec_us;
        }
        if (tick_sec % PERF_LOG_PERIOD_SEC == 0) {
            ESP_LOGI(TAG, "[PERF][sensor_task] exec=%lldus max=%lldus period=%.2fms | HWM=%uB | Heap=%uB (min=%uB)",
                     (long long)exec_us, (long long)max_exec_us, (double)period_us / 1000.0,
                     (unsigned int)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
                     (unsigned int)esp_get_free_heap_size(),
                     (unsigned int)esp_get_minimum_free_heap_size());
            max_exec_us = 0;
        }
#endif

        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(AUDIO_FAST_LOOP_MS));
    }
}

// =============================================================================
// TIẾN TRÌNH ĐÓNG GÓI & TRUYỀN TIN MQTT TELEMETRY (CORE 0)
// =============================================================================
void publisher_task(void *pvParameters) {
    sensor_data_t rx_data;
    char payload[896];
    char topic_telemetry[128];
    char topic_audio[128];
    char audio_payload[384];
    int64_t last_tier2_sent_us = 0;
#if ENABLE_PERF_PROFILING
    uint32_t pub_count = 0;
#endif

    ESP_LOGI(TAG, "Publisher Task bat dau tren Core %d (Protocol Core)", xPortGetCoreID());

    while (1) {
        if (xQueueReceive(s_sensor_queue, &rx_data, portMAX_DELAY) == pdTRUE) {
#if ENABLE_PERF_PROFILING
            pub_count++;
            if (pub_count % 6 == 0) {
                ESP_LOGI(TAG, "[PERF][publisher_task] HWM=%uB | pub_count=%u",
                         (unsigned int)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
                         (unsigned int)pub_count);
            }
#endif
            const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
            const char *hw_id = (cfg != NULL && strlen(cfg->node_id) > 0) ? cfg->node_id : "ESP32_S3_NODE";
            snprintf(topic_telemetry, sizeof(topic_telemetry), MQTT_TOPIC_TELEMETRY_FMT, hw_id);

            if (s_is_connected && s_mqtt_client != NULL) {
                int64_t ts_ms = get_epoch_millis();
                size_t json_len = build_telemetry_json(payload, sizeof(payload), hw_id, ts_ms, &rx_data, cfg);

                if (json_len == 0) {
                    ESP_LOGW(TAG, "Bo qua gui Telemetry vi khong co cam bien nao duoc bat trong sensor_mask");
                    continue;
                }

                ESP_LOGI(TAG, "MQTT Telemetry Publish -> [%s]: %s", topic_telemetry, payload);
                int msg_id = esp_mqtt_client_publish(s_mqtt_client, topic_telemetry, payload, 0, 1, 0);
                if (msg_id < 0) {
                    ESP_LOGW(TAG, "Publish MQTT that bai (msg_id=%d) -> Luu du phong SPIFFS", msg_id);
                    offline_storage_save(&rx_data);
                    continue;
                }

#if ENABLE_TIER2_AUDIO_EVENT
                int64_t now_us = esp_timer_get_time();
                if (rx_data.tier2_anomaly && (now_us - last_tier2_sent_us >= (int64_t)AUDIO_TIER2_COOLDOWN_SEC * 1000000LL)) {
                    float crest_db = 0.0f, zcr = 0.0f;
                    float r_laeq = app_clampf(rx_data.laeq_db, SANITIZER_NOISE_MIN_DB, SANITIZER_NOISE_AVG_MAX_DB);
                    float r_peak = app_clampf(rx_data.spl_peak_db, r_laeq, SANITIZER_NOISE_PEAK_MAX_DB);
                    audio_i2s_export_ring_summary(&crest_db, &zcr, &r_laeq, &r_peak);
                    snprintf(topic_audio, sizeof(topic_audio), MQTT_TOPIC_AUDIO_EVENT_FMT, hw_id);
                    snprintf(audio_payload, sizeof(audio_payload),
                             "{\"hardware_id\":\"%s\",\"laeq_db\":%.1f,\"peak_db\":%.1f,"
                             "\"crest_factor_db\":%.2f,\"zero_crossing_rate\":%.4f,"
                             "\"sample_rate_hz\":%d,\"duration_ms\":%d}",
                             hw_id, r_laeq, r_peak, crest_db, zcr,
                             AUDIO_SAMPLE_RATE_HZ, AUDIO_RING_BUFFER_SECONDS * 1000);
                    ESP_LOGW(TAG, "MQTT Tier-2 Audio Event -> [%s]: %s", topic_audio, audio_payload);
                    esp_mqtt_client_publish(s_mqtt_client, topic_audio, audio_payload, 0, 1, 0);
                    last_tier2_sent_us = now_us;
                }
#else
                (void)topic_audio;
                (void)audio_payload;
                (void)last_tier2_sent_us;
#endif

                if (offline_storage_get_count() > 0) {
                    offline_storage_flush_batch(s_mqtt_client, hw_id);
                }
            } else {
                offline_storage_save(&rx_data);
            }
        }
    }
}

// =============================================================================
// TRÌNH XỬ LÝ SỰ KIỆN MQTT
// =============================================================================
static void mqtt_handler(void *args, esp_event_base_t base, int32_t id, void *event_data) {
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
    const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
    const char *hw_id = (cfg != NULL && strlen(cfg->node_id) > 0) ? cfg->node_id : "ESP32_S3_NODE";

    if (id == MQTT_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Da ket noi toi Eclipse Mosquitto 2.0 Broker!");
        s_is_connected = true;

        send_online_status(s_mqtt_client, hw_id, (s_boot_timestamp == 0) ? "power_on" : "reconnected");
        s_boot_timestamp = 1;

        char cmd_topic[128];
        snprintf(cmd_topic, sizeof(cmd_topic), MQTT_TOPIC_COMMAND_FMT, hw_id);
        esp_mqtt_client_subscribe(s_mqtt_client, cmd_topic, 1);
        ESP_LOGI(TAG, "Da lang nghe topic lenh: %s", cmd_topic);

    } else if (id == MQTT_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Mat ket noi Mosquitto Broker -> Luu Flash SPIFFS & tra LED ve che do bien!");
        s_is_connected = false;
        led_alert_clear_server_override();

    } else if (id == MQTT_EVENT_DATA) {
        if (event->data != NULL && event->data_len > 0) {
            ESP_LOGI(TAG, "Nhan lenh MQTT tu xa (len=%d): %.*s", event->data_len, event->data_len, event->data);
            ota_remote_cfg_handle_mqtt_cmd(event->data, event->data_len);
        }
    }
}

// =============================================================================
// TRÌNH XỬ LÝ SỰ KIỆN WI-FI & IP
// =============================================================================
static int s_retry_num = 0;

static void wifi_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        const node_runtime_cfg_t *cfg = ota_remote_cfg_get();
        if (cfg != NULL && strlen(cfg->wifi_ssid) > 0) {
            esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "Chua cau hinh Wi-Fi SSID -> Duy tri AP TQB_NODE_SETUP (http://192.168.4.1)");
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "Diem truy cap AP 'TQB_NODE_SETUP' san sang tai http://192.168.4.1");
        ota_remote_start_ap_web_portal();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_is_connected = false;
        led_alert_clear_server_override();
        if (s_retry_num < 5) {
            s_retry_num++;
            ESP_LOGW(TAG, "Wi-Fi dang thu ket noi lai (lan %d/5)...", s_retry_num);
            esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "Tam dung thu ket noi Wi-Fi -> Node tiep tuc do cam bien & duy tri AP cai dat!");
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_retry_num = 0;
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) data;
        ESP_LOGI(TAG, "Ket noi Wi-Fi thanh cong! IP: " IPSTR, IP2STR(&event->ip_info.ip));

        sntp_setoperatingmode(SNTP_OPMODE_POLL);
        sntp_setservername(0, "pool.ntp.org");
        sntp_setservername(1, "time.google.com");
        sntp_init();

        if (s_mqtt_client != NULL) {
            esp_mqtt_client_start(s_mqtt_client);
        }
    }
}

// =============================================================================
// HÀM KHỞI CHẠY CHÍNH (APP_MAIN)
// =============================================================================
void app_main(void) {
    esp_reset_reason_t rst_reason = esp_reset_reason();
    ESP_LOGI(TAG, "=====================================================");
    ESP_LOGI(TAG, "  AIoT SMARTLIB TQB - NODE 1 (NODE ALL SENSORS)");
    ESP_LOGI(TAG, "  ESP32-S3 BOOT - MA RESET: %d | FIRMWARE: %s", (int)rst_reason, FIRMWARE_VERSION);
    ESP_LOGI(TAG, "=====================================================");

    // 1. Khởi tạo NVS Flash
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // 2. Khởi tạo Drivers phần cứng theo Sơ đồ PCB Altium Designer 26
    led_alert_init();            // GPIO 1 (Green), GPIO 2 (Blue), GPIO 42 (Red)
    drv_i2c_bus_init();          // GPIO 8 (SDA), GPIO 9 (SCL)
    drv_i2c_scan_bus();          // Quét và in toàn bộ ngoại vi I2C đang cắm
    drv_adc_sensors_init();      // GPIO 10 (Pulse SS8050), GPIO 3 (ADC1_CH2 x1.5)
    audio_i2s_init();            // I2S0 (INMP441: 4,5,6), I2S1 (MAX98357A: 15,16,7)
    audio_i2s_play_alert_tone(); // Bíp kiểm tra loa 1W khi khởi động
    offline_storage_init();      // Phân vùng SPIFFS Flash 1MB

    // 3. Khởi tạo cấu hình NVS & nhận diện I2C Plug-and-Play
    ota_remote_cfg_init();
    const node_runtime_cfg_t *cfg = ota_remote_cfg_get();

    ESP_LOGI(TAG, "Che do: %s | Vai tro: %u | Hardware ID: %s | MQTT User: %s",
             (cfg->use_mock_mode ? "MO PHONG GAUSSIAN (TEST)" : "PHAN CUNG THAT (PCB ALTIUM)"),
             cfg->node_role, cfg->node_id, cfg->mqtt_user);

    // 4. Tạo Queue luân chuyển dữ liệu FreeRTOS
    s_sensor_queue = xQueueCreate(20, sizeof(sensor_data_t));

    // 5. Cấu hình LWT & MQTT Client
    char lwt_topic[128];
    char lwt_msg[160];
    snprintf(lwt_topic, sizeof(lwt_topic), MQTT_TOPIC_STATUS_FMT, cfg->node_id);
    snprintf(lwt_msg, sizeof(lwt_msg),
             "{\"hardware_id\":\"%s\",\"status\":\"offline\",\"reason\":\"lwt\"}", cfg->node_id);

    char client_id[96];
    snprintf(client_id, sizeof(client_id), "node_%s", cfg->node_id);

    char resolved_mqtt_uri[140];
    if (cfg->mqtt_tls_enabled != 0 && strncmp(cfg->mqtt_uri, "mqtt://", 7) == 0) {
        snprintf(resolved_mqtt_uri, sizeof(resolved_mqtt_uri), "mqtts://%s", cfg->mqtt_uri + 7);
        char *port_ptr = strstr(resolved_mqtt_uri, ":1883");
        if (port_ptr != NULL) {
            memcpy(port_ptr, ":8883", 5);
        }
    } else {
        snprintf(resolved_mqtt_uri, sizeof(resolved_mqtt_uri), "%s", cfg->mqtt_uri);
    }
    ESP_LOGI(TAG, "MQTT Mode: %s | URI=%s",
             (cfg->mqtt_tls_enabled ? "TLS_ENABLED" : "PLAIN_TCP_1883"), resolved_mqtt_uri);

    esp_mqtt_client_config_t mqtt_cfg = {
        .uri          = resolved_mqtt_uri,
        .username     = cfg->mqtt_user,
        .password     = cfg->mqtt_pass,
        .client_id    = client_id,
        .keepalive    = 30,
        .lwt_topic    = lwt_topic,
        .lwt_msg      = lwt_msg,
        .lwt_msg_len  = strlen(lwt_msg),
        .lwt_qos      = 1,
        .lwt_retain   = 0,
        .buffer_size  = 1536,
    };
    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(s_mqtt_client, ESP_EVENT_ANY_ID, mqtt_handler, NULL);

    // 6. Khởi chạy Tasks FreeRTOS Dual-Core SMP
    audio_i2s_start_dsp_task();
    led_alert_start_task();
    xTaskCreatePinnedToCore(sensor_task, "sensor_task", 4096, NULL, 5, NULL, CORE_APP_DSP);       // Core 1
    xTaskCreatePinnedToCore(publisher_task, "publisher_task", 6144, NULL, 5, NULL, CORE_PROTOCOL); // Core 0

    // 7. Khởi tạo Wi-Fi chế độ kép (STA + AP Setup Portal có mật khẩu WPA2)
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wifi_init_cfg);

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_handler, NULL);

    wifi_config_t wifi_cfg = {0};
    memcpy(wifi_cfg.sta.ssid, cfg->wifi_ssid, sizeof(wifi_cfg.sta.ssid) - 1);
    wifi_cfg.sta.ssid[sizeof(wifi_cfg.sta.ssid) - 1] = '\0';
    memcpy(wifi_cfg.sta.password, cfg->wifi_pass, sizeof(wifi_cfg.sta.password) - 1);
    wifi_cfg.sta.password[sizeof(wifi_cfg.sta.password) - 1] = '\0';

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = "TQB_NODE_SETUP",
            .ssid_len = strlen("TQB_NODE_SETUP"),
            .channel = 1,
            .password = AP_SETUP_PASS_DEFAULT,
            .max_connection = 4,
            .authmode = (strlen(AP_SETUP_PASS_DEFAULT) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN
        },
    };

    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    esp_wifi_start();

    ESP_LOGI(TAG, "He thong Node 1 da san sang van hanh!");
}
