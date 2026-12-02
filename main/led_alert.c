#include "app_config.h"
#include "led_alert.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <string.h>
#include <strings.h>
#include <math.h>

/**
 * @file led_alert.c
 * @brief Thực thi điều khiển PWM 3 đèn LED (50 Hz tick) kết hợp 2 tầng:
 *        - Tầng 1 (Biên): Chống dội ngưỡng Hysteresis 3 dB + Hold 1.5s vào / 4.0s thoát.
 *        - Tầng 2 (Server): Nhận SET_LED_STATE ("NORMAL", "WARN_PULSE",
 *          "CRITICAL_BLINK", "STAFF_DISPATCHED") từ AlertRuleEngine / DeviceCommandPublisher.
 */

static const char *TAG = "DRV_LED_PWM";

#define LEDC_MODE_USED      LEDC_LOW_SPEED_MODE
#define LEDC_TIMER_USED     LEDC_TIMER_0
#define LEDC_DUTY_RES       LEDC_TIMER_10_BIT
#define LEDC_MAX_DUTY       1023
#define LEDC_CH_GREEN       LEDC_CHANNEL_0
#define LEDC_CH_BLUE        LEDC_CHANNEL_1
#define LEDC_CH_RED         LEDC_CHANNEL_2

typedef enum {
    ALERT_STATE_GREEN            = 0,
    ALERT_STATE_BLUE             = 1,
    ALERT_STATE_RED              = 2,
    ALERT_STATE_STAFF_DISPATCHED = 3
} alert_zone_state_t;

static SemaphoreHandle_t s_led_mutex = NULL;

// --- Trạng thái Tầng 1 (Edge Autonomous FSM) ---
static alert_zone_state_t s_state = ALERT_STATE_GREEN;
static float s_latest_laeq = 40.0f;
static float s_latest_peak = 42.0f;

static int64_t s_above_red_since_us  = 0;
static int64_t s_below_red_since_us  = 0;
static int64_t s_above_blue_since_us = 0;
static int64_t s_below_blue_since_us = 0;
static int64_t s_red_entered_at_us   = 0;
static int64_t s_green_entered_at_us = 0;
static bool    s_recovering_from_red = false;

// --- Trạng thái Tầng 2 (Server Command Override) ---
static bool               s_server_override_active = false;
static alert_zone_state_t s_server_override_state  = ALERT_STATE_GREEN;
static int64_t            s_server_override_at_us  = 0;

// --- Giá trị PWM hiện hành (để làm mượt chuyển cảnh) ---
static float s_duty_g = 0.0f;
static float s_duty_b = 0.0f;
static float s_duty_r = 0.0f;

static void apply_pwm_outputs(float g, float b, float r) {
    uint32_t dg = (uint32_t)app_clampf(g, 0.0f, (float)LEDC_MAX_DUTY);
    uint32_t db = (uint32_t)app_clampf(b, 0.0f, (float)LEDC_MAX_DUTY);
    uint32_t dr = (uint32_t)app_clampf(r, 0.0f, (float)LEDC_MAX_DUTY);

    ledc_set_duty(LEDC_MODE_USED, LEDC_CH_GREEN, dg);
    ledc_update_duty(LEDC_MODE_USED, LEDC_CH_GREEN);
    ledc_set_duty(LEDC_MODE_USED, LEDC_CH_BLUE, db);
    ledc_update_duty(LEDC_MODE_USED, LEDC_CH_BLUE);
    ledc_set_duty(LEDC_MODE_USED, LEDC_CH_RED, dr);
    ledc_update_duty(LEDC_MODE_USED, LEDC_CH_RED);
}

static const char* state_to_str(alert_zone_state_t st) {
    switch (st) {
        case ALERT_STATE_RED:              return "RED_ALERT";
        case ALERT_STATE_BLUE:             return "BLUE_WARNING";
        case ALERT_STATE_STAFF_DISPATCHED: return "STAFF_DISPATCHED";
        default:                           return "GREEN_NORMAL";
    }
}

static alert_zone_state_t resolve_effective_state_locked(int64_t now_us, bool *is_server_override_out) {
    if (s_server_override_active) {
        int64_t ttl_us = (int64_t)SERVER_LED_OVERRIDE_TTL_SEC * 1000000LL;
        if ((now_us - s_server_override_at_us) >= ttl_us) {
            s_server_override_active = false;
            ESP_LOGW(TAG, "Server LED override het han TTL (%ds) -> Tra quyen cho FSM bien", SERVER_LED_OVERRIDE_TTL_SEC);
        }
    }

    if (is_server_override_out) {
        *is_server_override_out = s_server_override_active;
    }
    return s_server_override_active ? s_server_override_state : s_state;
}

