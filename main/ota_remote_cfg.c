#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "cJSON.h"

#include "app_config.h"
#include "ota_remote_cfg.h"
#include "drv_i2c_sensors.h"
#include "led_alert.h"

/**
 * @file ota_remote_cfg.c
 * @brief Quản lý cấu hình NVS, xử lý lệnh MQTT từ Backend và Captive Portal 192.168.4.1.
 */

static const char *TAG = "OTA_REMOTE_CFG";
#define NVS_NAMESPACE "node_cfg"

static node_runtime_cfg_t s_cfg;
static char s_ota_url[192] = {0};

/**
 * @brief Tự động sinh Hardware ID duy nhất từ địa chỉ Factory MAC trong eFuse của từng chip ESP32-S3.
 *        Nhờ cơ chế này, chỉ cần biên dịch 1 file firmware duy nhất và nạp hàng loạt cho N node mà không bị trùng ID.
 */
static void generate_mac_hardware_id(char *out_buf, size_t max_len) {
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(out_buf, max_len, "ESP32_S3_%02X%02X%02X", mac[3], mac[4], mac[5]);
    } else {
        snprintf(out_buf, max_len, "ESP32_S3_NODE");
    }
}

static bool is_auto_or_empty_id(const char *str) {
    if (!str || str[0] == '\0') return true;
    return (strcasecmp(str, "AUTO") == 0);
}

static esp_err_t save_cfg_to_nvs(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Khong the mo NVS de luu cau hinh: %s", esp_err_to_name(err));
        return err;
    }

    nvs_set_str(handle, "node_id", s_cfg.node_id);
    nvs_set_u8(handle,  "node_role", s_cfg.node_role);
    nvs_set_u16(handle, "sensor_mask", s_cfg.sensor_mask);
    nvs_set_u8(handle,  "mock_mode", s_cfg.use_mock_mode);
    nvs_set_str(handle, "wifi_ssid", s_cfg.wifi_ssid);
    nvs_set_str(handle, "wifi_pass", s_cfg.wifi_pass);
    nvs_set_str(handle, "mqtt_uri", s_cfg.mqtt_uri);
    nvs_set_str(handle, "mqtt_user", s_cfg.mqtt_user);
    nvs_set_str(handle, "mqtt_pass", s_cfg.mqtt_pass);
    nvs_set_u8(handle,  "mqtt_tls", s_cfg.mqtt_tls_enabled);

    err = nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(TAG, "Da luu NVS: ID=%s | User=%s | Role=%u | Mask=0x%04X | Mock=%u | TLS=%u | URI=%s",
             s_cfg.node_id, s_cfg.mqtt_user, s_cfg.node_role,
             s_cfg.sensor_mask, s_cfg.use_mock_mode, s_cfg.mqtt_tls_enabled, s_cfg.mqtt_uri);
    return err;
}

static void auto_detect_plugged_i2c_sensors(void) {
    bool has_bh1750 = drv_i2c_probe_device(I2C_ADDR_BH1750);
    bool has_sht30  = drv_i2c_probe_device(I2C_ADDR_SHT30);
    bool has_scd40  = drv_i2c_probe_device(I2C_ADDR_SCD40);
    bool has_oled   = drv_i2c_probe_device(I2C_ADDR_OLED_DEFAULT) || drv_i2c_probe_device(I2C_ADDR_OLED_ALT);

    ESP_LOGI(TAG, "🔍 [PLUG-AND-PLAY I2C SCAN] BH1750(0x23):%s | SHT30(0x44):%s | SCD40(0x62):%s | OLED(0x3C):%s",
             has_bh1750 ? "DETECTED" : "UNPLUGGED",
             has_sht30  ? "DETECTED" : "UNPLUGGED",
             has_scd40  ? "DETECTED" : "UNPLUGGED",
             has_oled   ? "DETECTED" : "UNPLUGGED");

    // Chỉ tự động tắt/bật bitmask I2C khi chạy phần cứng thật; ở chế độ Mock giữ đủ bit để mô phỏng.
    if (s_cfg.use_mock_mode == 0) {
        if (has_bh1750) s_cfg.sensor_mask |= SENSOR_MASK_BH1750; else s_cfg.sensor_mask &= ~SENSOR_MASK_BH1750;
        if (has_sht30)  s_cfg.sensor_mask |= SENSOR_MASK_SHT30;  else s_cfg.sensor_mask &= ~SENSOR_MASK_SHT30;
        if (has_scd40)  s_cfg.sensor_mask |= SENSOR_MASK_SCD40;  else s_cfg.sensor_mask &= ~SENSOR_MASK_SCD40;
        if (has_oled)   s_cfg.sensor_mask |= SENSOR_MASK_OLED;   else s_cfg.sensor_mask &= ~SENSOR_MASK_OLED;
    }
}

