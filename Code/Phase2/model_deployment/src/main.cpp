#include <Arduino.h>
#include <Wire.h>
#include <INA226.h>
#include <math.h>
#include "linear_models.h"
#include "soc_model_data.h"
#include "esp_heap_caps.h"

// ============================================================
// ESP32-S3 EDGE AI BMS - INFERENCE / BENCH TEST FIRMWARE
// Hardware pinout and analogue calibration copied from the
// user's existing battery-monitoring firmware.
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

// Existing voltage calibration equations
#define TAP1_A -1.404856e-07f
#define TAP1_B 0.00189009f
#define TAP1_C -0.775924f
#define TAP2_A -2.672302e-07f
#define TAP2_B 0.00380713f
#define TAP2_C -1.370929f
#define TAP3_A -3.830651e-07f
#define TAP3_B 0.00550616f
#define TAP3_C -1.916985f

// Existing NTC configuration
#define NTC_FIXED_OHMS 10000.0f
#define NTC_NOMINAL_OHMS 10000.0f
#define NTC_NOMINAL_TEMP_C 25.0f
#define NTC_BETA 3950.0f
#define NTC_SUPPLY_MV 3300.0f

#define ADC_SAMPLES 20
#define ADC_ATTEN_DB_11 ADC_11db

// SOC notebook configuration:
// 12 previous samples, each containing [voltage, current, temperature].
// The samples are taken on a 10-second grid. Values below MUST be
// replaced by the exact "Normalisation mean" and "std" printed in
// notebook cell A3. Until then the firmware prints a warning.
static const float SOC_MEAN[3] = {3.44248934f, -1.92143365f, 26.09765303f}; // [V, A, degC]
static const float SOC_STD[3] = {0.25078645f, 0.87152689f, 12.97956772f};   // [V, A, degC]
static const bool SOC_NORMALIZATION_CONFIGURED = true;

static constexpr uint8_t SOC_WINDOW = 12;
static constexpr uint32_t SOC_SAMPLE_INTERVAL_MS = 10000;

// Per-cell SOH/RUL lifecycle state. All three cells share cycle age.
static uint32_t cycleAge = 0;
static float sohPrevious[3] = {1.0f, 1.0f, 1.0f};
static float earlyVoltageBaseline[3] = {NAN, NAN, NAN};
static float sohHistory[3][5] = {{1,1,1,1,1},{1,1,1,1,1},{1,1,1,1,1}};
static uint8_t sohHistoryCount[3] = {0,0,0};
static float sohAtTenCyclesAgo[3] = {NAN, NAN, NAN};

INA226 ina(INA226_I2C_ADDR);
bool inaReady = false;

struct Sample
{
    float cellV[3];
    float currentA; // same series current flows through all cells
    float tempC[3];
    float packV;
};
Sample socWindow[3][SOC_WINDOW];
uint8_t socCount = 0;
uint8_t socWriteIndex = 0;
uint32_t lastSocSampleMs = 0;

struct CycleStats
{
    float maxV = -1e6f;
    float minV = 1e6f;
    float sumV = 0;
    float sumCurrent = 0;
    float sumTemp = 0;
    float maxTemp = -1e6f;
    uint32_t samples = 0;
};
CycleStats cycleStats[3];
uint32_t cycleStartMs = 0;
bool cycleActive = false;
uint8_t lowVoltageCount = 0;
String serialBuffer;

#if __has_include("tensorflow/lite/micro/micro_interpreter.h")
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_error_reporter.h"
#include "tensorflow/lite/schema/schema_generated.h"
#else
#error "TensorFlow Lite Micro headers not found. Check platformio.ini lib_deps."
#endif

