# Đề Xuất Cập Nhật Backend `AIoTLibTQB` (`c7ba3f3`) Để Đồng Bộ Tối Ưu Với Firmware Phần Cứng ESP32-S3

> **Đối tượng nhận:** Châu (Phụ trách Backend Spring Boot 3.5.8 / Docker / Mosquitto / Next.js)  
> **Cơ sở đối chiếu:** Mã nguồn `AIoTLibTQB` tại commit mới nhất `c7ba3f3`, Catalog 96 ảnh chụp, và Firmware ESP32-S3 (`Node_All_Sensors` v1.2.1).  
> **Mục tiêu:** Giữ nguyên toàn bộ kiến trúc mới (`c7ba3f3`, 2-tier LED Alert Engine, Adaptive Zoom, Furniture Editor), đồng thời vá **5 điểm kỹ thuật** bên Backend/Docker/Simulator để mạch phần cứng ESP32-S3 thật (I2S 16 kHz, CO2 SCD40, UPS Pin 18650, Flash SPIFFS 1MB) kết nối trơn tru qua Wi-Fi LAN và sửa luôn 2 lỗi nội tại đang tồn tại ở `c7ba3f3`.

---

## Tổng Quan 5 Hạng Mục Cần Cập Nhật Bên Backend

| STT | Mức độ | File chịu ảnh hưởng | Tóm tắt vấn đề & Lợi ích |
|---:|---|---|---|
| **1** | **BLOCKER** | `docker-compose.yml`, `mosquitto/docker-entrypoint.sh` | Mở port `1883` ra Wi-Fi LAN cho mạch ESP32-S3 thật, thêm tài khoản `Node_All_Sensors` vào Mosquitto `DEV_ID`, tối ưu Java 21 Virtual Thread Pool. |
| **2** | **BLOCKER** | `tools/iot-simulator/src/index.js`, `dto/mqtt/DeviceCommandPayload.java` | Sửa lỗi lệch key JSON lệnh LED (`"command"` vs `"action"`) khiến chính Simulator hiện tại cũng không nhận được lệnh `SET_LED_STATE` từ Backend. |
| **3** | **MAJOR** | `TelemetryPayload.java`, `EnvironmentMetrics.java`, `TelemetrySanitizerService.java`, `MqttMessageDispatcherService.java`, `ComfortScoreService.java` | Bảo toàn dữ liệu cảm biến thật `co2` (SCD40) & `ups` (Pin 18650), chặn gói `is_replay` từ Flash SPIFFS ghi đè đồng hồ Live và tránh bottleneck ánh sáng giả khi phòng tắt đèn vắng người. |
| **4** | **MAJOR** | `TelemetrySanitizerService.java` | Chuẩn hóa trung bình năng lượng âm học theo IEC 61672-1 ($10\log_{10}$) thay cho trung bình cộng dB, và ưu tiên giá trị `noise_peak` thật từ bộ DSP I2S `16 kHz` của phần cứng. |
| **5** | **MAJOR** | `UserResponse.java`, `DeviceResponse.java`, `DeviceRegistrationResponse.java` | Sửa lỗi Jackson serialize `boolean isActive` thành `"active"` làm toàn bộ tài khoản (kể cả `admin`) hiển thị badge đỏ **"Đã khóa" / "Đã vô hiệu hóa"** trên UI. |

---

## 1. Hạ tầng Docker Compose & Mosquitto (`docker-compose.yml` & `mosquitto/docker-entrypoint.sh`)

### Vấn đề
1. **`docker-compose.yml:96`** đang bind `"127.0.0.1:1883:1883"` → chỉ cho phép kết nối từ chính máy chủ chạy Docker. Mạch **ESP32-S3 thật** kết nối qua Wi-Fi LAN tới IP máy chủ sẽ bị từ chối kết nối TCP ở cổng `1883`.
2. **`docker-compose.yml:83`** và **`mosquitto/docker-entrypoint.sh:21`** chưa có định danh phần cứng mặc định `Node_All_Sensors` trong danh sách `DEV_ID` nạp vào `password.txt` (trong khi `mosquitto.conf:20` bật `allow_anonymous false` và `acl.conf:16-18` ép `username == hardwareId`).
3. **`docker-compose.yml:136`** chưa đặt tham số carrier pool cho Java 21 Virtual Threads khi nhận nhiều bản tin MQTT đồng thời.

