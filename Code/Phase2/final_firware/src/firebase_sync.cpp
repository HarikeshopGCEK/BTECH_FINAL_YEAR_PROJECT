#include "firebase_sync.h"
#include "firebase_config.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

namespace
{
bool isPlaceholder(const char *val, const char *prefix)
{
    return val == nullptr || val[0] == '\0' || strncmp(val, prefix, strlen(prefix)) == 0;
}

void setJsonStr(JsonObject obj, const char *key, const char *value)
{
    obj[key]["stringValue"] = value ? value : "";
}

void setJsonDouble(JsonObject obj, const char *key, float value)
{
    obj[key]["doubleValue"] = isnan(value) || isinf(value) ? 0.0 : (double)value;
}

void setJsonInt(JsonObject obj, const char *key, int64_t value)
{
    obj[key]["integerValue"] = String((long long)value);
}

void setJsonBool(JsonObject obj, const char *key, bool value)
{
    obj[key]["booleanValue"] = value;
}

void setJsonTimestamp(JsonObject obj, const char *key, const String &isoUtc)
{
    obj[key]["timestampValue"] = isoUtc;
}
} // namespace

bool FirebaseSync::isConfigValid() const
{
    return !isPlaceholder(WIFI_SSID, "YOUR_") &&
           !isPlaceholder(FIREBASE_API_KEY, "YOUR_") &&
           !isPlaceholder(FIREBASE_PROJECT_ID, "YOUR_") &&
           !isPlaceholder(FIREBASE_DEVICE_PASSWORD, "CHANGE_ME");
}

bool FirebaseSync::isWifiConnected() const
{
    return WiFi.status() == WL_CONNECTED;
}

bool FirebaseSync::isTimeSynced() const
{
    return time(nullptr) > 1700000000L;
}

bool FirebaseSync::isAuthenticated() const
{
    return _idToken.length() > 0 && (int32_t)(_tokenExpiryMs - millis()) > 60000;
}

bool FirebaseSync::isReady() const
{
    return isConfigValid() && isWifiConnected() && isTimeSynced() && isAuthenticated();
}

void FirebaseSync::begin()
{
    if (!isConfigValid())
    {
        Serial.println("[FIREBASE] Placeholder credentials detected in include/firebase_config.h; cloud sync paused.");
        return;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    Serial.printf("[WIFI] Connecting to %s...\n", WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    _lastWifiAttemptMs = millis();
}

void FirebaseSync::maintain()
{
    if (!isConfigValid()) return;

    const uint32_t now = millis();
    if (!isWifiConnected())
    {
        if (now - _lastWifiAttemptMs >= WIFI_RETRY_INTERVAL_MS)
        {
            _lastWifiAttemptMs = now;
            Serial.println("[WIFI] Reconnecting...");
            WiFi.disconnect();
            WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
        }
        return;
    }

    if (!_ntpStarted)
    {
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        _ntpStarted = true;
        Serial.println("[NTP] Time sync requested.");
    }

    if (!isAuthenticated())
    {
        if (_refreshToken.length() > 0)
        {
            if (!refreshIdToken()) signInWithPassword();
        }
        else
        {
            signInWithPassword();
        }
    }
}

bool FirebaseSync::ensureReady()
{
    if (!isConfigValid()) return false;
    maintain();
    return isReady();
}

String FirebaseSync::currentUtcIso8601() const
{
    time_t now = time(nullptr);
    struct tm tmUtc{};
    gmtime_r(&now, &tmUtc);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmUtc);
    return String(buf);
}

String FirebaseSync::documentBaseUrl() const
{
    return String("https://firestore.googleapis.com/v1/projects/") +
           FIREBASE_PROJECT_ID + "/databases/(default)/documents";
}

bool FirebaseSync::signInWithPassword()
{
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    const String url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") +
                       FIREBASE_API_KEY;
    if (!http.begin(client, url))
    {
        _lastError = "Auth HTTP begin failed";
        return false;
    }
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(10000);

    JsonDocument req;
    req["email"] = FIREBASE_DEVICE_EMAIL;
    req["password"] = FIREBASE_DEVICE_PASSWORD;
    req["returnSecureToken"] = true;
    String payload;
    serializeJson(req, payload);

    const int code = http.POST(payload);
    const String resp = http.getString();
    http.end();

    if (code != 200)
    {
        _lastError = String("Auth failed HTTP ") + code + ": " + resp;
        Serial.printf("[FIREBASE] %s\n", _lastError.c_str());
        return false;
    }

    JsonDocument doc;
    if (deserializeJson(doc, resp) != DeserializationError::Ok)
    {
        _lastError = "Auth JSON parse error";
        return false;
    }

    _idToken = doc["idToken"].as<String>();
    _refreshToken = doc["refreshToken"].as<String>();
    _deviceUid = doc["localId"].as<String>();
    const uint32_t expiresSec = doc["expiresIn"] | 3600;
    _tokenExpiryMs = millis() + (expiresSec > 120 ? (expiresSec - 120) * 1000UL : 300000UL);
    _lastError = "";
    Serial.printf("[FIREBASE] Signed in (deviceUid=%s)\n", _deviceUid.c_str());
    return _idToken.length() > 0;
}

bool FirebaseSync::refreshIdToken()
{
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    const String url = String("https://securetoken.googleapis.com/v1/token?key=") + FIREBASE_API_KEY;
    if (!http.begin(client, url)) return false;
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    http.setTimeout(10000);

    const String payload = String("grant_type=refresh_token&refresh_token=") + _refreshToken;
    const int code = http.POST(payload);
    const String resp = http.getString();
    http.end();

    if (code != 200) return false;

    JsonDocument doc;
    if (deserializeJson(doc, resp) != DeserializationError::Ok) return false;
    _idToken = doc["id_token"].as<String>();
    _refreshToken = doc["refresh_token"].as<String>();
    const uint32_t expiresSec = doc["expires_in"] | 3600;
    _tokenExpiryMs = millis() + (expiresSec > 120 ? (expiresSec - 120) * 1000UL : 300000UL);
    return _idToken.length() > 0;
}

bool FirebaseSync::sendFirestoreRequest(const char *method, const String &url, const String &body)
{
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        WiFiClientSecure client;
        client.setInsecure();
        HTTPClient http;
        if (!http.begin(client, url))
        {
            _lastError = "Firestore HTTP begin failed";
            return false;
        }
        http.addHeader("Content-Type", "application/json");
        http.addHeader("Authorization", String("Bearer ") + _idToken);
        http.setTimeout(10000);

        const int code = http.sendRequest(method, body);
        const String resp = http.getString();
        http.end();

        if (code >= 200 && code < 300)
        {
            _lastError = "";
            return true;
        }

        if (code == 401 && attempt == 0)
        {
            if (!refreshIdToken()) signInWithPassword();
            continue;
        }

        _lastError = String("Firestore HTTP ") + code + ": " + resp;
        Serial.printf("[FIREBASE] %s\n", _lastError.c_str());
        return false;
    }
    return false;
}