void led_alert_init(void) {
    if (s_led_mutex == NULL) {
        s_led_mutex = xSemaphoreCreateMutex();
    }

    ledc_timer_config_t timer_conf = {
        .speed_mode      = LEDC_MODE_USED,
        .duty_resolution = LEDC_DUTY_RES,
        .timer_num       = LEDC_TIMER_USED,
        .freq_hz         = 5000,
        .clk_cfg         = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_conf);

    ledc_channel_config_t ch_green = {
        .gpio_num   = LED_GREEN_PIN,
        .speed_mode = LEDC_MODE_USED,
        .channel    = LEDC_CH_GREEN,
        .timer_sel  = LEDC_TIMER_USED,
        .duty       = 0,
        .hpoint     = 0
    };
    ledc_channel_config_t ch_blue = {
        .gpio_num   = LED_BLUE_PIN,
        .speed_mode = LEDC_MODE_USED,
        .channel    = LEDC_CH_BLUE,
        .timer_sel  = LEDC_TIMER_USED,
        .duty       = 0,
        .hpoint     = 0
    };
    ledc_channel_config_t ch_red = {
        .gpio_num   = LED_RED_PIN,
        .speed_mode = LEDC_MODE_USED,
        .channel    = LEDC_CH_RED,
        .timer_sel  = LEDC_TIMER_USED,
        .duty       = 0,
        .hpoint     = 0
    };

    ledc_channel_config(&ch_green);
    ledc_channel_config(&ch_blue);
    ledc_channel_config(&ch_red);

    apply_pwm_outputs(0.0f, 0.0f, 0.0f);
    s_green_entered_at_us = esp_timer_get_time();
    ESP_LOGI(TAG, "Khoi tao LED PWM 2 Tang (G=%d, B=%d, R=%d) | Red=%d Hz | Hyst=%.1f dB | TTL=%ds",
             LED_GREEN_PIN, LED_BLUE_PIN, LED_RED_PIN, LED_BLINK_FREQ_HZ, NOISE_HYST_DB, SERVER_LED_OVERRIDE_TTL_SEC);
}

void led_alert_update_level(float laeq_db, float peak_db, char *status_out) {
    int64_t now_us = esp_timer_get_time();

    if (s_led_mutex != NULL) {
        xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
    }

    s_latest_laeq = laeq_db;
    s_latest_peak = peak_db;

    float red_exit_db  = NOISE_LIMIT_ALERT_DB - NOISE_HYST_DB; // 62.0 dBA
    float blue_exit_db = NOISE_LIMIT_SAFE_DB - NOISE_HYST_DB;  // 42.0 dBA

    // Luôn cập nhật FSM tại biên để giữ phản xạ độc lập nếu mất mạng/hết TTL
    if (s_state == ALERT_STATE_RED) {
        if (laeq_db < red_exit_db) {
            s_recovering_from_red = true;
            if (s_below_red_since_us == 0) s_below_red_since_us = now_us;
            if ((now_us - s_below_red_since_us) >= (int64_t)NOISE_EXIT_HOLD_MS * 1000LL) {
                s_state = (laeq_db > NOISE_LIMIT_SAFE_DB) ? ALERT_STATE_BLUE : ALERT_STATE_GREEN;
                s_below_red_since_us = 0;
                s_above_red_since_us = 0;
                s_recovering_from_red = false;
                if (s_state == ALERT_STATE_GREEN) {
                    s_green_entered_at_us = now_us;
                }
            }
        } else {
            s_below_red_since_us = 0;
            s_recovering_from_red = false;
        }
    } else {
        if (peak_db >= NOISE_PEAK_INSTANT_DB) {
            // Fail-safe tại biên: Xung ồn đột ngột >= 85 dBA luôn ưu tiên nháy Đỏ ngay lập tức
            s_state = ALERT_STATE_RED;
            s_red_entered_at_us = now_us;
            s_above_red_since_us = 0;
            s_below_red_since_us = 0;
            s_recovering_from_red = false;
            if (s_server_override_active && s_server_override_state != ALERT_STATE_RED) {
                s_server_override_active = false;
                ESP_LOGW(TAG, "Xung dinh %.1f dBA >= %.1f dBA -> Huy override Server, kich RED_ALERT tai bien!",
                         peak_db, NOISE_PEAK_INSTANT_DB);
            }
        } else if (laeq_db > NOISE_LIMIT_ALERT_DB) {
            if (s_above_red_since_us == 0) s_above_red_since_us = now_us;
            if ((now_us - s_above_red_since_us) >= (int64_t)NOISE_ENTER_HOLD_MS * 1000LL) {
                s_state = ALERT_STATE_RED;
                s_red_entered_at_us = now_us;
                s_above_red_since_us = 0;
                s_below_red_since_us = 0;
                s_recovering_from_red = false;
            }
        } else {
            s_above_red_since_us = 0;
        }

        if (s_state == ALERT_STATE_BLUE) {
            if (laeq_db < blue_exit_db) {
                if (s_below_blue_since_us == 0) s_below_blue_since_us = now_us;
                if ((now_us - s_below_blue_since_us) >= (int64_t)NOISE_EXIT_HOLD_MS * 1000LL) {
                    s_state = ALERT_STATE_GREEN;
                    s_green_entered_at_us = now_us;
                    s_below_blue_since_us = 0;
                    s_above_blue_since_us = 0;
                }
            } else {
                s_below_blue_since_us = 0;
            }
        } else if (s_state == ALERT_STATE_GREEN) {
            if (laeq_db > NOISE_LIMIT_SAFE_DB) {
                if (s_above_blue_since_us == 0) s_above_blue_since_us = now_us;
                if ((now_us - s_above_blue_since_us) >= (int64_t)NOISE_ENTER_HOLD_MS * 1000LL) {
                    s_state = ALERT_STATE_BLUE;
                    s_above_blue_since_us = 0;
                    s_below_blue_since_us = 0;
                }
            } else {
                s_above_blue_since_us = 0;
            }
        }
    }

    alert_zone_state_t effective = resolve_effective_state_locked(now_us, NULL);
    if (status_out) {
        strcpy(status_out, state_to_str(effective));
    }

    if (s_led_mutex != NULL) {
        xSemaphoreGive(s_led_mutex);
    }
}