### Cách sửa (`docker-compose.yml`)
```diff
--- a/docker-compose.yml
+++ b/docker-compose.yml
@@ -80,7 +80,7 @@ services:
         mosquitto_passwd -b "$$PASSWD_FILE" "$${MQTT_USERNAME:-aiot_backend}" "$${MQTT_PASSWORD:-CHANGE_ME_LOCAL_DEV_MQTT}"
         mosquitto_passwd -b "$$PASSWD_FILE" "$${MQTT_ADMIN_USERNAME:-admin}" "$${MQTT_ADMIN_PASSWORD:-CHANGE_ME_LOCAL_DEV_ADMIN}"
         DEV_PASS="$${MQTT_DEVICE_PASSWORD:-$${MQTT_PASSWORD:-CHANGE_ME_LOCAL_DEV_MQTT}}"
-        for DEV_ID in ESP32S3_ZONE_A_001 ESP32_ROOM_101 ESP32_ROOM_101_CTR ESP32_ROOM_101_DOOR ESP32_ROOM_102 ESP32_ROOM_102_B ESP32_ROOM_102_C ESP32_STORAGE_201 ESP32_STORAGE_201_B ESP32_STORAGE_201_C ESP32_HALL_001_A ESP32_HALL_001_B ESP32_HALL_001_C ESP32_TQB_301_NW ESP32_TQB_301_NE ESP32_TQB_301_CTR ESP32_TQB_301_DOOR ESP32_TQB_302_QUIET ESP32_TQB_302_WIN ESP32_TQB_303_QUIET ESP32_TQB_306_ARC ESP32_TQB_501_NE ESP32_TQB_501_CTR ESP32_TQB_506_GRP ESP32_TQB_508_GRP ESP32_TQB_509_GRP; do
+        for DEV_ID in Node_All_Sensors ESP32S3_ZONE_A_001 ESP32_ROOM_101 ESP32_ROOM_101_CTR ESP32_ROOM_101_DOOR ESP32_ROOM_102 ESP32_ROOM_102_B ESP32_ROOM_102_C ESP32_STORAGE_201 ESP32_STORAGE_201_B ESP32_STORAGE_201_C ESP32_HALL_001_A ESP32_HALL_001_B ESP32_HALL_001_C ESP32_TQB_301_NW ESP32_TQB_301_NE ESP32_TQB_301_CTR ESP32_TQB_301_DOOR ESP32_TQB_302_QUIET ESP32_TQB_302_WIN ESP32_TQB_303_QUIET ESP32_TQB_306_ARC ESP32_TQB_501_NE ESP32_TQB_501_CTR ESP32_TQB_506_GRP ESP32_TQB_508_GRP ESP32_TQB_509_GRP; do
           mosquitto_passwd -b "$$PASSWD_FILE" "$$DEV_ID" "$$DEV_PASS"
         done
         chown -R mosquitto:mosquitto /mosquitto/data /mosquitto/log 2>/dev/null || true
@@ -93,7 +93,7 @@ services:
       MQTT_ADMIN_PASSWORD: ${MQTT_ADMIN_PASSWORD:-CHANGE_ME_LOCAL_DEV_ADMIN}
       MQTT_DEVICE_PASSWORD: ${MQTT_DEVICE_PASSWORD:-CHANGE_ME_LOCAL_DEV_DEVICE}
     ports:
-      - "127.0.0.1:1883:1883"
+      - "1883:1883"
```
Và bổ sung vào `environment:` của service `backend` (`docker-compose.yml:136`):
```yaml
      - JAVA_OPTS=-XX:+UseContainerSupport -XX:MaxRAMPercentage=75.0 -Djdk.virtualThreadScheduler.parallelism=32 -Djdk.virtualThreadScheduler.maxPoolSize=128
```
*(Nếu dùng `mosquitto/docker-entrypoint.sh:21` ngoài Docker Compose, bổ sung `Node_All_Sensors` vào biến `DEVICE_IDS` tương tự).*

---

## 2. Sửa Lệch Key JSON Lệnh Điều Khiển LED 2 Tầng (`tools/iot-simulator/src/index.js`)

