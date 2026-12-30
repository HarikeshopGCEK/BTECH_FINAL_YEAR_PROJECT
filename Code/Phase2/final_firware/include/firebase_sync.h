#pragma once
#include <Arduino.h>
#include "bms_types.h"

class FirebaseSync
{
public:
    void begin();
    void maintain();

    bool isConfigValid() const;
    bool isWifiConnected() const;
    bool isTimeSynced() const;
    bool isAuthenticated() const;
    bool isReady() const;

    const String &deviceUid() const { return _deviceUid; }
    const String &lastError() const { return _lastError; }

    bool patchDeviceSnapshot(const BmsSnapshot &snap);
    bool postTelemetry(const BmsSnapshot &snap);
    bool postCycle(const CycleSummary &cycle);
    bool postAlert(const AlertEvent &alert);

private:
    String _idToken;
    String _refreshToken;
    String _deviceUid;
    String _lastError;
    uint32_t _tokenExpiryMs = 0;
    uint32_t _lastWifiAttemptMs = 0;
    bool _ntpStarted = false;

    bool ensureReady();
    bool signInWithPassword();
    bool refreshIdToken();
    bool sendFirestoreRequest(const char *method, const String &url, const String &body);
    String currentUtcIso8601() const;
    String documentBaseUrl() const;
};
