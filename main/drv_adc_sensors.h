#pragma once
#include "app_config.h"
#include "esp_err.h"

/**
 * @file drv_adc_sensors.h
 * @brief Driver phần cứng ADC1 & Xung định thời micro-giây trên ESP32-S3:
 *        Cảm biến bụi Sharp GP2Y1014AU0F:
 *        - GPIO 10 (DUST_PULSE): Xung 320us kích cực Base BJT SS8050 (Q_DUST NPN).
 *        - GPIO 3  (DUST_ADC)  : Đọc ADC1_CH2 qua cầu phân áp R2=10k, R3=20k + Cf=1nF -> Nhân 1.5.
 */

// Khởi tạo ngoại vi ADC1 (12-bit, Atten 12dB) và chân GPIO 10 kích xung
esp_err_t drv_adc_sensors_init(void);

// Đọc nồng độ bụi mịn PM2.5 (ug/m3) theo giản đồ xung 280us và nhân hệ số phục hồi 1.5
float drv_sharp_gp2y10_read_pm25(void);

// Đọc toàn bộ các phân đoạn kích thước hạt bụi (PM1.0, PM2.5, PM4.0, PM10)
void drv_dust_read_all_fractions(float *pm1_0, float *pm2_5, float *pm4_0, float *pm10);