### Vấn đề
- Backend tại `DeviceCommandPublisherImpl.java:84` và `DeviceCommandPayload.java:16` đang gửi JSON có key là **`"command": "SET_LED_STATE"`**:
  ```json
  { "command": "SET_LED_STATE", "hardware_id": "ESP32_ROOM_101", "led_state": "WARN_PULSE", ... }
  ```
- Nhưng Simulator tại `tools/iot-simulator/src/index.js:129` lại đọc **`cmd.action === 'SET_LED_STATE'`**, dẫn đến Simulator tự bỏ qua toàn bộ lệnh LED do Backend gửi xuống!

### Cách sửa (`tools/iot-simulator/src/index.js`)
```diff
--- a/tools/iot-simulator/src/index.js
+++ b/tools/iot-simulator/src/index.js
@@ -126,7 +126,8 @@ export class IoTCircuitSimulator {
   handleCommandMessage(hardwareId, rawPayload) {
     try {
       const cmd = JSON.parse(rawPayload.toString('utf-8'));
-      if (cmd && cmd.action === 'SET_LED_STATE' && cmd.led_state) {
+      const commandName = cmd?.command || cmd?.action || cmd?.cmd;
+      if (cmd && commandName === 'SET_LED_STATE' && cmd.led_state) {
         this.deviceLedStates.set(hardwareId, cmd.led_state);
         console.log(
           `[LED] Device [${hardwareId}] LED -> ${cmd.led_state}` +
```
*(Bên Firmware ESP32-S3 cũng sẽ cập nhật để đọc ưu tiên `"command": "SET_LED_STATE"` đồng bộ 100% với `DeviceCommandPayload.java`).*

---

## 3. Bảo Toàn Dữ Liệu Cảm Biến Thật (`CO2` SCD40, `UPS`) & Xử Lý An Toàn Gói Xả Bù `is_replay`

### Vấn đề ở `c7ba3f3`
1. `TelemetryPayload.java:87-91` và `EnvironmentMetrics.java:11-15` thiếu trường `co2` (và tùy chọn `ups`), khiến số đo từ cảm biến CO2 **Sensirion SCD40** trên mạch thật bị bỏ đi khi lưu MongoDB.
2. Khi ESP32-S3 mất Wi-Fi rồi kết nối lại, module Flash SPIFFS 1MB sẽ xả bù các gói tin lịch sử kèm cờ `"is_replay": true`. Hiện tại `MqttMessageDispatcherService.java:241` chỉ bỏ qua đánh giá Alert nếu trễ `> 60s` (`isStalePacket`), nhưng:
   - Nếu gói xả bù mới chậm `< 60s`, nó vẫn có thể kích hoạt Alert giả hoặc `SENSOR_MALFUNCTION`.
   - Tại `MqttMessageDispatcherService.java:303-315`, Backend **vẫn ghi đè bản ghi quá khứ vào `latestTelemetryCache`**, làm đồng hồ/giá trị Live trên giao diện Web bị giật lùi về thời điểm cũ.
3. Trong `ComfortScoreService.java:141`, khi phòng đọc tắt đèn do vắng người (`sLight <= 40.0` nhưng yên tĩnh `sAcoustic >= 75.0`), công thức Liebig bị `sLight` làm nghẽn cổ chai kéo tụt toàn bộ điểm tiện nghi xuống thấp bất hợp lý.

### Cách sửa (5 file Backend)