esp_err_t ota_remote_cfg_init(void) {
    // 1. Nạp giá trị mặc định ban đầu (nếu DEFAULT_HARDWARE_ID rỗng -> tự sinh từ địa chỉ MAC chip)
    if (!is_auto_or_empty_id(DEFAULT_HARDWARE_ID)) {
        snprintf(s_cfg.node_id, sizeof(s_cfg.node_id), "%s", DEFAULT_HARDWARE_ID);
    } else {
        generate_mac_hardware_id(s_cfg.node_id, sizeof(s_cfg.node_id));
    }
    s_cfg.node_role     = NODE_ROLE_CURRENT;
    s_cfg.sensor_mask   = ROLE_MASK_ALL_SENSORS;
    s_cfg.use_mock_mode = USE_MOCK_SENSOR_MODE;
    snprintf(s_cfg.wifi_ssid, sizeof(s_cfg.wifi_ssid), "%s", WIFI_SSID_DEFAULT);
    snprintf(s_cfg.wifi_pass, sizeof(s_cfg.wifi_pass), "%s", WIFI_PASS_DEFAULT);
    snprintf(s_cfg.mqtt_uri,  sizeof(s_cfg.mqtt_uri),  "%s", MQTT_BROKER_URI_DEFAULT);
    if (!is_auto_or_empty_id(MQTT_USERNAME_DEFAULT)) {
        snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", MQTT_USERNAME_DEFAULT);
    } else {
        snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", s_cfg.node_id);
    }
    snprintf(s_cfg.mqtt_pass, sizeof(s_cfg.mqtt_pass), "%s", MQTT_PASSWORD_DEFAULT);
    s_cfg.mqtt_tls_enabled = MQTT_TLS_ENABLED_DEFAULT;

    // 2. Đọc cấu hình đã lưu trong NVS (nếu đã từng cấu hình qua Portal/MQTT)
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        size_t len;
        len = sizeof(s_cfg.node_id);   nvs_get_str(handle, "node_id", s_cfg.node_id, &len);
        nvs_get_u8(handle,  "node_role", &s_cfg.node_role);
        nvs_get_u16(handle, "sensor_mask", &s_cfg.sensor_mask);
        nvs_get_u8(handle,  "mock_mode", &s_cfg.use_mock_mode);
        len = sizeof(s_cfg.wifi_ssid); nvs_get_str(handle, "wifi_ssid", s_cfg.wifi_ssid, &len);
        len = sizeof(s_cfg.wifi_pass); nvs_get_str(handle, "wifi_pass", s_cfg.wifi_pass, &len);
        len = sizeof(s_cfg.mqtt_uri);  nvs_get_str(handle, "mqtt_uri", s_cfg.mqtt_uri, &len);
        len = sizeof(s_cfg.mqtt_user); nvs_get_str(handle, "mqtt_user", s_cfg.mqtt_user, &len);
        len = sizeof(s_cfg.mqtt_pass); nvs_get_str(handle, "mqtt_pass", s_cfg.mqtt_pass, &len);
        nvs_get_u8(handle,  "mqtt_tls", &s_cfg.mqtt_tls_enabled);
        nvs_close(handle);

        // Nếu NVS lưu node_id rỗng hoặc "AUTO" -> tự sinh theo MAC của chip
        bool repaired = false;
        if (is_auto_or_empty_id(s_cfg.node_id)) {
            generate_mac_hardware_id(s_cfg.node_id, sizeof(s_cfg.node_id));
            repaired = true;
        }
        if (is_auto_or_empty_id(s_cfg.mqtt_user)) {
            snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", s_cfg.node_id);
            repaired = true;
        }
        if (s_cfg.mqtt_pass[0] == '\0' && strlen(MQTT_PASSWORD_DEFAULT) > 0) {
            snprintf(s_cfg.mqtt_pass, sizeof(s_cfg.mqtt_pass), "%s", MQTT_PASSWORD_DEFAULT);
            repaired = true;
        }
        if (repaired) {
            save_cfg_to_nvs();
        }

        ESP_LOGI(TAG, "Khoi phuc NVS: HardwareID=%s | MqttUser=%s | Mode=%s | TLS=%u",
                 s_cfg.node_id, s_cfg.mqtt_user,
                 (s_cfg.use_mock_mode ? "MOCK" : "REAL_HARDWARE"), s_cfg.mqtt_tls_enabled);
    } else {
        ESP_LOGI(TAG, "Chua co NVS -> Luu cau hinh mac dinh ban dau");
        save_cfg_to_nvs();
    }

    // 3. Quét các ngoại vi I2C đang gắn thực tế
    auto_detect_plugged_i2c_sensors();
    return ESP_OK;
}