void led_alert_set_state(float laeq, char *status_out) {
    led_alert_update_level(laeq, laeq, status_out);
}

void led_alert_get_status(char *status_out, size_t max_len) {
    if (!status_out || max_len == 0) return;
    int64_t now_us = esp_timer_get_time();
    if (s_led_mutex != NULL) {
        xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
    }
    alert_zone_state_t effective = resolve_effective_state_locked(now_us, NULL);
    snprintf(status_out, max_len, "%s", state_to_str(effective));
    if (s_led_mutex != NULL) {
        xSemaphoreGive(s_led_mutex);
    }
}

bool led_alert_should_beep(void) {
    int64_t now_us = esp_timer_get_time();
    bool res = false;
    bool is_override = false;

    if (s_led_mutex != NULL) {
        xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
    }

    alert_zone_state_t effective = resolve_effective_state_locked(now_us, &is_override);
    if (effective == ALERT_STATE_STAFF_DISPATCHED) {
        // Thủ thư đã nhận xử lý trên Web -> tắt bíp loa để tránh làm phiền thêm
        res = false;
    } else if (effective == ALERT_STATE_RED) {
        bool allow_edge_red = (!is_override && !s_recovering_from_red);
        if ((is_override || allow_edge_red) &&
            (now_us - s_red_entered_at_us) >= (int64_t)SPEAKER_MIN_HOLD_MS * 1000LL) {
            res = true;
        }
    }

    if (s_led_mutex != NULL) {
        xSemaphoreGive(s_led_mutex);
    }
    return res;
}

void led_alert_apply_server_command(const char *led_state, const char *reason) {
    if (!led_state || led_state[0] == '\0') return;
    int64_t now_us = esp_timer_get_time();

    if (s_led_mutex != NULL) {
        xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
    }

    if (strcasecmp(led_state, "NORMAL") == 0) {
        s_server_override_active = false;
        s_server_override_state  = ALERT_STATE_GREEN;
        s_state                  = ALERT_STATE_GREEN;
        s_green_entered_at_us    = now_us;
        s_recovering_from_red    = false;
        s_above_red_since_us     = 0;
        s_below_red_since_us     = 0;
        s_above_blue_since_us    = 0;
        s_below_blue_since_us    = 0;
    } else if (strcasecmp(led_state, "WARN_PULSE") == 0) {
        s_server_override_active = true;
        s_server_override_state  = ALERT_STATE_BLUE;
        s_server_override_at_us  = now_us;
    } else if (strcasecmp(led_state, "CRITICAL_BLINK") == 0) {
        s_server_override_active = true;
        s_server_override_state  = ALERT_STATE_RED;
        s_server_override_at_us  = now_us;
        s_red_entered_at_us      = now_us;
        s_recovering_from_red    = false;
    } else if (strcasecmp(led_state, "STAFF_DISPATCHED") == 0) {
        s_server_override_active = true;
        s_server_override_state  = ALERT_STATE_STAFF_DISPATCHED;
        s_server_override_at_us  = now_us;
    } else {
        ESP_LOGW(TAG, "Khong nhan dien duoc led_state tu Server: %s", led_state);
    }

    if (s_led_mutex != NULL) {
        xSemaphoreGive(s_led_mutex);
    }

    ESP_LOGI(TAG, "⚡ [SERVER LED COMMAND] state=%s | reason=%s",
             led_state, (reason && reason[0]) ? reason : "N/A");
}