#### 3.1. `src/main/java/com/example/AIoTLibTQB/dto/mqtt/TelemetryPayload.java`
```diff
--- a/src/main/java/com/example/AIoTLibTQB/dto/mqtt/TelemetryPayload.java
+++ b/src/main/java/com/example/AIoTLibTQB/dto/mqtt/TelemetryPayload.java
@@ -1,6 +1,7 @@
 package com.example.AIoTLibTQB.dto.mqtt;
 
 import com.fasterxml.jackson.annotation.JsonAlias;
+import com.fasterxml.jackson.annotation.JsonIgnoreProperties;
 import com.fasterxml.jackson.annotation.JsonProperty;
 import lombok.*;
 import lombok.experimental.FieldDefaults;
@@ -9,6 +10,7 @@ import lombok.experimental.FieldDefaults;
 @Builder
 @NoArgsConstructor
 @AllArgsConstructor
+@JsonIgnoreProperties(ignoreUnknown = true)
 @FieldDefaults(level = AccessLevel.PRIVATE)
 public class TelemetryPayload {
 
@@ -18,6 +20,10 @@ public class TelemetryPayload {
 
     Long timestamp;
 
+    @JsonProperty("is_replay")
+    @JsonAlias({"isReplay", "replay"})
+    Boolean isReplay;
+
     @JsonProperty("wifi_rssi")
     @JsonAlias("wifiRssi")
     Integer wifiRssi;
@@ -28,6 +34,7 @@ public class TelemetryPayload {
     @Builder
     @NoArgsConstructor
     @AllArgsConstructor
+    @JsonIgnoreProperties(ignoreUnknown = true)
     @FieldDefaults(level = AccessLevel.PRIVATE)
     public static class TelemetryData {
         AcousticsData acoustics;
@@ -43,6 +50,7 @@ public class TelemetryPayload {
     @Builder
     @NoArgsConstructor
     @AllArgsConstructor
+    @JsonIgnoreProperties(ignoreUnknown = true)
     @FieldDefaults(level = AccessLevel.PRIVATE)
     public static class AcousticsData {
         ...
     }
@@ -62,6 +70,7 @@ public class TelemetryPayload {
     @Builder
     @NoArgsConstructor
     @AllArgsConstructor
+    @JsonIgnoreProperties(ignoreUnknown = true)
     @FieldDefaults(level = AccessLevel.PRIVATE)
     public static class AirQualityData {
         ...
     }
@@ -83,10 +92,12 @@ public class TelemetryPayload {
     @Builder
     @NoArgsConstructor
     @AllArgsConstructor
+    @JsonIgnoreProperties(ignoreUnknown = true)
     @FieldDefaults(level = AccessLevel.PRIVATE)
     public static class EnvironmentData {
         Double temperature;
         Double humidity;
         Double lux;
+        Double co2;
     }
 }
```

#### 3.2. `src/main/java/com/example/AIoTLibTQB/document/EnvironmentMetrics.java`
```diff
--- a/src/main/java/com/example/AIoTLibTQB/document/EnvironmentMetrics.java
+++ b/src/main/java/com/example/AIoTLibTQB/document/EnvironmentMetrics.java
@@ -12,4 +12,5 @@ public class EnvironmentMetrics {
     Double temperature;
     Double humidity;
     Double lux;
+    Double co2;
 }
```

#### 3.3. `src/main/java/com/example/AIoTLibTQB/service/TelemetrySanitizerService.java` (phần CO2)
```diff
@@ -39,6 +39,8 @@ public class TelemetrySanitizerService {
     public static final double HUMIDITY_MAX = 100.0;
     public static final double LUX_MIN = 0.0;
     public static final double LUX_MAX = 65535.0;
+    public static final double CO2_MIN = 300.0;
+    public static final double CO2_MAX = 5000.0;
...
@@ -246,16 +248,18 @@ public class TelemetrySanitizerService {
         Double temp = sanitizeField(deviceId, "env.temperature", (in != null ? in.getTemperature() : null), TEMP_MIN, TEMP_MAX, now, tracker);
         Double hum = sanitizeField(deviceId, "env.humidity", (in != null ? in.getHumidity() : null), HUMIDITY_MIN, HUMIDITY_MAX, now, tracker);
         Double lux = sanitizeField(deviceId, "env.lux", (in != null ? in.getLux() : null), LUX_MIN, LUX_MAX, now, tracker);
+        Double co2 = sanitizeField(deviceId, "env.co2", (in != null ? in.getCo2() : null), CO2_MIN, CO2_MAX, now, tracker);
 
-        if (temp == null && hum == null && lux == null) {
+        if (temp == null && hum == null && lux == null && co2 == null) {
             return null;
         }
 
         return EnvironmentMetrics.builder()
                 .temperature(temp)
                 .humidity(hum)
                 .lux(lux)
+                .co2(co2)
                 .build();
     }
```