const node_runtime_cfg_t* ota_remote_cfg_get(void) {
    return &s_cfg;
}

static void wifi_ota_update_task(void *pvParameter) {
    ESP_LOGW(TAG, "Bat dau nap Firmware qua Wi-Fi OTA tu URL: %s", s_ota_url);

    esp_http_client_config_t http_cfg = {
        .url = s_ota_url,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
    };

    esp_err_t ret = esp_https_ota(&http_cfg);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Nap OTA thanh cong! Khoi dong lai ESP32-S3 sau 2 giay...");
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    } else {
        ESP_LOGE(TAG, "Nap OTA that bai: %s", esp_err_to_name(ret));
    }
    vTaskDelete(NULL);
}

void ota_remote_start_wifi_update(const char *firmware_url) {
    if (!firmware_url || strlen(firmware_url) < 7) return;
    snprintf(s_ota_url, sizeof(s_ota_url), "%s", firmware_url);
    xTaskCreatePinnedToCore(&wifi_ota_update_task, "wifi_ota_task", 8192, NULL, 6, NULL, CORE_PROTOCOL);
}

void ota_remote_cfg_handle_mqtt_cmd(const char *json_str, int len) {
    if (!json_str || len <= 0) return;

    cJSON *root = cJSON_ParseWithLength(json_str, len);
    if (!root) {
        ESP_LOGW(TAG, "Goi tin dieu khien MQTT khong dung dinh dang JSON");
        return;
    }

    // Hỗ trợ linh hoạt cả "command" (DeviceCommandPayload.java), "cmd" (OTA/Config), và "action"
    cJSON *command_item = cJSON_GetObjectItem(root, "command");
    cJSON *cmd_item     = cJSON_GetObjectItem(root, "cmd");
    cJSON *action_item  = cJSON_GetObjectItem(root, "action");
    const char *cmd = cJSON_IsString(command_item) ? command_item->valuestring
                    : (cJSON_IsString(cmd_item) ? cmd_item->valuestring
                    : (cJSON_IsString(action_item) ? action_item->valuestring : NULL));

    if (!cmd) {
        cJSON_Delete(root);
        return;
    }

    // 1. Lệnh điều khiển LED 2 tầng từ AlertRuleEngine / DeviceCommandPublisher Backend
    if (strcmp(cmd, "SET_LED_STATE") == 0) {
        cJSON *hw_item     = cJSON_GetObjectItem(root, "hardware_id");
        cJSON *led_item    = cJSON_GetObjectItem(root, "led_state");
        cJSON *reason_item = cJSON_GetObjectItem(root, "reason");

        if (cJSON_IsString(hw_item) && strlen(hw_item->valuestring) > 0 &&
            strcmp(hw_item->valuestring, s_cfg.node_id) != 0) {
            ESP_LOGW(TAG, "Bo qua SET_LED_STATE vi lech hardware_id (%s != %s)",
                     hw_item->valuestring, s_cfg.node_id);
            cJSON_Delete(root);
            return;
        }

        if (cJSON_IsString(led_item)) {
            const char *reason = cJSON_IsString(reason_item) ? reason_item->valuestring : "SERVER_COMMAND";
            led_alert_apply_server_command(led_item->valuestring, reason);
        }
    }
    // 2. Lệnh nạp Firmware từ xa qua Wi-Fi (HTTP/HTTPS OTA)
    else if (strcmp(cmd, "ota") == 0) {
        cJSON *url_item = cJSON_GetObjectItem(root, "url");
        if (cJSON_IsString(url_item)) {
            ota_remote_start_wifi_update(url_item->valuestring);
        }
    }
    // 3. Lệnh Config (Đổi Hardware ID, Vai trò, Mock Mode, Sensor Mask, MQTT User)
    else if (strcmp(cmd, "config") == 0) {
        cJSON *id_item        = cJSON_GetObjectItem(root, "node_id");
        cJSON *role_item      = cJSON_GetObjectItem(root, "role");
        cJSON *mask_item      = cJSON_GetObjectItem(root, "sensor_mask");
        cJSON *mock_item      = cJSON_GetObjectItem(root, "mock");
        cJSON *mqtt_user_item = cJSON_GetObjectItem(root, "mqtt_user");
        cJSON *mqtt_pass_item = cJSON_GetObjectItem(root, "mqtt_pass");
        bool credentials_changed = false;

        if (cJSON_IsString(id_item) && strlen(id_item->valuestring) > 0) {
            if (is_auto_or_empty_id(id_item->valuestring)) {
                generate_mac_hardware_id(s_cfg.node_id, sizeof(s_cfg.node_id));
                if (!cJSON_IsString(mqtt_user_item)) {
                    // Khi dùng mã MAC tự sinh, giữ mqtt_user = Node_All_Sensors để đi thẳng qua Mosquitto vào Backend Auto-Discovery
                    snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", "Node_All_Sensors");
                }
            } else {
                snprintf(s_cfg.node_id, sizeof(s_cfg.node_id), "%s", id_item->valuestring);
                if (!cJSON_IsString(mqtt_user_item)) {
                    snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", s_cfg.node_id);
                }
            }
            credentials_changed = true;
        }
        if (cJSON_IsString(mqtt_user_item) && strlen(mqtt_user_item->valuestring) > 0) {
            snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", mqtt_user_item->valuestring);
            credentials_changed = true;
        }
        if (cJSON_IsString(mqtt_pass_item) && strlen(mqtt_pass_item->valuestring) > 0) {
            snprintf(s_cfg.mqtt_pass, sizeof(s_cfg.mqtt_pass), "%s", mqtt_pass_item->valuestring);
            credentials_changed = true;
        }
        if (cJSON_IsNumber(role_item)) {
            s_cfg.node_role = (uint8_t)role_item->valueint;
            if (!cJSON_IsNumber(mask_item)) {
                if (s_cfg.node_role == 1)      s_cfg.sensor_mask = ROLE_MASK_NODE1_TABLE;
                else if (s_cfg.node_role == 2) s_cfg.sensor_mask = ROLE_MASK_NODE2_COLUMN;
                else if (s_cfg.node_role == 3) s_cfg.sensor_mask = ROLE_MASK_NODE3_SHELF;
                else                           s_cfg.sensor_mask = ROLE_MASK_ALL_SENSORS;
            }
        }
        if (cJSON_IsNumber(mask_item)) {
            s_cfg.sensor_mask = (uint16_t)mask_item->valueint;
        }
        if (cJSON_IsNumber(mock_item)) {
            s_cfg.use_mock_mode = (uint8_t)mock_item->valueint;
        }

        save_cfg_to_nvs();
        if (credentials_changed) {
            ESP_LOGW(TAG, "Hardware ID / MQTT credentials da thay doi -> Khoi dong lai sau 1 giay de ket noi ACL moi...");
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_restart();
        }
        ESP_LOGI(TAG, "Da cap nhat cau hinh qua MQTT thanh cong!");
    }
    // 4. Lệnh đổi Wi-Fi, MQTT URI, MQTT Auth & Tùy chọn Bật/Tắt TLS
    else if (strcmp(cmd, "wifi") == 0) {
        cJSON *ssid_item      = cJSON_GetObjectItem(root, "ssid");
        cJSON *pass_item      = cJSON_GetObjectItem(root, "pass");
        cJSON *mqtt_item      = cJSON_GetObjectItem(root, "mqtt_uri");
        cJSON *mqtt_user_item = cJSON_GetObjectItem(root, "mqtt_user");
        cJSON *mqtt_pass_item = cJSON_GetObjectItem(root, "mqtt_pass");
        cJSON *tls_item       = cJSON_GetObjectItem(root, "tls");

        if (cJSON_IsString(ssid_item)) {
            snprintf(s_cfg.wifi_ssid, sizeof(s_cfg.wifi_ssid), "%s", ssid_item->valuestring);
        }
        if (cJSON_IsString(pass_item) && strlen(pass_item->valuestring) > 0) {
            snprintf(s_cfg.wifi_pass, sizeof(s_cfg.wifi_pass), "%s", pass_item->valuestring);
        }
        if (cJSON_IsString(mqtt_item)) {
            snprintf(s_cfg.mqtt_uri, sizeof(s_cfg.mqtt_uri), "%s", mqtt_item->valuestring);
        }
        if (cJSON_IsString(mqtt_user_item) && strlen(mqtt_user_item->valuestring) > 0) {
            snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", mqtt_user_item->valuestring);
        }
        if (cJSON_IsString(mqtt_pass_item) && strlen(mqtt_pass_item->valuestring) > 0) {
            snprintf(s_cfg.mqtt_pass, sizeof(s_cfg.mqtt_pass), "%s", mqtt_pass_item->valuestring);
        }
        if (cJSON_IsNumber(tls_item)) {
            s_cfg.mqtt_tls_enabled = (tls_item->valueint != 0) ? 1 : 0;
        } else if (cJSON_IsBool(tls_item)) {
            s_cfg.mqtt_tls_enabled = cJSON_IsTrue(tls_item) ? 1 : 0;
        }

        save_cfg_to_nvs();
        ESP_LOGW(TAG, "Da luu thong tin mang/MQTT moi -> Khoi dong lai sau 1 giay...");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }

    cJSON_Delete(root);
}

