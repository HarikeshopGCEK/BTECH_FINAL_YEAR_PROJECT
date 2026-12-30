#include <Arduino.h>
#include <Wire.h>
#include <INA226.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "bms_types.h"
#include "firebase_config.h"
#include "firebase_sync.h"
#include "linear_models.h"
#include "soc_model_data.h"

// ============================================================
// ESP32-S3 EDGE AI UPS BMS + CLOUD FIRESTORE SYNC FIRMWARE
// ============================================================

// Cell tap ADC pins: B- -> B1, B- -> B2, B- -> B+
#define ONE_S_PIN 4
#define TWO_S_PIN 5
#define THREE_S_PIN 6

// NTC divider ADC pins
#define NTC_CELL1_PIN 1
#define NTC_CELL2_PIN 2
#define NTC_CELL3_PIN 7

// INA226 I2C
#define I2C_SDA_PIN 8
#define I2C_SCL_PIN 9
#define INA226_I2C_ADDR 0x40
#define INA226_SHUNT_OHMS 0.100f
#define INA226_MAX_CURRENT_A 0.800f
// Set to -1.0f if INA226 reads positive during discharge; +1.0f if it already reads negative.
#define INA226_CURRENT_POLARITY -1.0f

// Voltage tap quadratic calibration
#define TAP1_A -1.404856e-07f
#define TAP1_B 0.00189009f
#define TAP1_C -0.775924f
#define TAP2_A -2.672302e-07f
#define TAP2_B 0.00380713f
#define TAP2_C -1.370929f
#define TAP3_A -3.830651e-07f
#define TAP3_B 0.00550616f
#define TAP3_C -1.916985f

// NTC Steinhart-Hart Beta configuration
#define NTC_FIXED_OHMS 10000.0f
#define NTC_NOMINAL_OHMS 10000.0f
#define NTC_NOMINAL_TEMP_C 25.0f
#define NTC_BETA 3950.0f
#define NTC_SUPPLY_MV 3300.0f

#define ADC_SAMPLES 20
#define ADC_ATTEN_DB_11 ADC_11db

// SOC normalization from notebook A3 ([V, A, degC])
static const float SOC_MEAN[3] = {3.44248934f, -1.92143365f, 26.09765303f};
static const float SOC_STD[3] = {0.25078645f, 0.87152689f, 12.97956772f};
static const bool SOC_NORMALIZATION_CONFIGURED = true;

static constexpr uint8_t SOC_WINDOW = 12;
static constexpr uint32_t SOC_SAMPLE_INTERVAL_MS = 10000;

// Per-cell SOH/RUL lifecycle state
static uint32_t cycleAge = 0;
static float sohPrevious[3] = {1.0f, 1.0f, 1.0f};
static float earlyVoltageBaseline[3] = {NAN, NAN, NAN};
static float sohHistory[3][5] = {{1, 1, 1, 1, 1}, {1, 1, 1, 1, 1}, {1, 1, 1, 1, 1}};
static uint8_t sohHistoryCount[3] = {0, 0, 0};
static float sohAtTenCyclesAgo[3] = {NAN, NAN, NAN};

// Latest per-cell estimates published to Firestore
static float latestCellSocPct[3] = {75.0f, 75.0f, 75.0f};
static float latestCellSohPct[3] = {100.0f, 100.0f, 100.0f};
static float latestCellRulCycles[3] = {500.0f, 500.0f, 500.0f};

INA226 ina(INA226_I2C_ADDR);
bool inaReady = false;
FirebaseSync firebaseSync;

Sample socWindow[3][SOC_WINDOW];
uint8_t socCount = 0;
uint8_t socWriteIndex = 0;
uint32_t lastSocSampleMs = 0;
uint32_t lastLivePatchMs = 0;
uint32_t lastTelemetryPostMs = 0;

CycleStats cycleStats[3];
uint32_t cycleStartMs = 0;
uint32_t lastEnergySampleMs = 0;
float cycleEnergyWh = 0.0f;
float cycleStartSoc = 100.0f;
bool cycleActive = false;
uint8_t lowVoltageCount = 0;
String serialBuffer;

enum UpsMode
{
    UPS_AUTO,
    UPS_FORCE_ONLINE,
    UPS_FORCE_ON_BATTERY
};
UpsMode upsMode = UPS_AUTO;

// Alert edge latches (prevent flooding Firestore on every 10s loop)
bool alertTempActive[3] = {false, false, false};
bool alertLowVActive[3] = {false, false, false};
bool alertHighVActive[3] = {false, false, false};
bool alertImbalanceActive = false;
bool alertOverCurrentActive = false;
bool prevOnBattery = false;
bool upsStateInitialized = false;