#### 3.4. `src/main/java/com/example/AIoTLibTQB/service/MqttMessageDispatcherService.java`
```diff
--- a/src/main/java/com/example/AIoTLibTQB/service/MqttMessageDispatcherService.java
+++ b/src/main/java/com/example/AIoTLibTQB/service/MqttMessageDispatcherService.java
@@ -239,6 +239,7 @@ public class MqttMessageDispatcherService {
             Instant now = Instant.now();
             Instant timestamp = parseAndNormalizeTimestamp(telemetryPayload.getTimestamp(), now, hardwareId);
             boolean isStalePacket = Duration.between(timestamp, now).compareTo(STALE_ALERT_EVALUATION_THRESHOLD) > 0;
+            boolean isReplay = Boolean.TRUE.equals(telemetryPayload.getIsReplay());
 
             boolean emptyCleanMetrics = isEmptyMetrics(sanitized);
             boolean hasOutOfBoundsSensor = sanitized != null && sanitized.isHasOutOfBoundsSensor();
@@ -246,7 +247,7 @@ public class MqttMessageDispatcherService {
 
             // Đánh giá sức khỏe phần cứng cảm biến trước khi bỏ qua bản tin rỗng,
             // đảm bảo cảm biến hỏng hoàn toàn (> 30s) vẫn kích hoạt SENSOR_MALFUNCTION.
-            if (alertService != null && !isStalePacket && (!emptyCleanMetrics || hasOutOfBoundsSensor)) {
+            if (alertService != null && !isStalePacket && !isReplay && (!emptyCleanMetrics || hasOutOfBoundsSensor)) {
                 alertService.evaluateSensorHealth(
                         device.getId(),
                         device.getHardwareId(),
@@ -266,11 +267,11 @@ public class MqttMessageDispatcherService {
 
             // Đánh giá cảnh báo FSM theo thời gian thực (in-memory, không query DB) với dữ liệu đã lọc sạch
             // Bỏ qua các bản tin cũ gửi bù sau khi mất mạng (trễ > 60 giây) để tránh báo động giả
-            if (alertService != null && !isStalePacket) {
+            if (alertService != null && !isStalePacket && !isReplay) {
                 TelemetryPayload.TelemetryData cleanData = toTelemetryData(sanitized);
                 alertService.evaluateTelemetry(device.getId(), device.getHardwareId(), device.getRoomId(), device.getZoneId(), cleanData);
-            } else if (isStalePacket) {
-                log.debug("Skipped FSM alert evaluation for stale buffered telemetry: hardwareId={}, packetTs={}, now={}",
-                        hardwareId, timestamp, now);
+            } else if (isStalePacket || isReplay) {
+                log.debug("Skipped FSM alert evaluation for stale/replay telemetry: hardwareId={}, packetTs={}, isReplay={}, now={}",
+                        hardwareId, timestamp, isReplay, now);
             }
@@ -301,17 +302,22 @@ public class MqttMessageDispatcherService {
                 }
                 telemetryRepository.save(record);
                 if (latestTelemetryCache != null && device.getRoomId() != null) {
-                    TelemetryResponse response = TelemetryResponse.builder()
-                            .id(record.getId())
-                            .timestamp(record.getTimestamp())
-                            .metadata(record.getMetadata())
-                            .acoustics(record.getAcoustics())
-                            .airQuality(record.getAirQuality())
-                            .environment(record.getEnvironment())
-                            .comfortScore(record.getComfortScore())
-                            .wifiRssi(record.getWifiRssi())
-                            .build();
-                    latestTelemetryCache.putRoomTelemetry(device.getRoomId(), response);
+                    java.util.Optional<TelemetryResponse> optLatest = latestTelemetryCache.getRoomTelemetry(device.getRoomId());
+                    boolean isNewerOrEqual = !isReplay && (optLatest.isEmpty() || optLatest.get().getTimestamp() == null || !timestamp.isBefore(optLatest.get().getTimestamp()));
+                    if (isNewerOrEqual) {
+                        TelemetryResponse response = TelemetryResponse.builder()
+                                .id(record.getId())
+                                .timestamp(record.getTimestamp())
+                                .metadata(record.getMetadata())
+                                .acoustics(record.getAcoustics())
+                                .airQuality(record.getAirQuality())
+                                .environment(record.getEnvironment())
+                                .comfortScore(record.getComfortScore())
+                                .wifiRssi(record.getWifiRssi())
+                                .build();
+                        latestTelemetryCache.putRoomTelemetry(device.getRoomId(), response);
+                    }
                 }
```
Và trong `toTelemetryData()` (`MqttMessageDispatcherService.java:370-375`):
```diff
             env = TelemetryPayload.EnvironmentData.builder()
                     .temperature(sanitized.getEnvironment().getTemperature())
                     .humidity(sanitized.getEnvironment().getHumidity())
                     .lux(sanitized.getEnvironment().getLux())
+                    .co2(sanitized.getEnvironment().getCo2())
                     .build();
```