bool FirebaseSync::patchDeviceSnapshot(const BmsSnapshot &snap)
{
    if (!ensureReady()) return false;

    JsonDocument doc;
    JsonObject fields = doc["fields"].to<JsonObject>();
    setJsonStr(fields, "name", snap.name);
    setJsonStr(fields, "chemistry", snap.chemistry);
    setJsonDouble(fields, "capacityAh", snap.capacityAh);
    setJsonStr(fields, "upsStatus", snap.upsStatus);
    setJsonStr(fields, "chargingState", snap.chargingState);
    setJsonInt(fields, "cycleAge", snap.cycleAge);
    setJsonBool(fields, "balancingActive", snap.balancingActive);
    setJsonTimestamp(fields, "updatedAt", currentUtcIso8601());

    JsonObject packFields = fields["pack"]["mapValue"]["fields"].to<JsonObject>();
    setJsonDouble(packFields, "voltageV", snap.packVoltageV);
    setJsonDouble(packFields, "currentA", snap.currentA);
    setJsonDouble(packFields, "powerW", snap.powerW);
    setJsonDouble(packFields, "avgTempC", snap.avgTempC);
    setJsonDouble(packFields, "socPct", snap.socPct);
    setJsonDouble(packFields, "sohPct", snap.sohPct);
    setJsonDouble(packFields, "rulCycles", snap.rulCycles);

    JsonArray cellValues = fields["cells"]["arrayValue"]["values"].to<JsonArray>();
    for (int i = 0; i < 3; ++i)
    {
        JsonObject cFields = cellValues.add<JsonObject>()["mapValue"]["fields"].to<JsonObject>();
        setJsonInt(cFields, "id", snap.cells[i].id);
        setJsonDouble(cFields, "voltageV", snap.cells[i].voltageV);
        setJsonDouble(cFields, "tempC", snap.cells[i].tempC);
        setJsonDouble(cFields, "socPct", snap.cells[i].socPct);
        setJsonDouble(cFields, "sohPct", snap.cells[i].sohPct);
        setJsonDouble(cFields, "rulCycles", snap.cells[i].rulCycles);
        setJsonStr(cFields, "status", snap.cells[i].status);
    }

    String body;
    serializeJson(doc, body);

    // Use updateMask so `ownerUid` and `deviceUid` remain untouched for firestore.rules.
    const String url = documentBaseUrl() + "/devices/" + snap.deviceId +
                       "?updateMask.fieldPaths=name"
                       "&updateMask.fieldPaths=chemistry"
                       "&updateMask.fieldPaths=capacityAh"
                       "&updateMask.fieldPaths=upsStatus"
                       "&updateMask.fieldPaths=chargingState"
                       "&updateMask.fieldPaths=cycleAge"
                       "&updateMask.fieldPaths=balancingActive"
                       "&updateMask.fieldPaths=pack"
                       "&updateMask.fieldPaths=cells"
                       "&updateMask.fieldPaths=updatedAt";
    return sendFirestoreRequest("PATCH", url, body);
}

