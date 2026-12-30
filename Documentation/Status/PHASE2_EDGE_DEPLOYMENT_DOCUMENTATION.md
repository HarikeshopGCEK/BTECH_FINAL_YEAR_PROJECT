# Phase 2 Documentation — Model Conversion, Edge Deployment & Cloud Dashboard

**Project:** Edge AI Powered Smart Battery Management System (UPS BMS)  
**Target Hardware:** ESP32-S3 (`esp32-s3-devkitc-1`) + 3S Li-ion Pack + INA226 + 3× NTC Thermistors  
**Cloud & Client Stack:** Firebase Auth, Cloud Firestore, Flutter (`bms_app` — Android & Web)  
**Reference Phase 1 Doc:** [PROJECT_DOCUMENTATION.md](file:///d:/Desktop/BTECH_MAIN_PROJECT/Documentation/Status/PROJECT_DOCUMENTATION.md)

---

## 1. End-to-End System Architecture

```text
+-------------------------------------------------------------------+
|                        ESP32-S3 Edge AI BMS                       |
|  - 3S Tap ADCs (GPIO 4, 5, 6) -> Cell V1, V2, V3                  |
|  - 3x NTC ADCs (GPIO 1, 2, 7) -> Cell T1, T2, T3                  |
|  - INA226 I2C (GPIO 8/9, 0x40)-> Pack Current (A)                 |
|  - TFLite Micro INT8 MLP      -> Per-Cell SOC (10s window)        |
|  - Linear Models (C headers)  -> Per-Cell SOH & RUL (cycle-end)   |
+---------------------------------+---------------------------------+
                                  |
             Wi-Fi + NTP (UTC) + HTTPS REST (Bearer idToken)
                                  |
                                  v
+-------------------------------------------------------------------+
|                  Firebase Project (smart-bms-e774d)               |
|  - Firebase Auth (Email/Password): ownerUid + deviceUid           |
|  - Cloud Firestore:                                               |
|      devices/{deviceId}             (Live 10s PATCH snapshot)     |
|      devices/{deviceId}/telemetry   (20s time-series for charts)  |
|      devices/{deviceId}/cycles      (Cycle-end SOH/RUL/Wh logs)   |
|      devices/{deviceId}/alerts      (Edge-latched fault events)   |
+---------------------------------+---------------------------------+
                                  |
                 Real-time Firestore Snapshot Streams
                                  |
                                  v
+-------------------------------------------------------------------+
|              Flutter Dashboard (Dashboard_android_app)            |
|  - Android (`com.example.bms_app`) & Web Admin readiness          |
|  - Home, Battery Details (3S), Analytics, History, Alerts,        |
|    AI Prediction, Health Report, Settings (Demo Mode fallback)    |
+-------------------------------------------------------------------+
```

---

## 2. Model Finalization & Edge Export

Source notebook: [FINAL_SOC_SOH_RUL_NOTEBOOK.ipynb](file:///d:/Desktop/BTECH_MAIN_PROJECT/NASA%20Dataset/Model/Model%20finalisation%20and%20Conversion/FINAL_SOC_SOH_RUL_NOTEBOOK.ipynb)

### 2.1 SOC Model (INT8 TensorFlow Lite MLP)
* **Input representation:** 12-sample sliding window on a uniform **10-second grid** (2-minute history) with 3 features per timestep (`[voltage_V, current_A, temperature_C]`), flattened to 36 inputs.
* **Data hygiene:** Discharge cycles truncated at the first `SOC = 0` crossing (preventing post-discharge rest voltage recovery from polluting `SOC = 0` labels), evaluated using a **battery-level train/test split** (unseen held-out batteries).
* **Architecture & tuning:** Fine-tuned MLP (`Dense 64 -> 32 -> 1`, dropout `0.2 / 0.1`, Adam `lr = 0.001`, early stopping + `ReduceLROnPlateau`).
* **Unseen-battery performance:** MAE **4.65%**, RMSE **6.27%**, R² **0.95**.
* **Edge artifacts:**
  * Quantized model: [soc_mlp_int8.tflite](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/soc_mlp_int8.tflite)
  * Embedded C byte array: [soc_model_data.h](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/include/soc_model_data.h)
  * Feature normalization constants embedded in firmware:
    * `SOC_MEAN = {3.44248934f, -1.92143365f, 26.09765303f}`
    * `SOC_STD  = {0.25078645f,  0.87152689f, 12.97956772f}`

### 2.2 SOH & RUL Models (Exported Linear Regression Headers)
Because SOH and RUL run once per completed discharge cycle on ~700 cycle rows (13 NASA batteries starting at `SOH >= 0.9` and reaching `0.80` EOL), **Linear Regression** outperformed small MLPs and requires only a few multiply-adds with no TFLite runtime overhead.

Exported header: [linear_models.h](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/include/linear_models.h)

* **SOH (`SOH_N = 9`):**
  * Inputs: `max_voltage_V`, `min_voltage_V`, `mean_voltage_V`, `mean_current_A`, `mean_temperature_C`, `max_temperature_C`, `discharge_time_s`, `age`, `soh_prev`
  * Accuracy: R² ≈ **0.95** (one-step, re-anchored to measured capacity) / R² ≈ **0.74** (free-running without re-anchoring).
* **RUL (`RUL_N = 7`):**
  * Inputs: `age`, `soh_s` (rolling-5 smoothed SOH), `slope` (10-cycle SOH slope), `mean_temperature_C`, `mean_current_A`, `v_rel` (mean voltage minus early baseline), `min_voltage_V`
  * Accuracy: MAE ≈ **17–20 cycles** (80% of test predictions within ±26 cycles).

---

## 3. Phase 2 Bench Deployment Firmware (`Code/Phase2/model_deployment`)

Initial edge inference firmware is in [model_deployment/src/main.cpp](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/model_deployment/src/main.cpp) with [model_deployment/platformio.ini](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/model_deployment/platformio.ini).

### 3.1 Hardware Sensing & Calibration
* **Cell voltage dividers** (20-sample ADC average at 12-bit, `ADC_11db`):
  * Tap 1 (`GPIO 4`): `Cell 1 = tap1`
  * Tap 2 (`GPIO 5`): `Cell 2 = tap12 - tap1`
  * Tap 3 (`GPIO 6`): `Cell 3 = tap123 - tap12`
* **Cell temperatures** (10kΩ NTC divider, `B = 3950`, `NTC_SUPPLY_MV = 3300`):
  * Cell 1 (`GPIO 1`), Cell 2 (`GPIO 2`), Cell 3 (`GPIO 7`) using `analogReadMilliVolts`.
* **Pack current:** INA226 over I²C (`SDA = GPIO 8`, `SCL = GPIO 9`, address `0x40`, `0.100 Ω` shunt, `16`-sample averaging).

### 3.2 On-Device Per-Cell Inference
* Allocates a **48 KB** 16-byte-aligned tensor arena in ESP32-S3 internal RAM (`heap_caps_malloc(..., MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)`).
* Registers only required operators (`FullyConnected`, `Relu`, `Reshape`, `Quantize`, `Dequantize`) via `tflite::MicroMutableOpResolver<8>`.
* Maintains a shared 12-step circular window per cell (`socWindow[3][12]`) and runs `socInterpreter->Invoke()` independently for Cell 1, Cell 2, and Cell 3 every 10 seconds.
* Accumulates per-cell `CycleStats` between `START` and `STOP` (or automatic cut-off at `<= 3.0 V` for 3 consecutive readings) and executes `linear_predict()` for per-cell SOH and RUL.

### 3.3 PlatformIO / GCC 15 Build Fix (`fix_tflite_esp32.py`)
Under `platform = espressif32` (v9.0.0 / Arduino ESP32 4.0.0 / ESP-IDF 5.x + GCC 15.2.0), `tanakamasayuki/Arduino_TensorFlowLite_ESP32` failed to compile due to two upstream incompatibilities:
1. Bundled LCD/bus files (`src/bus/` and `src/screen/`) included legacy `"driver/i2s.h"`, which was removed in ESP-IDF 5.x.
2. Bundled `third_party/flatbuffers/stl_emulation.h` (line 386) assigned to `const` member `count_` inside `span::operator=`, which GCC 15 rejects under `-Wtemplate-body`.

**Resolution:** Added pre-build SCons script [fix_tflite_esp32.py](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/model_deployment/fix_tflite_esp32.py) (`extra_scripts = pre:fix_tflite_esp32.py`) to:
* Skip compiling `TensorFlowLite_ESP32/src/bus/` and `TensorFlowLite_ESP32/src/screen/` via `env.AddBuildMiddleware(...)`.
* Append `-Wno-template-body` to `CXXFLAGS` (C++ only).
* Fixed two `-Wformat=` `Serial.printf` warnings (`%lu` / `%ld`) in `main.cpp`.

---

## 4. Cloud-Connected UPS BMS Firmware (`Code/Phase2/final_firware`)

The production-structured firmware in `Code/Phase2/final_firware` extends the per-cell Edge AI BMS with Wi-Fi, NTP time sync, Firebase Authentication, Cloud Firestore REST synchronization, UPS state tracking, energy integration, and threshold alerting. *(OTA updates and `Preferences.h` Wi-Fi provisioning were intentionally deferred.)*

### 4.1 Firmware File Structure
* [platformio.ini](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/platformio.ini) — adds `bblanchon/ArduinoJson@^7.3.0` alongside `INA226` and `Arduino_TensorFlowLite_ESP32`, plus `pre:fix_tflite_esp32.py`.
* [fix_tflite_esp32.py](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/fix_tflite_esp32.py) — TFLite ESP32 build middleware & `-Wno-template-body` fix.
* [firebase_config.h](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/include/firebase_config.h) — Wi-Fi SSID/password, Firebase Web API key, Project ID (`smart-bms-e774d`), Device ID (`ups-bms-01`), ESP32 auth credentials (`device01@bms.local`), sync intervals, optional `AC_MAINS_SENSE_PIN`, and alert thresholds.
* [bms_types.h](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/include/bms_types.h) — `Sample`, `CycleStats`, `CellSnapshot`, `BmsSnapshot`, `CycleSummary`, `AlertEvent`.
* [firebase_sync.h](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/include/firebase_sync.h) & [firebase_sync.cpp](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/src/firebase_sync.cpp) — HTTPS REST client using `WiFiClientSecure`, `HTTPClient`, and `ArduinoJson` v7.
* [main.cpp](file:///d:/Desktop/BTECH_MAIN_PROJECT/Code/Phase2/final_firware/src/main.cpp) — sensor acquisition, Edge AI inference, UPS status derivation, alert latching, Firestore sync scheduling, and Serial CLI.

### 4.2 UPS & Telemetry Logic
* **Charging & UPS Status:**
  * `chargingState`: `"charging"` (`currentA > 0.05 A`), `"discharging"` (`currentA < -0.05 A`), or `"idle"` using signed `INA226_CURRENT_POLARITY`.
  * `upsStatus`: `"online"` or `"on_battery"` (reads `AC_MAINS_SENSE_PIN` when wired, or infers `"on_battery"` during discharge; bench-overridable via `UPS AUTO` / `UPS ONLINE` / `UPS BATTERY` serial commands).
* **SOC Warmup Fallback:** Uses a voltage-based OCV estimate during the first 2 minutes while the 12-sample TFLite window fills, then switches to TFLite Micro INT8 inference.
* **Cycle Energy Integration:** Integrates `packV * |currentA| * dt / 3600` (`Wh`) during active cycles for the History dashboard.
* **Hysteresis-Latched Alerts:** Emits Firestore alert documents only on state transitions for High Temperature (`>= 45 °C` / `>= 50 °C`), Low Cell Voltage (`<= 3.20 V` / `<= 3.00 V`), Over-Voltage (`>= 4.25 V`), Over-Current (`>= 3.0 A`), Cell Imbalance (`>= 50 mV`), UPS Mains Lost / Restored, and Cycle Logged.

### 4.3 Firestore REST Synchronization
* **Authentication:** Signs in via `identitytoolkit.googleapis.com` (`accounts:signInWithPassword`) and automatically refreshes tokens via `securetoken.googleapis.com` before 1-hour expiry or on `401`.
* **UTC Timestamps:** Syncs system clock via NTP (`pool.ntp.org`, `time.nist.gov`) so all documents carry valid ISO-8601 UTC `timestampValue` fields.
* **Write Cadence & Ownership Preservation:**
  * `PATCH devices/{deviceId}` every **10 s** using `updateMask.fieldPaths` (updates `name`, `chemistry`, `capacityAh`, `upsStatus`, `chargingState`, `cycleAge`, `balancingActive`, `pack`, `cells`, `updatedAt` without touching `ownerUid`/`deviceUid`).
  * `POST devices/{deviceId}/telemetry` every **20 s** (~4,320 writes/day, within Firestore free tier).
  * `POST devices/{deviceId}/cycles` on cycle completion (`runCycleModels()`).
  * `POST devices/{deviceId}/alerts` on threshold transitions.

---

## 5. Firebase Backend & Security Rules (`smart-bms-e774d`)

* **Project ID:** `smart-bms-e774d` (`projectNumber`: `193461205881`)
* **Authentication:** Email/Password provider separating:
  * **Owner user (`ownerUid`)**: Android / Web dashboard login.
  * **Device user (`deviceUid`)**: ESP32-S3 account (`device01@bms.local`).
* **Firestore Schema:**
  * `users/{userId}` — user profile (`email`, `name`, `role`).
  * `devices/{deviceId}` (`ups-bms-01`) — `ownerUid`, `deviceUid`, `name`, `chemistry`, `capacityAh`, `upsStatus`, `chargingState`, `cycleAge`, `balancingActive`, `pack{voltageV, currentA, powerW, avgTempC, socPct, sohPct, rulCycles}`, `cells[3]`, `updatedAt`.
  * `devices/{deviceId}/telemetry/{autoId}` — `packV`, `currentA`, `powerW`, `avgTempC`, `socPct`, `sohPct`, `cellV[3]`, `cellT[3]`, `timestamp`.
  * `devices/{deviceId}/cycles/{autoId}` — `cycleAge`, `type`, `durationS`, `minV`, `meanV`, `maxV`, `meanTempC`, `startSoc`, `endSoc`, `energyWh`, `cells[3]`, `endedAt`.
  * `devices/{deviceId}/alerts/{autoId}` — `title`, `description`, `severity`, `cellIndex`, `resolved`, `createdAt`.
* **Security Rules:** Defined in [firestore.rules](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/firestore.rules) — restricts reads/writes by `ownerUid` and `deviceUid`, validates telemetry types (`packV is number`, `timestamp is timestamp`), locks `ownerUid`/`deviceUid` against device tampering, and limits owner alert updates to `{resolved}`.

---

## 6. Mobile & Web Dashboard Integration (`Dashboard_android_app/bms_app`)

### 6.1 Dependencies & Platform Configuration
* [pubspec.yaml](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/pubspec.yaml): Added `firebase_core: ^3.12.1`, `firebase_auth: ^5.5.1`, and `cloud_firestore: ^5.6.5`.
* [AndroidManifest.xml](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/android/app/src/main/AndroidManifest.xml): Added `android.permission.INTERNET`.
* [firebase_options.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/firebase_options.dart): Populated `DefaultFirebaseOptions.android` (`com.example.bms_app`) and `DefaultFirebaseOptions.web` (`smart-bms-e774d`).
* [google-services.json](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/android/app/google-services.json): Added for Android app `com.example.bms_app`.

### 6.2 Models, Service & Provider
* [bms_models.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/models/bms_models.dart): `BmsDevice`, `BmsCell` (3S), `BmsTelemetryPoint`, `BmsCycle`, `BmsAlert`, `formatRelativeTime()`, plus 3S demo fallbacks.
* [firebase_bms_service.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/services/firebase_bms_service.dart): Email/Password Auth, user profile creation, and real-time Firestore streams (`watchDevice`, `watchTelemetry`, `watchCycles`, `watchAlerts`, `resolveAlert`, `markAllAlertsResolved`).
* [bms_provider.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/providers/bms_provider.dart): Manages auth session, persisted `activeDeviceId` (`ups-bms-01`), persisted `firebaseSyncEnabled` toggle, live Firestore subscriptions, and Demo Mode fallback.

### 6.3 Wired Screens
* [main.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/main.dart) & [splash_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/splash_screen.dart): Safe conditional Firebase initialization, `MultiProvider`, and auto-routing when already signed in.
* [login_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/login_screen.dart): Email/Password sign-in, account registration, password reset, and Demo Mode entry.
* [dashboard_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/dashboard_screen.dart): Live SOC/SOH/RUL card, Pack V/I/P/T stats, UPS/charging status, recent alerts, and History quick-action navigation.
* [battery_details_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/battery_details_screen.dart): Pack summary, dynamic per-cell cards (aligned to 3S), and balancing spread (`Δ mV`).
* [analytics_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/analytics_screen.dart): Period-filtered telemetry charts (`Voltage`, `Current`, `Temp`, `SOC`, `SOH`, `Power`) and cycle summary cards.
* [history_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/history_screen.dart): Grouped charge/discharge cycle logs with `All / Charging / Discharging` filtering.
* [alerts_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/alerts_screen.dart): Severity-filtered alerts with single-tap and bulk resolution.
* [ai_prediction_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/ai_prediction_screen.dart) & [battery_health_report_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/battery_health_report_screen.dart): Live SOH, RUL, weakest-cell monitoring, thermal risk, and health breakdown metrics.
* [settings_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/settings_screen.dart): Active user & connection badge, `Firestore Device ID` switcher, `Firebase Sync` toggle, and `Logout`. ([ota_screen.dart](file:///d:/Desktop/BTECH_MAIN_PROJECT/Dashboard_android_app/bms_app/lib/screens/ota_screen.dart) left untouched.)

---

## 7. Verification Status & Remaining Bench Steps

| Component | Verified | Remaining |
|---|---|---|
| Model Conversion (`FINAL_SOC_SOH_RUL_NOTEBOOK.ipynb`) | Exported `soc_mlp_int8.tflite`, `soc_model_data.h`, `linear_models.h` | Collect real variable-load hardware data for future fine-tuning |
| `Code/Phase2/model_deployment` | `fix_tflite_esp32.py` resolved `driver/i2s.h` & `-Wtemplate-body`; all `.cpp.o` compiled | Final archive/link & bench hardware run (re-calibrate Tap1/Tap3 ADCs & verify 10kΩ NTCs) |
| `Code/Phase2/final_firware` | Firmware & Firestore REST client implemented and configured for `smart-bms-e774d` | Run `pio run -t upload`, verify Wi-Fi + NTP + Firestore writes in Serial Monitor |
| Firebase Console (`smart-bms-e774d`) | Project, Web config, and Android `google-services.json` generated | Enable Email/Password Auth, add `device01@bms.local` + owner user, create `devices/ups-bms-01`, publish `firestore.rules` |
| Flutter App (`bms_app`) | `flutter pub get` succeeded; `flutter analyze lib` passed with 0 errors | Run `flutter run` on Android device & verify live updates; build separate Web Admin UI if needed |