#### 3.5. `src/main/java/com/example/AIoTLibTQB/service/ComfortScoreService.java`
```diff
@@ -141,7 +141,22 @@ public class ComfortScoreService {
         // Áp dụng Nguyên lý Thùng gỗ Liebig: non-linear gating
-        double bottleneckRatio = (weightedSum > 0.0) ? (minScore / weightedSum) : 0.0;
+        // Phòng đang tắt đèn do vắng người (sLight <= 40 nhưng yên tĩnh sAcoustic >= 75):
+        // không để chỉ số ánh sáng làm bottleneck giả kéo sập điểm tiện nghi nhiệt và khí.
+        double effectiveMinScore = minScore;
+        if (sLight != null && Double.compare(sLight, minScore) == 0 && sLight <= 40.0) {
+            boolean isQuietOrStandby = (sAcoustic != null && sAcoustic >= 75.0);
+            if (isQuietOrStandby) {
+                double coreMin = Double.MAX_VALUE;
+                if (sAcoustic != null) coreMin = Math.min(coreMin, sAcoustic);
+                if (sAir != null) coreMin = Math.min(coreMin, sAir);
+                if (sThermal != null) coreMin = Math.min(coreMin, sThermal);
+                if (coreMin < Double.MAX_VALUE) {
+                    effectiveMinScore = coreMin;
+                }
+            }
+        }
+        double bottleneckRatio = (weightedSum > 0.0) ? (effectiveMinScore / weightedSum) : 0.0;
```

---

## 4. Chuẩn Hóa Toán Học Âm Học IEC 61672-1 Trong `TelemetrySanitizerService.java`

### Vấn đề ở `c7ba3f3`
1. Tại `TelemetrySanitizerService.java:360-368`, hàm `NoiseSlidingWindow.computeMean()` đang tính **trung bình số học** (`sum / count`) các giá trị decibel. Theo vật lý âm học **IEC 61672-1**, mức áp suất âm tương đương $L_{\text{Aeq}}$ bắt buộc tính theo **trung bình năng lượng logarit**:
   $$L_{\text{Aeq}, T} = 10 \cdot \log_{10}\left(\frac{1}{N}\sum_{i=1}^{N} 10^{0.1 \cdot L_i}\right)$$
   *(Ví dụ: hai mẫu 40 dBA và 70 dBA nếu cộng trung bình số học ra 55 dBA, nhưng năng lượng âm thực tế tương đương ~67 dBA).*
2. Khi mạch **ESP32-S3 thật** chạy DSP I2S DMA 16 kHz và gửi sẵn `noise_avg` + `noise_peak` hợp lệ (nhánh `152-162`), nếu cho phép `noise_avg` đi qua `NoiseSlidingWindow` theo năng lượng (hoặc giữ nguyên `noise_peak` đo liên tục tại phần cứng) và đảm bảo `noisePeak >= noiseAvg` thì số liệu giữa mạch thật và simulator sẽ đồng nhất chuẩn mực.

### Cách sửa (`src/main/java/com/example/AIoTLibTQB/service/TelemetrySanitizerService.java`)
```diff
@@ -360,14 +360,21 @@ public class TelemetrySanitizerService {
         private double computeMean() {
-            double sum = 0.0;
+            if (samples.isEmpty()) {
+                return NOISE_MIN;
+            }
+            double energySum = 0.0;
             int count = 0;
             for (TimestampedValue s : samples) {
-                sum += s.value();
+                energySum += Math.pow(10.0, 0.1 * s.value());
                 count++;
             }
-            return count > 0 ? sum / count : 0.0;
+            double meanEnergy = energySum / count;
+            if (meanEnergy <= 0.0) {
+                return NOISE_MIN;
+            }
+            return 10.0 * Math.log10(meanEnergy);
         }
```
Và tại nhánh tương thích ngược `noise_avg` / `noise_peak` (`TelemetrySanitizerService.java:152-162`), bảo đảm kẹp `peak >= avg` nếu cả hai đều hợp lệ:
```java
        if (in != null && (in.getNoiseAvg() != null || in.getNoisePeak() != null)) {
            Double avg = sanitizeField(deviceId, "acoustics.noiseAvg", in.getNoiseAvg(), NOISE_MIN, NOISE_AVG_MAX, now, tracker);
            Double peak = sanitizePeakWithoutForwardFill(deviceId, "acoustics.noisePeak", in.getNoisePeak(), NOISE_MIN, NOISE_PEAK_MAX, tracker);
            if (avg == null && peak == null) {
                return null;
            }
            if (avg != null && peak != null && peak < avg) {
                peak = avg;
            }
            return AcousticMetrics.builder()
                    .noiseAvg(avg)
                    .noisePeak(peak)
                    .build();
        }
```

