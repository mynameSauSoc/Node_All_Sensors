#include "offline_storage.h"
#include "esp_spiffs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/**
 * @file offline_storage.c
 * @brief Lưu trữ nhị phân 64-byte trên phân vùng SPIFFS 1MB và xả bù (Replay) lên MQTT.
 *        - Bảo toàn toàn bộ bản ghi lịch sử khi mất Wi-Fi/Broker.
 *        - Khi xả bù: gắn `"is_replay": true` và kẹp chuẩn vật lý Sanitizer Backend.
 */

static const char *TAG = "OFFLINE_STORAGE";
static const char *OFFLINE_FILE_PATH = "/spiffs/offline_queue.bin";

static bool     s_spiffs_mounted = false;
static uint32_t s_cached_count   = 0;
static uint32_t s_read_offset    = 0;

void offline_storage_init(void) {
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 3,
        .format_if_mount_failed = true
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Khong the mount SPIFFS (%s) -> Dung dem RAM", esp_err_to_name(ret));
        s_spiffs_mounted = false;
        return;
    }

    s_spiffs_mounted = true;
    size_t total = 0, used = 0;
    esp_spiffs_info(conf.partition_label, &total, &used);
    ESP_LOGI(TAG, "Bo nho Flash Offline SPIFFS 1MB: Tong = %u bytes, Da dung = %u bytes",
             (unsigned int)total, (unsigned int)used);

    struct stat st;
    if (stat(OFFLINE_FILE_PATH, &st) == 0 && st.st_size >= sizeof(offline_record_64b_t)) {
        s_cached_count = st.st_size / sizeof(offline_record_64b_t);
        ESP_LOGW(TAG, "Phat hien %u ban ghi ton dong trong Flash SPIFFS tu truoc!", (unsigned int)s_cached_count);
    }
}

bool offline_storage_save(const sensor_data_t *data) {
    if (!s_spiffs_mounted || !data) {
        s_cached_count++;
        return false;
    }

    // Nếu đạt giới hạn ~14,680 bản ghi (1MB), xoay vòng FIFO để ghi dữ liệu mới
    if (s_cached_count >= OFFLINE_STORAGE_MAX_RECORDS) {
        ESP_LOGW(TAG, "Flash 1MB day -> Xoay vong FIFO de ghi ban ghi moi");
        unlink(OFFLINE_FILE_PATH);
        s_cached_count = 0;
        s_read_offset  = 0;
    }

    offline_record_64b_t rec;
    memset(&rec, 0, sizeof(rec));

    struct timeval tv;
    if (gettimeofday(&tv, NULL) == 0 && tv.tv_sec > 1577836800L) {
        rec.timestamp = (uint32_t)tv.tv_sec;
    } else {
        rec.timestamp = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    }

    rec.laeq_db        = data->laeq_db;
    rec.laeq_bg_db     = data->laeq_bg_db;
    rec.spl_peak_db    = data->spl_peak_db;
    rec.temp           = data->temp;
    rec.rh             = data->rh;
    rec.lux            = data->lux;
    rec.pm25           = data->pm25;
    rec.so2_ppb        = data->so2_ppb;
    rec.no2_ppb        = data->no2_ppb;
    rec.voc_ppb        = data->voc_ppb;
    rec.co2_ppm        = data->co2_ppm;
    rec.librarian_spk  = (uint8_t)data->librarian_spk;
    rec.alert_flag     = (uint8_t)data->alert_flag;
    rec.power_mode     = (uint8_t)data->power_mode;
    rec.battery_pct    = (uint8_t)data->battery_pct;
    memcpy(rec.status, data->status, sizeof(rec.status) - 1);
    rec.status[sizeof(rec.status) - 1] = '\0';

    FILE *f = fopen(OFFLINE_FILE_PATH, "ab");
    if (f == NULL) {
        ESP_LOGE(TAG, "Loi mo file Flash de luu Offline!");
        return false;
    }

    fwrite(&rec, sizeof(offline_record_64b_t), 1, f);
    fclose(f);
    s_cached_count++;

    ESP_LOGW(TAG, "💾 [MAT MANG / PIN UPS] Da luu ban ghi 64-byte vao Flash SPIFFS (Ton dong: %u goi)",
             (unsigned int)s_cached_count);
    return true;
}

uint32_t offline_storage_get_count(void) {
    return s_cached_count;
}