// =============================================================================
// CỔNG CÀI ĐẶT WEB PORTAL (CAPTIVE PORTAL TRÊN AP "TQB_NODE_SETUP")
// =============================================================================
static httpd_handle_t s_setup_server = NULL;

static void url_decode_inplace(char *str) {
    char *src = str, *dst = str;
    while (*src) {
        if (*src == '+') {
            *dst++ = ' ';
            src++;
        } else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = { src[1], src[2], 0 };
            *dst++ = (char)strtol(hex, NULL, 16);
            src += 3;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

static esp_err_t setup_portal_get_handler(httpd_req_t *req) {
    const size_t html_cap = 4096;
    char *html = malloc(html_cap);
    if (!html) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    snprintf(html, html_cap,
        "<!DOCTYPE html><html lang='vi'><head><meta charset='UTF-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>Cài Đặt Node Thư Viện TQB</title>"
        "<style>body{font-family:sans-serif;background:#0f172a;color:#f8fafc;padding:16px}"
        ".box{max-width:460px;margin:auto;background:#1e293b;padding:18px;border-radius:12px;border:1px solid #38bdf8}"
        "label{display:block;font-size:13px;color:#94a3b8;margin-top:10px}"
        "input,select{width:100%%;padding:9px;margin-top:4px;border-radius:6px;border:1px solid #475569;background:#0f172a;color:#fff;box-sizing:border-box}"
        "button{width:100%%;padding:12px;margin-top:16px;background:#0284c7;color:#fff;border:none;border-radius:8px;font-weight:bold;font-size:15px}"
        "</style></head><body><div class='box'>"
        "<h2 style='color:#38bdf8;margin:0 0 8px 0'>Cài Đặt Node Thư Viện TQB</h2>"
        "<p style='font-size:12px;color:#cbd5e1'>Mật khẩu Wi-Fi & MQTT được bảo mật trong NVS. Mosquitto ACL yêu cầu MQTT Username trùng Hardware ID.</p>"
        "<form method='GET' action='/save'>"
        "<label>1. Tên Wi-Fi (SSID):</label>"
        "<input type='text' name='ssid' value='%s' required>"
        "<label>2. Mật khẩu Wi-Fi (để trống nếu giữ nguyên):</label>"
        "<input type='password' name='pass' value='' placeholder='Nhập mật khẩu mới nếu muốn đổi'>"
        "<label>3. Địa chỉ MQTT Broker:</label>"
        "<input type='text' name='mqtt' value='%s' required>"
        "<label>4. Bảo mật MQTT TLS (Cổng 8883):</label>"
        "<select name='tls'>"
        "<option value='0'%s>Tắt (TCP 1883 - Test LAN)</option>"
        "<option value='1'%s>Bật (MQTTS TLS 8883 - Production)</option>"
        "</select>"
        "<label>5. Hardware ID (nhập AUTO để tự lấy theo MAC chip %s):</label>"
        "<input type='text' name='node_id' value='%s' placeholder='AUTO hoặc tên trạm (vd: Node_All_Sensors)'>"
        "<label>6. MQTT Username (ACL %%u, mặc định = Hardware ID):</label>"
        "<input type='text' name='mqtt_user' value='%s'>"
        "<label>7. MQTT Password / Secret (để trống nếu giữ nguyên):</label>"
        "<input type='password' name='mqtt_pass' value='' placeholder='Nhập MQTT_DEVICE_PASSWORD mới nếu đổi'>"
        "<label>8. Vai trò trạm cảm biến (Node Role):</label>"
        "<select name='role'>"
        "<option value='1'%s>1 - Node Bàn đọc (INMP441 + BH1750 + 3 LED)</option>"
        "<option value='2'%s>2 - Node Cột (SCD40 + BH1750 + INMP441 + Loa + OLED)</option>"
        "<option value='3'%s>3 - Node Kệ sách (SHT30 + BH1750 + Sharp PM2.5 + Gas)</option>"
        "<option value='4'%s>4 - Trạm Đầy Đủ Cảm Biến (Node All Sensors)</option>"
        "</select>"
        "<label>9. Chế độ vận hành:</label>"
        "<select name='mock'>"
        "<option value='0'%s>Phần cứng thật (PCB Altium)</option>"
        "<option value='1'%s>Mô phỏng Gaussian (Test)</option>"
        "</select>"
        "<p style='font-size:11px;color:#94a3b8;margin-top:10px'>* Việc gán Node thuộc Phòng nào & tọa độ trên bản đồ 2D được thực hiện trên giao diện Web Dashboard của Server.</p>"
        "<button type='submit'>Lưu Cấu Hình & Kết Nối Lại</button>"
        "</form></div></body></html>",
        s_cfg.wifi_ssid, s_cfg.mqtt_uri,
        (s_cfg.mqtt_tls_enabled == 0) ? " selected" : "",
        (s_cfg.mqtt_tls_enabled == 1) ? " selected" : "",
        s_cfg.node_id, s_cfg.node_id, s_cfg.mqtt_user,
        (s_cfg.node_role == 1) ? " selected" : "",
        (s_cfg.node_role == 2) ? " selected" : "",
        (s_cfg.node_role == 3) ? " selected" : "",
        (s_cfg.node_role >= 4 || s_cfg.node_role == 0) ? " selected" : "",
        (s_cfg.use_mock_mode == 0) ? " selected" : "",
        (s_cfg.use_mock_mode == 1) ? " selected" : "");

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    esp_err_t ret = httpd_resp_send(req, html, strlen(html));
    free(html);
    return ret;
}

static esp_err_t setup_portal_save_handler(httpd_req_t *req) {
    char query[1024];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[128];
        char prev_node_id[64];
        snprintf(prev_node_id, sizeof(prev_node_id), "%s", s_cfg.node_id);

        if (httpd_query_key_value(query, "ssid", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            strncpy(s_cfg.wifi_ssid, val, sizeof(s_cfg.wifi_ssid) - 1);
            s_cfg.wifi_ssid[sizeof(s_cfg.wifi_ssid) - 1] = '\0';
        }
        if (httpd_query_key_value(query, "pass", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            if (strlen(val) > 0) {
                strncpy(s_cfg.wifi_pass, val, sizeof(s_cfg.wifi_pass) - 1);
                s_cfg.wifi_pass[sizeof(s_cfg.wifi_pass) - 1] = '\0';
            }
        }
        if (httpd_query_key_value(query, "mqtt", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            strncpy(s_cfg.mqtt_uri, val, sizeof(s_cfg.mqtt_uri) - 1);
            s_cfg.mqtt_uri[sizeof(s_cfg.mqtt_uri) - 1] = '\0';
        }
        if (httpd_query_key_value(query, "tls", val, sizeof(val)) == ESP_OK) {
            s_cfg.mqtt_tls_enabled = (atoi(val) != 0) ? 1 : 0;
        }
        if (httpd_query_key_value(query, "node_id", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            if (is_auto_or_empty_id(val)) {
                generate_mac_hardware_id(s_cfg.node_id, sizeof(s_cfg.node_id));
            } else {
                strncpy(s_cfg.node_id, val, sizeof(s_cfg.node_id) - 1);
                s_cfg.node_id[sizeof(s_cfg.node_id) - 1] = '\0';
            }
        }
        if (httpd_query_key_value(query, "mqtt_user", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            if (is_auto_or_empty_id(val)) {
                snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", "Node_All_Sensors");
            } else if (strcmp(s_cfg.node_id, prev_node_id) != 0 && strcmp(val, prev_node_id) == 0) {
                // Nếu chuyển sang mã MAC ESP32_S3_XXXXXX, giữ mqtt_user = Node_All_Sensors để thông qua Mosquitto ACL ngay lập tức
                if (strncmp(s_cfg.node_id, "ESP32_S3_", 9) == 0) {
                    snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", "Node_All_Sensors");
                } else {
                    snprintf(s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user), "%s", s_cfg.node_id);
                }
            } else {
                strncpy(s_cfg.mqtt_user, val, sizeof(s_cfg.mqtt_user) - 1);
                s_cfg.mqtt_user[sizeof(s_cfg.mqtt_user) - 1] = '\0';
            }
        }
        if (httpd_query_key_value(query, "mqtt_pass", val, sizeof(val)) == ESP_OK) {
            url_decode_inplace(val);
            if (strlen(val) > 0) {
                strncpy(s_cfg.mqtt_pass, val, sizeof(s_cfg.mqtt_pass) - 1);
                s_cfg.mqtt_pass[sizeof(s_cfg.mqtt_pass) - 1] = '\0';
            }
        }
        if (httpd_query_key_value(query, "role", val, sizeof(val)) == ESP_OK) {
            uint8_t r = (uint8_t)atoi(val);
            if (r >= 1 && r <= 4) {
                s_cfg.node_role = r;
                if (r == 1)      s_cfg.sensor_mask = ROLE_MASK_NODE1_TABLE;
                else if (r == 2) s_cfg.sensor_mask = ROLE_MASK_NODE2_COLUMN;
                else if (r == 3) s_cfg.sensor_mask = ROLE_MASK_NODE3_SHELF;
                else             s_cfg.sensor_mask = ROLE_MASK_ALL_SENSORS;
            }
        }
        if (httpd_query_key_value(query, "mock", val, sizeof(val)) == ESP_OK) {
            s_cfg.use_mock_mode = (uint8_t)atoi(val);
        }

        save_cfg_to_nvs();

        const char *resp = "<!DOCTYPE html><html lang='vi'><head><meta charset='UTF-8'>"
                           "<meta http-equiv='refresh' content='3;url=http://192.168.4.1/'>"
                           "<body style='background:#0f172a;color:#38bdf8;font-family:sans-serif;padding:32px;text-align:center'>"
                           "<h2>✅ ĐÃ LƯU CẤU HÌNH THÀNH CÔNG!</h2>"
                           "<p style='color:#f8fafc'>ESP32-S3 đang khởi động lại để kết nối mạng mới...</p>"
                           "</body></html>";
        httpd_resp_send(req, resp, strlen(resp));

        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
        return ESP_OK;
    }

    httpd_resp_send_404(req);
    return ESP_FAIL;
}

void ota_remote_start_ap_web_portal(void) {
    if (s_setup_server != NULL) return;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 8;
    config.stack_size = 6144;

    if (httpd_start(&s_setup_server, &config) == ESP_OK) {
        httpd_uri_t get_uri = {
            .uri = "/",
            .method = HTTP_GET,
            .handler = setup_portal_get_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_setup_server, &get_uri);

        httpd_uri_t save_uri = {
            .uri = "/save",
            .method = HTTP_GET,
            .handler = setup_portal_save_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_setup_server, &save_uri);

        ESP_LOGI(TAG, "Web Portal AP da mo tai http://192.168.4.1/");
    }
}
