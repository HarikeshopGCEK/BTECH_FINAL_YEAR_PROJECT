#pragma once

// =============================================================================
// Wi-Fi & Firebase Project Configuration
// Replace the placeholders before bench deployment. For local development,
// keep real credentials outside version control and later migrate them to Preferences.h.
// =============================================================================

#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

#define FIREBASE_API_KEY "YOUR_FIREBASE_API_KEY"
#define FIREBASE_PROJECT_ID "YOUR_FIREBASE_PROJECT_ID"

#define BMS_DEVICE_ID "ups-bms-01"
#define BMS_DEVICE_NAME "UPS SmartBMS-01"
#define BMS_CHEMISTRY "Li-ion 3S"
#define BMS_PACK_CAPACITY_AH 2.2f

#define FIREBASE_DEVICE_EMAIL "YOUR_DEVICE_EMAIL"
#define FIREBASE_DEVICE_PASSWORD "CHANGE_ME_DEVICE_PASSWORD"

// Sync cadences (keep >= 10s to stay well within Firestore free-tier quota)
#define LIVE_PATCH_INTERVAL_MS 10000UL
#define TELEMETRY_POST_INTERVAL_MS 20000UL
#define WIFI_RETRY_INTERVAL_MS 15000UL

// Optional AC/Mains presence sense GPIO (-1 = infer UPS state from current)
// Set to a valid input GPIO if you wire an optocoupler/divider to the AC charger.
#define AC_MAINS_SENSE_PIN -1
#define AC_MAINS_ACTIVE_LEVEL HIGH

// Alert thresholds for 3S Li-ion UPS
#define ALERT_CELL_TEMP_WARN_C 45.0f
#define ALERT_CELL_TEMP_CRIT_C 50.0f
#define ALERT_CELL_V_LOW_C 3.20f
#define ALERT_CELL_V_CRIT_C 3.00f
#define ALERT_CELL_V_HIGH_C 4.25f
#define ALERT_IMBALANCE_MV 50.0f
#define ALERT_OVER_CURRENT_A 3.0f