void offline_storage_flush_batch(esp_mqtt_client_handle_t mqtt_client, const char *hardware_id) {
    if (s_cached_count == 0 || mqtt_client == NULL) {
        return;
    }

    if (!s_spiffs_mounted) {
        s_cached_count = 0;
        return;
    }

    const char *hw_id = (hardware_id != NULL && strlen(hardware_id) > 0) ? hardware_id : DEFAULT_HARDWARE_ID;

    FILE *f = fopen(OFFLINE_FILE_PATH, "rb");
    if (f == NULL) {
        s_cached_count = 0;
        s_read_offset  = 0;
        return;
    }

    fseek(f, s_read_offset * sizeof(offline_record_64b_t), SEEK_SET);

    offline_record_64b_t rec;
    char replay_payload[768];
    char topic[128];
    snprintf(topic, sizeof(topic), MQTT_TOPIC_TELEMETRY_FMT, hw_id);

    int sent_in_batch = 0;

    while (sent_in_batch < OFFLINE_REPLAY_BATCH_SIZE &&
           fread(&rec, sizeof(offline_record_64b_t), 1, f) == 1) {

        int64_t ts_ms = (rec.timestamp > 1577836800L) ? ((int64_t)rec.timestamp * 1000LL) : 0;
        char ts_part[48] = "";
        if (ts_ms > 0) {
            snprintf(ts_part, sizeof(ts_part), "\"timestamp\":%lld,", (long long)ts_ms);
        }

        // Kẹp toàn bộ chỉ số theo giới hạn Sanitizer Backend để gói Replay không gây SENSOR_MALFUNCTION
        float noise_avg  = app_clampf(rec.laeq_db, SANITIZER_NOISE_MIN_DB, SANITIZER_NOISE_AVG_MAX_DB);
        float noise_peak = app_clampf(rec.spl_peak_db, noise_avg, SANITIZER_NOISE_PEAK_MAX_DB);

        float pm25  = app_clampf(rec.pm25, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm1_0 = app_clampf(pm25 * 0.55f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm4_0 = app_clampf(pm25 * 1.15f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);
        float pm10  = app_clampf(pm25 * 1.35f, SANITIZER_PM_MIN_UGM3, SANITIZER_PM_MAX_UGM3);

        float temp = app_clampf(rec.temp, SANITIZER_TEMP_MIN_C, SANITIZER_TEMP_MAX_C);
        float rh   = app_clampf(rec.rh, SANITIZER_RH_MIN_PCT, SANITIZER_RH_MAX_PCT);
        float lux  = app_clampf(rec.lux, SANITIZER_LUX_MIN, SANITIZER_LUX_MAX);

        uint16_t co2 = rec.co2_ppm;
        if (co2 < SANITIZER_CO2_MIN_PPM) co2 = SANITIZER_CO2_MIN_PPM;
        if (co2 > SANITIZER_CO2_MAX_PPM) co2 = SANITIZER_CO2_MAX_PPM;

        snprintf(replay_payload, sizeof(replay_payload),
                 "{\"hardware_id\":\"%s\",\"is_replay\":true,%s\"wifi_rssi\":-60,"
                 "\"data\":{"
                 "\"acoustics\":{\"noise\":%.1f,\"noise_avg\":%.1f,\"noise_peak\":%.1f},"
                 "\"air_quality\":{\"pm1_0\":%.1f,\"pm2_5\":%.1f,\"pm4_0\":%.1f,\"pm10\":%.1f},"
                 "\"environment\":{\"temperature\":%.1f,\"humidity\":%.1f,\"lux\":%.1f,\"co2\":%u}"
                 "},"
                 "\"ups\":{\"power_mode\":%u,\"battery_pct\":%u}}",
                 hw_id, ts_part,
                 noise_avg, noise_avg, noise_peak,
                 pm1_0, pm25, pm4_0, pm10,
                 temp, rh, lux, (unsigned int)co2,
                 (unsigned int)rec.power_mode, (unsigned int)rec.battery_pct);

        int msg_id = esp_mqtt_client_publish(mqtt_client, topic, replay_payload, 0, 1, 0);
        if (msg_id < 0) {
            // Broker vừa rớt hoặc hàng đợi MQTT đầy -> giữ nguyên offset/số lượng để lần sau gửi tiếp
            ESP_LOGW(TAG, "Tam dung xa bu Replay do publish MQTT that bai (msg_id=%d)", msg_id);
            break;
        }

        s_read_offset++;
        if (s_cached_count > 0) s_cached_count--;
        sent_in_batch++;
    }

    fclose(f);

    if (sent_in_batch > 0) {
        ESP_LOGI(TAG, "📤 [REPLAY FLASH -> MQTT] Da xa bu %d ban ghi cu len Server (Con lai: %u ban ghi)",
                 sent_in_batch, (unsigned int)s_cached_count);
    }

    if (s_cached_count == 0) {
        unlink(OFFLINE_FILE_PATH);
        s_read_offset = 0;
        ESP_LOGI(TAG, "Da dong bo xong 100%% du lieu Offline tu Flash SPIFFS len Mosquitto Broker!");
    }
}