#if __has_include("tensorflow/lite/micro/micro_interpreter.h")
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_error_reporter.h"
#include "tensorflow/lite/schema/schema_generated.h"
#else
#error "TensorFlow Lite Micro headers not found. Check platformio.ini lib_deps."
#endif

constexpr int kTensorArenaSize = 48 * 1024;
uint8_t *tensorArenaRaw = nullptr;
uint8_t *tensorArena = nullptr;
const tflite::Model *socModel = nullptr;
tflite::MicroInterpreter *socInterpreter = nullptr;
TfLiteTensor *socInput = nullptr;
TfLiteTensor *socOutput = nullptr;
bool socModelReady = false;
tflite::MicroMutableOpResolver<8> resolver;
tflite::MicroErrorReporter socErrorReporter;

uint16_t adcAveraged(uint8_t pin)
{
    uint32_t sum = 0;
    for (uint8_t i = 0; i < ADC_SAMPLES; ++i)
    {
        sum += analogRead(pin);
        delayMicroseconds(200);
    }
    return sum / ADC_SAMPLES;
}

float tap1Voltage(uint16_t raw) { return TAP1_A * raw * raw + TAP1_B * raw + TAP1_C; }
float tap2Voltage(uint16_t raw) { return TAP2_A * raw * raw + TAP2_B * raw + TAP2_C; }
float tap3Voltage(uint16_t raw) { return TAP3_A * raw * raw + TAP3_B * raw + TAP3_C; }

float ntcTemperatureC(uint8_t pin)
{
    uint32_t mvSum = 0;
    for (uint8_t i = 0; i < ADC_SAMPLES; ++i)
    {
        mvSum += analogReadMilliVolts(pin);
        delayMicroseconds(200);
    }
    const float mv = mvSum / (float)ADC_SAMPLES;
    if (mv <= 0 || mv >= NTC_SUPPLY_MV)
        return NAN;
    const float rNtc = NTC_FIXED_OHMS * mv / (NTC_SUPPLY_MV - mv);
    const float kelvin = 1.0f / (1.0f / (NTC_NOMINAL_TEMP_C + 273.15f) + logf(rNtc / NTC_NOMINAL_OHMS) / NTC_BETA);
    return kelvin - 273.15f;
}

bool initINA226()
{
    if (!ina.begin())
        return false;
    float maxCurrent = INA226_MAX_CURRENT_A;
    if (maxCurrent * INA226_SHUNT_OHMS > 0.0819f)
        maxCurrent = 0.080f / INA226_SHUNT_OHMS;
    if (ina.setMaxCurrentShunt(maxCurrent, INA226_SHUNT_OHMS) != INA226_ERR_NONE)
        return false;
    ina.setAverage(INA226_16_SAMPLES);
    ina.setBusVoltageConversionTime(INA226_1100_us);
    ina.setShuntVoltageConversionTime(INA226_1100_us);
    ina.setModeShuntBusContinuous();
    return true;
}