---

## 5. Sửa Lỗi Hiển Thị Badge Đỏ `"Đã khóa"` / `"Đã vô hiệu hóa"` Trên Toàn Bộ User UI

### Nguyên nhân gốc (khớp lỗi trên trang 48–53 của `AIoTLibTQB_Feature_Screenshots_Catalog.pdf`)
Trong Java DTO dùng kiểu nguyên thủy `boolean isActive;` kết hợp Lombok `@Data`, Lombok sinh getter là `isActive()`. Khi Jackson serialize qua JSON, Jackson tự cắt tiền tố `is` của kiểu `boolean` nên JSON trả về thành **`"active": true`** thay vì **`"isActive": true`**. Frontend Next.js đọc `user.isActive` (bị `undefined` → falsy) nên **mọi tài khoản kể cả `admin` đang đăng nhập đều bị tô badge đỏ "Đã khóa" / "Đã vô hiệu hóa"**.

### Cách sửa (3 file Response DTO)
Thêm `@JsonProperty("isActive")` cho các trường `boolean isActive`:

1. **`src/main/java/com/example/AIoTLibTQB/dto/response/UserResponse.java:19`**
```diff
+import com.fasterxml.jackson.annotation.JsonProperty;
...
+    @JsonProperty("isActive")
     boolean isActive;
```
2. **`src/main/java/com/example/AIoTLibTQB/dto/response/DeviceResponse.java:25`**
```diff
+import com.fasterxml.jackson.annotation.JsonProperty;
...
+    @JsonProperty("isActive")
     boolean isActive;
```
3. **`src/main/java/com/example/AIoTLibTQB/dto/response/DeviceRegistrationResponse.java:25`**
```diff
+import com.fasterxml.jackson.annotation.JsonProperty;
...
+    @JsonProperty("isActive")
     boolean isActive;
```

---

## 6. Checklist Kiểm Chứng Sau Khi Châu Áp Dụng

1. **Chạy Unit Test Backend & Simulator**:
   - `.\mvnw.cmd test` → Kiểm tra `TelemetrySanitizerServiceTest`, `MqttMessageDispatcherServiceTest`, `AlertServiceTest` đều xanh.
   - `cd tools/iot-simulator && npm test` → Kiểm tra simulator pass toàn bộ test.
2. **Dựng lại Docker Stack**:
   - `docker compose up -d --build`
3. **Kiểm tra 4 điểm sau khi hệ thống chạy**:
   - **API `/api/v1/users/my-info` & UI `/admin/users`**: JSON trả về có `"isActive": true`, badge người dùng hiện màu xanh **"Hoạt động"** thay vì **"Đã khóa"**.
   - **Simulator log**: Khi kích hoạt kịch bản ồn, console của `aiot_simulator` phải in được `[LED] Device [...] LED -> WARN_PULSE` / `CRITICAL_BLINK` (chứng minh lệnh `SET_LED_STATE` đã thông).
   - **Kết nối từ LAN cho mạch ESP32-S3**: Chạy `Test-NetConnection <IP_LAN_CUA_MAY> -Port 1883` từ máy khác trong cùng Wi-Fi báo `TcpTestSucceeded : True`.
   - **Dữ liệu ESP32-S3 thật (`Node_All_Sensors`)**: Sau khi nạp firmware đồng bộ, gói tin có `co2` và `is_replay: true` lưu được vào MongoDB `telemetry_records` mà không làm giật lùi timestamp trên Dashboard.