void led_alert_clear_server_override(void) {
    if (s_led_mutex != NULL) {
        xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
    }
    if (s_server_override_active) {
        s_server_override_active = false;
        ESP_LOGW(TAG, "Da xoa Server LED override -> Quay ve che do tu tri tai bien");
    }
    if (s_led_mutex != NULL) {
        xSemaphoreGive(s_led_mutex);
    }
}

static void led_alert_task(void *pvParameters) {
    ESP_LOGI(TAG, "LED Alert PWM Task bat dau tren Core %d (Tick %d ms, Red %d Hz)",
             xPortGetCoreID(), LED_TASK_PERIOD_MS, LED_BLINK_FREQ_HZ);

    const uint32_t blink_period_us = 1000000U / LED_BLINK_FREQ_HZ; // ~333,333 us
#if ENABLE_PERF_PROFILING
    uint32_t led_ticks = 0;
#endif

    while (1) {
        int64_t now_us = esp_timer_get_time();
        alert_zone_state_t st;
        bool is_override = false;
        float laeq;
        bool recovering;
        int64_t green_since;

        if (s_led_mutex != NULL) {
            xSemaphoreTake(s_led_mutex, pdMS_TO_TICKS(10));
        }
        st = resolve_effective_state_locked(now_us, &is_override);
        laeq = s_latest_laeq;
        recovering = (!is_override) && s_recovering_from_red;
        green_since = s_green_entered_at_us;
        if (s_led_mutex != NULL) {
            xSemaphoreGive(s_led_mutex);
        }

        float target_g = 0.0f;
        float target_b = 0.0f;
        float target_r = 0.0f;

        if (st == ALERT_STATE_RED) {
            if (!recovering) {
                bool on_phase = ((uint64_t)now_us % blink_period_us) < (blink_period_us / 2U);
                target_r = on_phase ? (float)LEDC_MAX_DUTY : 0.0f;
                s_duty_r = target_r; // Nháy tức thì 3 Hz không trễ ramp
            } else {
                float ratio = app_clampf((laeq - 42.0f) / 23.0f, 0.0f, 1.0f);
                target_r = 350.0f * ratio;
                target_b = 450.0f * (1.0f - 0.5f * ratio);
            }
        } else if (st == ALERT_STATE_STAFF_DISPATCHED) {
            // Thủ thư đang tới xử lý: Hiệu ứng Cyan (Xanh lá + Xanh dương) thở êm ~0.5 Hz
            float phase = 0.5f * (1.0f + sinf((float)now_us * 3.1415926f / 1000000.0f));
            target_g = 180.0f + phase * 320.0f;
            target_b = 220.0f + phase * 380.0f;
        } else if (st == ALERT_STATE_BLUE) {
            if (is_override) {
                // WARN_PULSE từ Backend: Xanh dương nhịp thở êm ~0.6 Hz
                float phase = 0.5f * (1.0f + sinf((float)now_us * 3.7699f / 1000000.0f));
                target_b = 180.0f + phase * 650.0f;
            } else {
                float ratio = app_clampf((laeq - 42.0f) / (NOISE_LIMIT_ALERT_DB - 42.0f), 0.15f, 1.0f);
                target_b = 180.0f + ratio * 750.0f;
            }
        } else {
            int64_t quiet_ms = (now_us - green_since) / 1000LL;
            if (quiet_ms < LED_GREEN_FADE_MS) {
                float fade = 1.0f - ((float)quiet_ms / (float)LED_GREEN_FADE_MS);
                target_g = 520.0f * app_clampf(fade, 0.0f, 1.0f);
            } else {
                target_g = 0.0f;
            }
        }

        // Làm mượt PWM (smooth ramp mỗi 20ms) cho chuyển màu & tắt dần
        const float alpha = 0.18f;
        s_duty_g += alpha * (target_g - s_duty_g);
        s_duty_b += alpha * (target_b - s_duty_b);
        if (!(st == ALERT_STATE_RED && !recovering)) {
            s_duty_r += alpha * (target_r - s_duty_r);
        }

        apply_pwm_outputs(s_duty_g, s_duty_b, s_duty_r);
#if ENABLE_PERF_PROFILING
        led_ticks++;
        if (led_ticks % (uint32_t)(PERF_LOG_PERIOD_SEC * (1000 / LED_TASK_PERIOD_MS)) == 0) {
            ESP_LOGI(TAG, "[PERF][led_alert_task] HWM=%uB",
                     (unsigned int)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(LED_TASK_PERIOD_MS));
    }
}

void led_alert_start_task(void) {
    xTaskCreatePinnedToCore(
        led_alert_task,
        "led_alert_task",
        3072,
        NULL,
        4,
        NULL,
        CORE_APP_DSP
    );
}