bool FirebaseSync::postTelemetry(const BmsSnapshot &snap)
{
    if (!ensureReady()) return false;

    JsonDocument doc;
    JsonObject fields = doc["fields"].to<JsonObject>();
    setJsonDouble(fields, "packV", snap.packVoltageV);
    setJsonDouble(fields, "currentA", snap.currentA);
    setJsonDouble(fields, "powerW", snap.powerW);
    setJsonDouble(fields, "avgTempC", snap.avgTempC);
    setJsonDouble(fields, "socPct", snap.socPct);
    setJsonDouble(fields, "sohPct", snap.sohPct);
    setJsonTimestamp(fields, "timestamp", currentUtcIso8601());

    JsonArray cellV = fields["cellV"]["arrayValue"]["values"].to<JsonArray>();
    JsonArray cellT = fields["cellT"]["arrayValue"]["values"].to<JsonArray>();
    for (int i = 0; i < 3; ++i)
    {
        cellV.add<JsonObject>()["doubleValue"] = (double)snap.cells[i].voltageV;
        cellT.add<JsonObject>()["doubleValue"] = (double)snap.cells[i].tempC;
    }

    String body;
    serializeJson(doc, body);
    const String url = documentBaseUrl() + "/devices/" + snap.deviceId + "/telemetry";
    return sendFirestoreRequest("POST", url, body);
}

bool FirebaseSync::postCycle(const CycleSummary &cycle)
{
    if (!ensureReady()) return false;

    JsonDocument doc;
    JsonObject fields = doc["fields"].to<JsonObject>();
    setJsonInt(fields, "cycleAge", cycle.cycleAge);
    setJsonStr(fields, "type", cycle.type);
    setJsonInt(fields, "durationS", cycle.durationS);
    setJsonDouble(fields, "minV", cycle.minV);
    setJsonDouble(fields, "meanV", cycle.meanV);
    setJsonDouble(fields, "maxV", cycle.maxV);
    setJsonDouble(fields, "meanTempC", cycle.meanTempC);
    setJsonDouble(fields, "startSoc", cycle.startSoc);
    setJsonDouble(fields, "endSoc", cycle.endSoc);
    setJsonDouble(fields, "energyWh", cycle.energyWh);
    setJsonTimestamp(fields, "endedAt", currentUtcIso8601());

    JsonArray cellArr = fields["cells"]["arrayValue"]["values"].to<JsonArray>();
    for (int i = 0; i < 3; ++i)
    {
        JsonObject cFields = cellArr.add<JsonObject>()["mapValue"]["fields"].to<JsonObject>();
        setJsonDouble(cFields, "sohPct", cycle.cells[i].sohPct);
        setJsonDouble(cFields, "sohSmoothedPct", cycle.cells[i].sohSmoothedPct);
        setJsonDouble(cFields, "rulCycles", cycle.cells[i].rulCycles);
    }

    String body;
    serializeJson(doc, body);
    const String url = documentBaseUrl() + "/devices/" + BMS_DEVICE_ID + "/cycles";
    return sendFirestoreRequest("POST", url, body);
}

bool FirebaseSync::postAlert(const AlertEvent &alert)
{
    if (!ensureReady()) return false;

    JsonDocument doc;
    JsonObject fields = doc["fields"].to<JsonObject>();
    setJsonStr(fields, "title", alert.title.c_str());
    setJsonStr(fields, "description", alert.description.c_str());
    setJsonStr(fields, "severity", alert.severity);
    if (alert.cellIndex >= 1 && alert.cellIndex <= 3)
        setJsonInt(fields, "cellIndex", alert.cellIndex);
    else
        fields["cellIndex"]["nullValue"] = nullptr;
    setJsonBool(fields, "resolved", alert.resolved);
    setJsonTimestamp(fields, "createdAt", currentUtcIso8601());

    String body;
    serializeJson(doc, body);
    const String url = documentBaseUrl() + "/devices/" + BMS_DEVICE_ID + "/alerts";
    return sendFirestoreRequest("POST", url, body);
}