bool initSocModel()
{
    Serial.println("[SOC] Initializing TensorFlow Lite...");
    if (tensorArena == nullptr)
    {
        tensorArenaRaw = (uint8_t *)heap_caps_malloc(
            kTensorArenaSize + 16,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (tensorArenaRaw == nullptr)
        {
            Serial.println("[SOC] ERROR: Tensor arena allocation failed.");
            return false;
        }
        uintptr_t alignedAddress = ((uintptr_t)tensorArenaRaw + 15U) & ~((uintptr_t)15U);
        tensorArena = (uint8_t *)alignedAddress;
    }

    resolver.AddFullyConnected();
    resolver.AddRelu();
    resolver.AddReshape();
    resolver.AddQuantize();
    resolver.AddDequantize();

    socModel = tflite::GetModel(soc_model_data);
    if (socModel == nullptr)
    {
        Serial.println("[SOC] ERROR: Model loading failed.");
        return false;
    }

    static tflite::MicroInterpreter staticInterpreter(
        socModel, resolver, tensorArena, kTensorArenaSize,
        &socErrorReporter, nullptr, nullptr);
    socInterpreter = &staticInterpreter;

    if (socInterpreter->AllocateTensors() != kTfLiteOk)
    {
        Serial.println("[SOC] ERROR: AllocateTensors failed.");
        return false;
    }

    socInput = socInterpreter->input(0);
    socOutput = socInterpreter->output(0);
    if (socInput == nullptr || socOutput == nullptr ||
        socInput->bytes != 36 || socOutput->bytes < 1 ||
        socInput->type != kTfLiteInt8 || socOutput->type != kTfLiteInt8)
    {
        Serial.println("[SOC] ERROR: Unexpected model tensors.");
        return false;
    }

    Serial.println("[SOC] Model initialized successfully!");
    return true;
}

Sample readSensors()
{
    const float tap1 = tap1Voltage(adcAveraged(ONE_S_PIN));
    const float tap12 = tap2Voltage(adcAveraged(TWO_S_PIN));
    const float tap123 = tap3Voltage(adcAveraged(THREE_S_PIN));

    Sample s{};
    s.cellV[0] = fmaxf(tap1, 0.0f);
    s.cellV[1] = fmaxf(tap12 - tap1, 0.0f);
    s.cellV[2] = fmaxf(tap123 - tap12, 0.0f);
    s.packV = s.cellV[0] + s.cellV[1] + s.cellV[2];

    s.currentA = 0.0f;
    if (inaReady && ina.isConnected())
        s.currentA = (ina.getCurrent_mA() / 1000.0f) * INA226_CURRENT_POLARITY;
    else
        inaReady = false;

    s.tempC[0] = ntcTemperatureC(NTC_CELL1_PIN);
    s.tempC[1] = ntcTemperatureC(NTC_CELL2_PIN);
    s.tempC[2] = ntcTemperatureC(NTC_CELL3_PIN);
    for (int c = 0; c < 3; ++c)
    {
        if (!isfinite(s.tempC[c]))
            s.tempC[c] = 25.0f;
    }
    return s;
}

void pushSocSample(const Sample &s)
{
    for (int c = 0; c < 3; ++c)
        socWindow[c][socWriteIndex] = s;
    socWriteIndex = (socWriteIndex + 1) % SOC_WINDOW;
    if (socCount < SOC_WINDOW)
        ++socCount;
}

bool runSocInference(uint8_t cell, float &prediction)
{
    if (cell >= 3 || !socModelReady || socCount < SOC_WINDOW || !SOC_NORMALIZATION_CONFIGURED)
        return false;

    for (uint8_t i = 0; i < SOC_WINDOW; ++i)
    {
        const uint8_t idx = (socWriteIndex + i) % SOC_WINDOW;
        const Sample &sample = socWindow[cell][idx];
        const float raw[3] = {sample.cellV[cell], sample.currentA, sample.tempC[cell]};
        for (uint8_t j = 0; j < 3; ++j)
        {
            const float normalized = (raw[j] - SOC_MEAN[j]) / SOC_STD[j];
            const int32_t q = (int32_t)lroundf(normalized / socInput->params.scale) + socInput->params.zero_point;
            socInput->data.int8[i * 3 + j] = (int8_t)constrain(q, -128, 127);
        }
    }
    if (socInterpreter->Invoke() != kTfLiteOk)
        return false;
    const float rawPred = (socOutput->data.int8[0] - socOutput->params.zero_point) * socOutput->params.scale;
    prediction = constrain(rawPred, 0.0f, 100.0f);
    return true;
}

void updateSocEstimates(const Sample &s)
{
    for (uint8_t c = 0; c < 3; ++c)
    {
        float soc = 0.0f;
        if (runSocInference(c, soc))
        {
            latestCellSocPct[c] = soc;
        }
        else
        {
            // Fallback OCV estimate while the 12-sample (2-min) window fills up
            latestCellSocPct[c] = constrain(((s.cellV[c] - 3.0f) / 1.2f) * 100.0f, 0.0f, 100.0f);
        }
    }
}

const char *deriveCellStatus(float voltageV, float tempC)
{
    if (tempC >= ALERT_CELL_TEMP_CRIT_C || voltageV <= ALERT_CELL_V_CRIT_C || voltageV >= ALERT_CELL_V_HIGH_C)
        return "Critical";
    if (tempC >= ALERT_CELL_TEMP_WARN_C || voltageV <= ALERT_CELL_V_LOW_C)
        return "Warning";
    return "Normal";
}

const char *deriveChargingState(float currentA)
{
    if (currentA > 0.05f)
        return "charging";
    if (currentA < -0.05f)
        return "discharging";
    return "idle";
}

const char *deriveUpsStatus(const char *chargingState)
{
    if (upsMode == UPS_FORCE_ONLINE)
        return "online";
    if (upsMode == UPS_FORCE_ON_BATTERY)
        return "on_battery";
    if (AC_MAINS_SENSE_PIN >= 0)
        return (digitalRead(AC_MAINS_SENSE_PIN) == AC_MAINS_ACTIVE_LEVEL) ? "online" : "on_battery";
    return (strcmp(chargingState, "discharging") == 0) ? "on_battery" : "online";
}

float meanPackSoc()
{
    return (latestCellSocPct[0] + latestCellSocPct[1] + latestCellSocPct[2]) / 3.0f;
}

BmsSnapshot buildSnapshot(const Sample &s)
{
    BmsSnapshot snap{};
    snap.deviceId = BMS_DEVICE_ID;
    snap.name = BMS_DEVICE_NAME;
    snap.chemistry = BMS_CHEMISTRY;
    snap.capacityAh = BMS_PACK_CAPACITY_AH;
    snap.chargingState = deriveChargingState(s.currentA);
    snap.upsStatus = deriveUpsStatus(snap.chargingState);
    snap.cycleAge = cycleAge;
    snap.packVoltageV = s.packV;
    snap.currentA = s.currentA;
    snap.powerW = s.packV * fabsf(s.currentA);
    snap.avgTempC = (s.tempC[0] + s.tempC[1] + s.tempC[2]) / 3.0f;
    snap.socPct = meanPackSoc();
    snap.sohPct = (latestCellSohPct[0] + latestCellSohPct[1] + latestCellSohPct[2]) / 3.0f;
    snap.rulCycles = fminf(latestCellRulCycles[0], fminf(latestCellRulCycles[1], latestCellRulCycles[2]));

    float minV = s.cellV[0], maxV = s.cellV[0];
    for (int c = 0; c < 3; ++c)
    {
        minV = fminf(minV, s.cellV[c]);
        maxV = fmaxf(maxV, s.cellV[c]);
        snap.cells[c].id = c + 1;
        snap.cells[c].voltageV = s.cellV[c];
        snap.cells[c].tempC = s.tempC[c];
        snap.cells[c].socPct = latestCellSocPct[c];
        snap.cells[c].sohPct = latestCellSohPct[c];
        snap.cells[c].rulCycles = latestCellRulCycles[c];
        snap.cells[c].status = deriveCellStatus(s.cellV[c], s.tempC[c]);
    }
    const float spreadMv = (maxV - minV) * 1000.0f;
    snap.balancingActive = (spreadMv > 30.0f) && (strcmp(snap.chargingState, "charging") == 0 || s.packV > 11.4f);
    return snap;
}

void emitAlert(const String &title, const String &desc, const char *severity, int cellIndex = 0, bool resolved = false)
{
    Serial.printf("[ALERT][%s] %s: %s\n", severity, title.c_str(), desc.c_str());
    AlertEvent ev{title, desc, severity, cellIndex, resolved};
    firebaseSync.postAlert(ev);
}

void checkAndPublishAlerts(const Sample &s, const BmsSnapshot &snap)
{
    const bool onBattery = (strcmp(snap.upsStatus, "on_battery") == 0);
    if (!upsStateInitialized)
    {
        upsStateInitialized = true;
        prevOnBattery = onBattery;
    }
    else if (onBattery != prevOnBattery)
    {
        prevOnBattery = onBattery;
        if (onBattery)
        {
            emitAlert("UPS On Battery", "Mains power lost — load running on 3S battery backup.", "warning");
        }
        else
        {
            emitAlert("UPS Mains Restored", "AC mains restored — UPS back online.", "info", 0, true);
        }
    }

    for (int c = 0; c < 3; ++c)
    {
        if (s.tempC[c] >= ALERT_CELL_TEMP_WARN_C && !alertTempActive[c])
        {
            alertTempActive[c] = true;
            const char *sev = (s.tempC[c] >= ALERT_CELL_TEMP_CRIT_C) ? "critical" : "warning";
            emitAlert("High Temperature",
                      String("Cell ") + (c + 1) + " temperature reached " + String(s.tempC[c], 1) + " C",
                      sev, c + 1);
        }
        else if (s.tempC[c] < ALERT_CELL_TEMP_WARN_C - 2.0f)
        {
            alertTempActive[c] = false;
        }

        if (s.cellV[c] <= ALERT_CELL_V_LOW_C && !alertLowVActive[c])
        {
            alertLowVActive[c] = true;
            const char *sev = (s.cellV[c] <= ALERT_CELL_V_CRIT_C) ? "critical" : "warning";
            emitAlert("Low Cell Voltage",
                      String("Cell ") + (c + 1) + " dropped to " + String(s.cellV[c], 2) + " V",
                      sev, c + 1);
        }
        else if (s.cellV[c] > ALERT_CELL_V_LOW_C + 0.10f)
        {
            alertLowVActive[c] = false;
        }

        if (s.cellV[c] >= ALERT_CELL_V_HIGH_C && !alertHighVActive[c])
        {
            alertHighVActive[c] = true;
            emitAlert("Over Voltage",
                      String("Cell ") + (c + 1) + " exceeded " + String(s.cellV[c], 2) + " V",
                      "critical", c + 1);
        }
        else if (s.cellV[c] < ALERT_CELL_V_HIGH_C - 0.05f)
        {
            alertHighVActive[c] = false;
        }
    }

    const float minV = fminf(s.cellV[0], fminf(s.cellV[1], s.cellV[2]));
    const float maxV = fmaxf(s.cellV[0], fmaxf(s.cellV[1], s.cellV[2]));
    const float spreadMv = (maxV - minV) * 1000.0f;
    if (spreadMv >= ALERT_IMBALANCE_MV && !alertImbalanceActive)
    {
        alertImbalanceActive = true;
        emitAlert("Cell Imbalance",
                  String("Voltage difference between cells reached ") + String(spreadMv, 0) + " mV",
                  "info");
    }
    else if (spreadMv < ALERT_IMBALANCE_MV - 15.0f)
    {
        alertImbalanceActive = false;
    }

    if (fabsf(s.currentA) >= ALERT_OVER_CURRENT_A && !alertOverCurrentActive)
    {
        alertOverCurrentActive = true;
        emitAlert("Over Current",
                  String("Pack current reached ") + String(fabsf(s.currentA), 2) + " A",
                  "critical");
    }
    else if (fabsf(s.currentA) < ALERT_OVER_CURRENT_A - 0.3f)
    {
        alertOverCurrentActive = false;
    }
}

void addToCycleStats(const Sample &s)
{
    if (!cycleActive)
        return;

    const uint32_t now = millis();
    if (lastEnergySampleMs != 0 && now > lastEnergySampleMs)
    {
        const float dtHours = (now - lastEnergySampleMs) / 3600000.0f;
        cycleEnergyWh += s.packV * fabsf(s.currentA) * dtHours;
    }
    lastEnergySampleMs = now;

    for (int c = 0; c < 3; ++c)
    {
        CycleStats &st = cycleStats[c];
        st.maxV = fmaxf(st.maxV, s.cellV[c]);
        st.minV = fminf(st.minV, s.cellV[c]);
        st.sumV += s.cellV[c];
        st.sumCurrent += s.currentA;
        st.sumTemp += s.tempC[c];
        st.maxTemp = fmaxf(st.maxTemp, s.tempC[c]);
        st.samples++;
    }
}

void runCycleModels()
{
    if (!cycleActive)
    {
        Serial.println("[CYCLE] No cycle running. Type START first.");
        return;
    }
    const uint32_t durationS = (millis() - cycleStartMs) / 1000UL;
    CycleSummary summary{};
    summary.cycleAge = cycleAge;
    summary.durationS = durationS;
    summary.startSoc = cycleStartSoc;
    summary.endSoc = meanPackSoc();
    summary.energyWh = cycleEnergyWh;

    float packMinV = 1e6f, packMaxV = -1e6f, sumMeanV = 0.0f, sumMeanT = 0.0f, sumMeanI = 0.0f;
    uint8_t validCells = 0;

    Serial.println("\n========== PER-CELL EDGE AI CYCLE INFERENCE ==========");
    for (uint8_t c = 0; c < 3; ++c)
    {
        CycleStats &st = cycleStats[c];
        if (st.samples < 3)
        {
            Serial.printf("Cell %u: insufficient samples; SOH/RUL skipped.\n", c + 1);
            summary.cells[c].sohPct = latestCellSohPct[c];
            summary.cells[c].sohSmoothedPct = latestCellSohPct[c];
            summary.cells[c].rulCycles = latestCellRulCycles[c];
            continue;
        }
        const float n = (float)st.samples;
        const float meanV = st.sumV / n;
        const float meanI = st.sumCurrent / n;
        const float meanT = st.sumTemp / n;

        const float sohX[9] = {st.maxV, st.minV, meanV, meanI, meanT, st.maxTemp,
                               (float)durationS, (float)cycleAge, sohPrevious[c]};
        const float sohRaw = linear_predict(SOH_COEF, SOH_INTERCEPT, sohX, SOH_N);
        const float sohPred = constrain(sohRaw, 0.0f, 1.2f);
        sohPrevious[c] = sohPred;

        if (sohHistoryCount[c] < 5)
            sohHistory[c][sohHistoryCount[c]++] = sohPred;
        else
        {
            for (int k = 0; k < 4; ++k)
                sohHistory[c][k] = sohHistory[c][k + 1];
            sohHistory[c][4] = sohPred;
        }
        float sohSmoothed = 0;
        for (uint8_t k = 0; k < sohHistoryCount[c]; ++k)
            sohSmoothed += sohHistory[c][k];
        sohSmoothed /= sohHistoryCount[c];

        float slope = 0.0f;
        if (cycleAge >= 10 && isfinite(sohAtTenCyclesAgo[c]))
            slope = (sohSmoothed - sohAtTenCyclesAgo[c]) / 10.0f;
        if (cycleAge % 10 == 0)
            sohAtTenCyclesAgo[c] = sohSmoothed;
        if (!isfinite(earlyVoltageBaseline[c]))
            earlyVoltageBaseline[c] = meanV;
        const float vRel = meanV - earlyVoltageBaseline[c];
        const float rulX[7] = {(float)cycleAge, sohSmoothed, slope, meanT, meanI, vRel, st.minV};
        const float rulRaw = linear_predict(RUL_COEF, RUL_INTERCEPT, rulX, RUL_N);
        const float rulClipped = fmaxf(rulRaw, 0.0f);

        latestCellSohPct[c] = sohPred * 100.0f;
        latestCellRulCycles[c] = rulClipped;

        summary.cells[c].sohPct = sohPred * 100.0f;
        summary.cells[c].sohSmoothedPct = sohSmoothed * 100.0f;
        summary.cells[c].rulCycles = rulClipped;

        packMinV = fminf(packMinV, st.minV);
        packMaxV = fmaxf(packMaxV, st.maxV);
        sumMeanV += meanV;
        sumMeanT += meanT;
        sumMeanI += meanI;
        validCells++;

        Serial.printf("\n[CELL %u] SOH=%.2f%% (smoothed %.2f%%) | RUL=%.1f cycles\n",
                      c + 1, latestCellSohPct[c], sohSmoothed * 100.0f, rulClipped);
    }
    Serial.println("======================================================\n");

    if (validCells > 0)
    {
        summary.minV = packMinV;
        summary.maxV = packMaxV;
        summary.meanV = sumMeanV / validCells;
        summary.meanTempC = sumMeanT / validCells;
        summary.type = ((sumMeanI / validCells) > 0.05f) ? "Charging" : "Discharging";
        firebaseSync.postCycle(summary);

        const float avgSoh = (latestCellSohPct[0] + latestCellSohPct[1] + latestCellSohPct[2]) / 3.0f;
        const float minRul = fminf(latestCellRulCycles[0], fminf(latestCellRulCycles[1], latestCellRulCycles[2]));
        emitAlert("Cycle Logged",
                  String("Cycle #") + cycleAge + " completed — SOH " + String(avgSoh, 1) +
                      "%, RUL ~" + String(minRul, 0) + " cycles",
                  "success", 0, true);
    }

    cycleAge++;
    cycleActive = false;

    const Sample s = readSensors();
    const BmsSnapshot snap = buildSnapshot(s);
    firebaseSync.patchDeviceSnapshot(snap);
}

void startCycle()
{
    if (cycleActive)
    {
        Serial.println("[CYCLE] Already running. Type STOP first.");
        return;
    }
    for (int c = 0; c < 3; ++c)
        cycleStats[c] = CycleStats();
    cycleStartMs = millis();
    lastEnergySampleMs = cycleStartMs;
    cycleEnergyWh = 0.0f;
    cycleStartSoc = meanPackSoc();
    cycleActive = true;
    lowVoltageCount = 0;
    Serial.printf("[CYCLE] STARTED (cycle age %lu).\n", (unsigned long)cycleAge);
}

void printHelp()
{
    Serial.println("\n--- EDGE AI UPS BMS COMMANDS ---");
    Serial.println("HELP, INFO, SAMPLE, SOC, START, STOP, STATUS, SYNC");
    Serial.println("UPS AUTO | UPS ONLINE | UPS BATTERY");
    Serial.println("SETAGE n       - set common cycle age");
    Serial.println("SETSOH x       - set previous SOH for ALL cells (e.g. 0.96)");
    Serial.println("SETSOH1/2/3 x  - set previous SOH for an individual cell");
    Serial.println("RESET          - clear SOC window and cycle statistics");
    Serial.println("--------------------------------\n");
}

void printInfo()
{
    Serial.printf("INA226: %s | SOC model: %s | SOC window: %u/12\n",
                  inaReady ? "READY" : "NOT DETECTED", socModelReady ? "READY" : "FAILED", socCount);
    Serial.printf("WiFi: %s | NTP: %s | Firebase: %s (uid=%s)\n",
                  firebaseSync.isWifiConnected() ? "CONNECTED" : "DISCONNECTED",
                  firebaseSync.isTimeSynced() ? "SYNCED" : "WAITING",
                  firebaseSync.isReady() ? "READY" : "NOT READY",
                  firebaseSync.deviceUid().length() ? firebaseSync.deviceUid().c_str() : "-");
    if (firebaseSync.lastError().length())
        Serial.printf("Last Firebase error: %s\n", firebaseSync.lastError().c_str());
    Serial.printf("Cycle age: %lu | SOH priors: C1=%.3f C2=%.3f C3=%.3f\n",
                  (unsigned long)cycleAge, sohPrevious[0], sohPrevious[1], sohPrevious[2]);
}

void printSample(const Sample &s)
{
    Serial.printf("C1 %.3fV %.1fC | C2 %.3fV %.1fC | C3 %.3fV %.1fC | PACK %.3fV | I %.3fA\n",
                  s.cellV[0], s.tempC[0], s.cellV[1], s.tempC[1], s.cellV[2], s.tempC[2], s.packV, s.currentA);
}

void printAllSoc()
{
    for (uint8_t c = 0; c < 3; ++c)
    {
        Serial.printf("[AI SOC] Cell %u: %.2f %% (%s)\n",
                      c + 1, latestCellSocPct[c],
                      (socModelReady && socCount >= SOC_WINDOW) ? "TFLite" : "OCV warmup");
    }
}

void processCommand(String cmd)
{
    cmd.trim();
    String upper = cmd;
    upper.toUpperCase();

    if (upper == "HELP" || upper == "?")
        printHelp();
    else if (upper == "INFO")
        printInfo();
    else if (upper == "RESET")
    {
        socCount = socWriteIndex = 0;
        cycleActive = false;
        cycleEnergyWh = 0.0f;
        for (int c = 0; c < 3; ++c)
            cycleStats[c] = CycleStats();
        Serial.println("[CMD] SOC windows and cycle statistics cleared.");
    }
    else if (upper == "SAMPLE")
    {
        Sample s = readSensors();
        pushSocSample(s);
        addToCycleStats(s);
        updateSocEstimates(s);
        printSample(s);
    }
    else if (upper == "SOC")
        printAllSoc();
    else if (upper == "START")
        startCycle();
    else if (upper == "STOP" || upper == "ENDCYCLE")
        runCycleModels();
    else if (upper == "STATUS")
        Serial.printf("[CYCLE] %s | %lu s | age %lu | energy %.2f Wh\n",
                      cycleActive ? "RUNNING" : "IDLE",
                      cycleActive ? (unsigned long)((millis() - cycleStartMs) / 1000UL) : 0UL,
                      (unsigned long)cycleAge, cycleEnergyWh);
    else if (upper == "SYNC")
    {
        Sample s = readSensors();
        updateSocEstimates(s);
        BmsSnapshot snap = buildSnapshot(s);
        bool okLive = firebaseSync.patchDeviceSnapshot(snap);
        bool okTel = firebaseSync.postTelemetry(snap);
        Serial.printf("[SYNC] live=%s telemetry=%s\n", okLive ? "OK" : "SKIP/FAIL", okTel ? "OK" : "SKIP/FAIL");
    }
    else if (upper == "UPS AUTO")
    {
        upsMode = UPS_AUTO;
        Serial.println("[UPS] Mode set to AUTO.");
    }
    else if (upper == "UPS ONLINE")
    {
        upsMode = UPS_FORCE_ONLINE;
        Serial.println("[UPS] Forced ONLINE.");
    }
    else if (upper == "UPS BATTERY")
    {
        upsMode = UPS_FORCE_ON_BATTERY;
        Serial.println("[UPS] Forced ON_BATTERY.");
    }
    else if (upper.startsWith("SETAGE "))
    {
        cycleAge = (uint32_t)cmd.substring(7).toInt();
        Serial.printf("[CMD] Age=%lu\n", (unsigned long)cycleAge);
    }
    else if (upper.startsWith("SETSOH1 ") || upper.startsWith("SETSOH2 ") || upper.startsWith("SETSOH3 "))
    {
        int c = upper.charAt(6) - '1';
        float v = cmd.substring(8).toFloat();
        if (c >= 0 && c < 3 && v > 0 && v <= 1.2f)
        {
            sohPrevious[c] = v;
            latestCellSohPct[c] = v * 100.0f;
            Serial.printf("[CMD] Cell %d SOH prior=%.3f\n", c + 1, v);
        }
        else
            Serial.println("[ERR] Use SETSOH1 0.96 (or 2/3).");
    }
    else if (upper.startsWith("SETSOH "))
    {
        float v = cmd.substring(7).toFloat();
        if (v > 0 && v <= 1.2f)
        {
            for (int c = 0; c < 3; ++c)
            {
                sohPrevious[c] = v;
                latestCellSohPct[c] = v * 100.0f;
            }
            Serial.println("[CMD] SOH prior set for all cells.");
        }
        else
            Serial.println("[ERR] Use SETSOH 0.96");
    }
    else
        Serial.println("[ERR] Unknown command. Type HELP.");
}

void checkSerial()
{
    while (Serial.available())
    {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r')
        {
            if (serialBuffer.length())
            {
                processCommand(serialBuffer);
                serialBuffer = "";
            }
        }
        else if (serialBuffer.length() < 80)
            serialBuffer += c;
    }
}

void setup()
{
    Serial.begin(115200);
    delay(1000);
    Serial.println("\nESP32-S3 EDGE AI UPS BMS + FIRESTORE FIRMWARE");

    pinMode(ONE_S_PIN, INPUT);
    pinMode(TWO_S_PIN, INPUT);
    pinMode(THREE_S_PIN, INPUT);
    pinMode(NTC_CELL1_PIN, INPUT);
    pinMode(NTC_CELL2_PIN, INPUT);
    pinMode(NTC_CELL3_PIN, INPUT);
    if (AC_MAINS_SENSE_PIN >= 0)
        pinMode(AC_MAINS_SENSE_PIN, INPUT);

    analogReadResolution(12);
    analogSetAttenuation(ADC_ATTEN_DB_11);
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

    inaReady = initINA226();
    Serial.printf("[INA226] %s at 0x%02X\n", inaReady ? "READY" : "NOT DETECTED", INA226_I2C_ADDR);

    socModelReady = initSocModel();
    Serial.printf("[SOC] Model initialization: %s\n", socModelReady ? "SUCCESS" : "FAILED");

    firebaseSync.begin();

    lastSocSampleMs = millis();
    lastLivePatchMs = millis();
    lastTelemetryPostMs = millis();
    printHelp();
    printInfo();
}

void loop()
{
    checkSerial();
    firebaseSync.maintain();

    const uint32_t now = millis();
    if (now - lastSocSampleMs >= SOC_SAMPLE_INTERVAL_MS)
    {
        lastSocSampleMs = now;
        Sample s = readSensors();
        pushSocSample(s);
        addToCycleStats(s);
        updateSocEstimates(s);

        Serial.print("[SENSOR] ");
        printSample(s);

        if (socCount == SOC_WINDOW && SOC_NORMALIZATION_CONFIGURED)
            printAllSoc();

        BmsSnapshot snap = buildSnapshot(s);
        checkAndPublishAlerts(s, snap);

        if (now - lastLivePatchMs >= LIVE_PATCH_INTERVAL_MS)
        {
            lastLivePatchMs = now;
            if (firebaseSync.patchDeviceSnapshot(snap))
                Serial.println("[FIREBASE] Live device snapshot updated.");
        }

        if (now - lastTelemetryPostMs >= TELEMETRY_POST_INTERVAL_MS)
        {
            lastTelemetryPostMs = now;
            if (firebaseSync.postTelemetry(snap))
                Serial.println("[FIREBASE] Telemetry point logged.");
        }

        if (cycleActive)
        {
            const float minCellV = fminf(s.cellV[0], fminf(s.cellV[1], s.cellV[2]));
            lowVoltageCount = (minCellV <= ALERT_CELL_V_CRIT_C) ? lowVoltageCount + 1 : 0;
            if (lowVoltageCount >= 3)
            {
                Serial.println("[CYCLE] Cell cut-off reached; stopping.");
                runCycleModels();
            }
        }
    }

    if (!inaReady)
    {
        static uint32_t lastRetry = 0;
        if (now - lastRetry > 5000)
        {
            lastRetry = now;
            inaReady = initINA226();
        }
    }
}