// A compact arena for this small 2-layer MLP. Increase if AllocateTensors fails.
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

    // 1. Allocate aligned tensor arena in ESP32 internal RAM
    if (tensorArena == nullptr)
    {
        const size_t freeHeap =
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

        const size_t largestBlock =
            heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

        Serial.printf("[SOC] Internal free heap: %u bytes\n",
                      (unsigned)freeHeap);
        Serial.printf("[SOC] Largest free block: %u bytes\n",
                      (unsigned)largestBlock);

        tensorArenaRaw = (uint8_t *)heap_caps_malloc(
            kTensorArenaSize + 16,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

        if (tensorArenaRaw == nullptr)
        {
            Serial.println("[SOC] ERROR: Tensor arena allocation failed.");
            return false;
        }

        // Align the usable arena to 16 bytes
        uintptr_t alignedAddress =
            ((uintptr_t)tensorArenaRaw + 15U) & ~((uintptr_t)15U);

        tensorArena = (uint8_t *)alignedAddress;

        Serial.printf("[SOC] Tensor arena allocated: %d bytes\n",
                      kTensorArenaSize);
    }

    // 2. Register model operators
    resolver.AddFullyConnected();
    resolver.AddRelu();
    resolver.AddReshape();
    resolver.AddQuantize();
    resolver.AddDequantize();

    // 3. Load model
    socModel = tflite::GetModel(soc_model_data);

    if (socModel == nullptr)
    {
        Serial.println("[SOC] ERROR: Model loading failed.");
        return false;
    }

    Serial.printf("[SOC] Model schema version: %lu\n",
                  (unsigned long)socModel->version());

    // 4. Create interpreter
    static tflite::MicroInterpreter staticInterpreter(
        socModel,
        resolver,
        tensorArena,
        kTensorArenaSize,
        &socErrorReporter,
        nullptr,
        nullptr);

    socInterpreter = &staticInterpreter;

    Serial.println("[SOC] Interpreter created.");

    // 5. Allocate tensors
    TfLiteStatus status = socInterpreter->AllocateTensors();

    if (status != kTfLiteOk)
    {
        Serial.println("[SOC] ERROR: AllocateTensors failed.");
        return false;
    }

    Serial.println("[SOC] Tensors allocated.");

    // 6. Obtain tensors
    socInput = socInterpreter->input(0);
    socOutput = socInterpreter->output(0);

    if (socInput == nullptr || socOutput == nullptr)
    {
        Serial.println("[SOC] ERROR: Invalid input/output tensors.");
        return false;
    }

    Serial.printf("[SOC] Input bytes: %d | Type: %d\n",
                  socInput->bytes, socInput->type);

    Serial.printf("[SOC] Output bytes: %d | Type: %d\n",
                  socOutput->bytes, socOutput->type);

    // 7. Validate model tensors
    if (socInput->bytes != 36 || socOutput->bytes < 1)
    {
        Serial.println("[SOC] ERROR: Unexpected tensor dimensions.");
        return false;
    }

    if (socInput->type != kTfLiteInt8 ||
        socOutput->type != kTfLiteInt8)
    {
        Serial.println("[SOC] ERROR: Expected INT8 tensors.");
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
        s.currentA = -fabsf(ina.getCurrent_mA()) / 1000.0f;
    else
        inaReady = false;

    s.tempC[0] = ntcTemperatureC(NTC_CELL1_PIN);
    s.tempC[1] = ntcTemperatureC(NTC_CELL2_PIN);
    s.tempC[2] = ntcTemperatureC(NTC_CELL3_PIN);
    for (int c = 0; c < 3; ++c)
        if (!isfinite(s.tempC[c])) s.tempC[c] = 25.0f;
    return s;
}

void pushSocSample(const Sample &s)
{
    for (int c = 0; c < 3; ++c) socWindow[c][socWriteIndex] = s;
    socWriteIndex = (socWriteIndex + 1) % SOC_WINDOW;
    if (socCount < SOC_WINDOW) ++socCount;
}

bool runSocInference(uint8_t cell, float &prediction)
{
    if (cell >= 3 || !socModelReady || socCount < SOC_WINDOW || !SOC_NORMALIZATION_CONFIGURED)
        return false;

    // The trained model is single-cell: [cell voltage, series current, that cell's temperature].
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
    if (socInterpreter->Invoke() != kTfLiteOk) return false;
    prediction = (socOutput->data.int8[0] - socOutput->params.zero_point) * socOutput->params.scale;
    return true;
}

void addToCycleStats(const Sample &s)
{
    if (!cycleActive) return;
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
    if (!cycleActive) { Serial.println("[CYCLE] No cycle running. Type START first."); return; }
    const uint32_t durationS = (millis() - cycleStartMs) / 1000UL;
    Serial.println("\n========== PER-CELL EDGE AI CYCLE INFERENCE ==========");
    for (uint8_t c = 0; c < 3; ++c)
    {
        CycleStats &st = cycleStats[c];
        if (st.samples < 3)
        {
            Serial.printf("Cell %u: insufficient samples; SOH/RUL skipped.\n", c + 1);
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

        if (sohHistoryCount[c] < 5) sohHistory[c][sohHistoryCount[c]++] = sohPred;
        else { for (int k = 0; k < 4; ++k) sohHistory[c][k] = sohHistory[c][k + 1]; sohHistory[c][4] = sohPred; }
        float sohSmoothed = 0;
        for (uint8_t k = 0; k < sohHistoryCount[c]; ++k) sohSmoothed += sohHistory[c][k];
        sohSmoothed /= sohHistoryCount[c];

        float slope = 0.0f;
        if (cycleAge >= 10 && isfinite(sohAtTenCyclesAgo[c]))
            slope = (sohSmoothed - sohAtTenCyclesAgo[c]) / 10.0f;
        if (cycleAge % 10 == 0) sohAtTenCyclesAgo[c] = sohSmoothed;
        if (!isfinite(earlyVoltageBaseline[c])) earlyVoltageBaseline[c] = meanV;
        const float vRel = meanV - earlyVoltageBaseline[c];
        const float rulX[7] = {(float)cycleAge, sohSmoothed, slope, meanT, meanI, vRel, st.minV};
        const float rulRaw = linear_predict(RUL_COEF, RUL_INTERCEPT, rulX, RUL_N);

        Serial.printf("\n[CELL %u]\n", c + 1);
        Serial.printf("Voltage min/mean/max : %.3f / %.3f / %.3f V\n", st.minV, meanV, st.maxV);
        Serial.printf("Mean temperature     : %.2f C\n", meanT);
        Serial.printf("SOH raw / reported   : %.5f / %.2f %%\n", sohRaw, sohPred * 100.0f);
        Serial.printf("SOH smoothed         : %.2f %%\n", sohSmoothed * 100.0f);
        Serial.printf("RUL raw / reported   : %.2f / %.1f cycles\n", rulRaw, fmaxf(rulRaw, 0.0f));
    }
    Serial.println("\nNOTE: These are per-cell model estimates; validate against measured cell capacity/health.");
    Serial.println("======================================================\n");
    cycleAge++;
    cycleActive = false;
}

void startCycle()
{
    if (cycleActive) { Serial.println("[CYCLE] Already running. Type STOP first."); return; }
    for (int c = 0; c < 3; ++c) cycleStats[c] = CycleStats();
    cycleStartMs = millis();
    cycleActive = true;
    lowVoltageCount = 0;
    Serial.printf("[CYCLE] STARTED (cycle age %lu).\n", (unsigned long)cycleAge);
}

void printHelp()
{
    Serial.println("\n--- EDGE AI BMS COMMANDS ---");
    Serial.println("HELP, INFO, SAMPLE, START, STOP, ENDCYCLE, STATUS");
    Serial.println("SETAGE n       - set common cycle age");
    Serial.println("SETSOH x       - set previous SOH for ALL cells (fraction, e.g. 0.96)");
    Serial.println("SETSOH1/2/3 x  - set previous SOH for an individual cell");
    Serial.println("RESET          - clear SOC window and cycle statistics");
    Serial.println("SOC            - run SOC inference for all three cells");
    Serial.println("SOC needs 12 samples at 10-second intervals (2 minutes).");
    Serial.println("----------------------------\n");
}

void printInfo()
{
    Serial.printf("INA226: %s | SOC model: %s | SOC window: %u/12\n",
                  inaReady ? "READY" : "NOT DETECTED", socModelReady ? "READY" : "FAILED", socCount);
    Serial.printf("Cycle age: %lu | SOH priors: C1=%.3f C2=%.3f C3=%.3f\n",
                  (unsigned long)cycleAge, sohPrevious[0], sohPrevious[1], sohPrevious[2]);
    if (socInput) Serial.printf("SOC input bytes=%d scale=%.8f zero=%ld\n", socInput->bytes,
                                socInput->params.scale, (long)socInput->params.zero_point);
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
        float soc;
        if (runSocInference(c, soc)) Serial.printf("[AI SOC] Cell %u: %.2f %%\n", c + 1, soc);
        else Serial.printf("[AI SOC] Cell %u: unavailable (need model + 12 samples)\n", c + 1);
    }
}

void processCommand(String cmd)
{
    cmd.trim(); String upper = cmd; upper.toUpperCase();
    if (upper == "HELP" || upper == "?") printHelp();
    else if (upper == "INFO") printInfo();
    else if (upper == "RESET")
    {
        socCount = socWriteIndex = 0; cycleActive = false;
        for (int c = 0; c < 3; ++c) cycleStats[c] = CycleStats();
        Serial.println("[CMD] SOC windows and cycle statistics cleared.");
    }
    else if (upper == "SAMPLE") { Sample s = readSensors(); pushSocSample(s); addToCycleStats(s); printSample(s); }
    else if (upper == "SOC") printAllSoc();
    else if (upper == "START") startCycle();
    else if (upper == "STOP" || upper == "ENDCYCLE") runCycleModels();
    else if (upper == "STATUS")
        Serial.printf("[CYCLE] %s | %lu s | age %lu\n", cycleActive ? "RUNNING" : "IDLE",
                      cycleActive ? (unsigned long)((millis() - cycleStartMs) / 1000UL) : 0UL,
                      (unsigned long)cycleAge);
    else if (upper.startsWith("SETAGE ")) { cycleAge = (uint32_t)cmd.substring(7).toInt(); Serial.printf("[CMD] Age=%lu\n", (unsigned long)cycleAge); }
    else if (upper.startsWith("SETSOH1 ") || upper.startsWith("SETSOH2 ") || upper.startsWith("SETSOH3 "))
    {
        int c = upper.charAt(6) - '1'; float v = cmd.substring(8).toFloat();
        if (c >= 0 && c < 3 && v > 0 && v <= 1.2f) { sohPrevious[c] = v; Serial.printf("[CMD] Cell %d SOH prior=%.3f\n", c+1, v); }
        else Serial.println("[ERR] Use SETSOH1 0.96 (or 2/3).");
    }
    else if (upper.startsWith("SETSOH "))
    {
        float v = cmd.substring(7).toFloat();
        if (v > 0 && v <= 1.2f) { for (int c=0;c<3;++c) sohPrevious[c]=v; Serial.println("[CMD] SOH prior set for all cells."); }
        else Serial.println("[ERR] Use SETSOH 0.96");
    }
    else Serial.println("[ERR] Unknown command. Type HELP.");
}

void checkSerial()
{
    while (Serial.available())
    {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') { if (serialBuffer.length()) { processCommand(serialBuffer); serialBuffer = ""; } }
        else if (serialBuffer.length() < 80) serialBuffer += c;
    }
}

void setup()
{
    Serial.begin(115200); delay(1000);
    Serial.println("\nESP32-S3 EDGE AI BMS - PER-CELL INFERENCE");
    pinMode(ONE_S_PIN, INPUT); pinMode(TWO_S_PIN, INPUT); pinMode(THREE_S_PIN, INPUT);
    pinMode(NTC_CELL1_PIN, INPUT); pinMode(NTC_CELL2_PIN, INPUT); pinMode(NTC_CELL3_PIN, INPUT);
    analogReadResolution(12); analogSetAttenuation(ADC_ATTEN_DB_11);
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    inaReady = initINA226();
    Serial.printf("[INA226] %s at 0x%02X\n", inaReady ? "READY" : "NOT DETECTED", INA226_I2C_ADDR);
    socModelReady = initSocModel();
    Serial.printf("[SOC] Model initialization: %s\n", socModelReady ? "SUCCESS" : "FAILED");
    lastSocSampleMs = millis(); printHelp(); printInfo();
}

void loop()
{
    checkSerial();
    const uint32_t now = millis();
    if (now - lastSocSampleMs >= SOC_SAMPLE_INTERVAL_MS)
    {
        lastSocSampleMs = now;
        Sample s = readSensors(); pushSocSample(s); addToCycleStats(s);
        Serial.print("[SENSOR] "); printSample(s);
        if (cycleActive)
        {
            const float minCellV = fminf(s.cellV[0], fminf(s.cellV[1], s.cellV[2]));
            lowVoltageCount = (minCellV <= 3.0f) ? lowVoltageCount + 1 : 0;
            if (lowVoltageCount >= 3) { Serial.println("[CYCLE] Cell cut-off reached; stopping."); runCycleModels(); }
        }
        if (socCount == SOC_WINDOW && SOC_NORMALIZATION_CONFIGURED) printAllSoc();
    }
    if (!inaReady)
    {
        static uint32_t lastRetry = 0;
        if (now - lastRetry > 5000) { lastRetry = now; inaReady = initINA226(); }
    }
}
