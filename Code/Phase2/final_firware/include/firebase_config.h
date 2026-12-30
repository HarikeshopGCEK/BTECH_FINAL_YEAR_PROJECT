#pragma once

// =============================================================================
// Wi-Fi & Firebase Project Configuration (Hardcoded for bench deployment)
// Replace placeholder strings below once your Firebase project is created.
// =============================================================================

#define WIFI_SSID "SREEHARI"
#define WIFI_PASSWORD "447643899"

// Firebase Project Settings -> General -> Web API Key & Project ID
#define FIREBASE_API_KEY "AIzaSyCg4xVs0iL5Vrf36e5HNPf5BFx-EMNy82Q"
#define FIREBASE_PROJECT_ID "smart-bms-e774d"

// Firestore document ID under `devices/{deviceId}` (must match Android Settings)
#define BMS_DEVICE_ID "ups-bms-01"
#define BMS_DEVICE_NAME "UPS SmartBMS-01"
#define BMS_CHEMISTRY "Li-ion 3S"
#define BMS_PACK_CAPACITY_AH 2.2f

// Dedicated Firebase Auth Email/Password user created for this ESP32-S3 device
// (its UID should match `deviceUid` on `devices/{deviceId}` for firestore.rules)
#define FIREBASE_DEVICE_EMAIL "device01@bms.local"
#define FIREBASE_DEVICE_PASSWORD "password1"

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
