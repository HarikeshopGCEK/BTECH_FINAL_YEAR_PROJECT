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

// Auto-stop: a running cycle ends by itself after 3 consecutive readings at or
// below this pack voltage (3 cells x 3.0 V cut-off).
#define AUTO_STOP_PACK_V 9.0f

// SOH/RUL model lifecycle configuration
// Issue ENDCYCLE in Serial Monitor after a discharge cycle has completed.
// AGE is cycles since the first logged cycle, as in the notebook.
static float sohPrevious = 1.0f; // first-cycle prior; re-anchor with measured SOH
static uint32_t cycleAge = 0;
static float earlyVoltageBaseline = NAN;
static float sohHistory[5] = {1, 1, 1, 1, 1};
static uint8_t sohHistoryCount = 0;
static float sohAtTenCyclesAgo = NAN;
static uint32_t lastSlopeAge = 0;

INA226 ina(INA226_I2C_ADDR);
bool inaReady = false;

struct Sample
{
    float packV;
    float currentA; // discharge is negative, matching NASA convention
    float tempC;
};
Sample socWindow[SOC_WINDOW];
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
    uint32_t startMs = 0;
} cycleStats;

bool cycleActive = false; // true while a START ... STOP discharge cycle is running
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

    Serial.printf("[SOC] Model schema version: %d\n",
                  socModel->version());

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

    const float cell1 = fmaxf(tap1, 0.0f);
    const float cell2 = fmaxf(tap12 - tap1, 0.0f);
    const float cell3 = fmaxf(tap123 - tap12, 0.0f);
    const float packV = cell1 + cell2 + cell3;

    float currentA = 0.0f;
    if (inaReady && ina.isConnected())
    {
        // Firmware's NASA convention: discharge current is negative.
        currentA = -fabsf(ina.getCurrent_mA()) / 1000.0f;
    }
    else
    {
        inaReady = false;
    }

    const float t1 = ntcTemperatureC(NTC_CELL1_PIN);
    const float t2 = ntcTemperatureC(NTC_CELL2_PIN);
    const float t3 = ntcTemperatureC(NTC_CELL3_PIN);
    float tempSum = 0;
    int n = 0;
    if (isfinite(t1))
    {
        tempSum += t1;
        ++n;
    }
    if (isfinite(t2))
    {
        tempSum += t2;
        ++n;
    }
    if (isfinite(t3))
    {
        tempSum += t3;
        ++n;
    }

    Sample s;
    s.packV = packV;
    s.currentA = currentA;
    s.tempC = n ? tempSum / n : 25.0f;
    return s;
}

void pushSocSample(const Sample &s)
{
    socWindow[socWriteIndex] = s;
    socWriteIndex = (socWriteIndex + 1) % SOC_WINDOW;
    if (socCount < SOC_WINDOW)
        ++socCount;
}

bool runSocInference(float &prediction)
{
    if (!socModelReady || socCount < SOC_WINDOW)
        return false;
    if (!SOC_NORMALIZATION_CONFIGURED)
        return false;

    // Model was trained with flattened windows in chronological order:
    // [V0,I0,T0,V1,I1,T1,...,V11,I11,T11].
    for (uint8_t i = 0; i < SOC_WINDOW; ++i)
    {
        const uint8_t idx = (socWriteIndex + i) % SOC_WINDOW;
        const float raw[3] = {socWindow[idx].packV,
                              socWindow[idx].currentA,
                              socWindow[idx].tempC};
        for (uint8_t j = 0; j < 3; ++j)
        {
            const float normalized = (raw[j] - SOC_MEAN[j]) / SOC_STD[j];
            const int32_t q = (int32_t)lroundf(normalized / socInput->params.scale) + socInput->params.zero_point;
            const int8_t qSat = (int8_t)constrain(q, -128, 127);
            socInput->data.int8[i * 3 + j] = qSat;
        }
    }

    if (socInterpreter->Invoke() != kTfLiteOk)
        return false;
    prediction = (socOutput->data.int8[0] - socOutput->params.zero_point) * socOutput->params.scale;
    return true;
}

void addToCycleStats(const Sample &s)
{
    if (!cycleActive)
        return; // statistics are collected only between START and STOP
    cycleStats.maxV = fmaxf(cycleStats.maxV, s.packV);
    cycleStats.minV = fminf(cycleStats.minV, s.packV);
    cycleStats.sumV += s.packV;
    cycleStats.sumCurrent += s.currentA;
    cycleStats.sumTemp += s.tempC;
    cycleStats.maxTemp = fmaxf(cycleStats.maxTemp, s.tempC);
    cycleStats.samples++;
}

void runCycleModels()
{
    if (!cycleActive)
    {
        Serial.println("[CYCLE] No cycle running. Type START first.");
        return;
    }
    if (cycleStats.samples < 3)
    {
        Serial.println("[CYCLE] Stopped with fewer than 3 samples (need 30 s). Cycle discarded.");
        cycleActive = false;
        return;
    }

    const float n = (float)cycleStats.samples;
    const float meanV = cycleStats.sumV / n;
    const float meanI = cycleStats.sumCurrent / n;
    const float meanT = cycleStats.sumTemp / n;
    const float durationS = (millis() - cycleStats.startMs) / 1000.0f;

    // Notebook SOH input order:
    // maxV, minV, meanV, meanI, meanT, maxT, discharge_time_s, age, soh_prev
    const float sohX[9] = {
        cycleStats.maxV, cycleStats.minV, meanV, meanI,
        meanT, cycleStats.maxTemp, durationS, (float)cycleAge, sohPrevious};
    const float sohRaw = linear_predict(SOH_COEF, SOH_INTERCEPT, sohX, SOH_N);
    const float sohPred = constrain(sohRaw, 0.0f, 1.2f);

    sohPrevious = sohPred;
    if (sohHistoryCount < 5)
        sohHistory[sohHistoryCount++] = sohPred;
    else
    {
        for (int i = 0; i < 4; ++i)
            sohHistory[i] = sohHistory[i + 1];
        sohHistory[4] = sohPred;
    }
    float sohSmoothed = 0;
    for (uint8_t i = 0; i < sohHistoryCount; ++i)
        sohSmoothed += sohHistory[i];
    sohSmoothed /= sohHistoryCount;

    // Notebook RUL slope = rolling-5 SOH difference divided by W=10 cycles.
    float slope = 0.0f;
    if (cycleAge >= 10 && isfinite(sohAtTenCyclesAgo))
        slope = (sohSmoothed - sohAtTenCyclesAgo) / 10.0f;
    if (cycleAge % 10 == 0)
    {
        sohAtTenCyclesAgo = sohSmoothed;
        lastSlopeAge = cycleAge;
    }

    // First-three-cycle mean voltage is the notebook's v0 baseline.
    if (!isfinite(earlyVoltageBaseline))
    {
        earlyVoltageBaseline = meanV;
    }
    const float vRel = meanV - earlyVoltageBaseline;

    // Notebook RUL input order:
    // age, soh_s, slope, mean_temperature_C, mean_current_A, v_rel, min_voltage_V
    const float rulX[7] = {
        (float)cycleAge, sohSmoothed, slope, meanT, meanI, vRel, cycleStats.minV};
    const float rulRaw = linear_predict(RUL_COEF, RUL_INTERCEPT, rulX, RUL_N);
    const float rulNonNegative = fmaxf(rulRaw, 0.0f);

    Serial.println("\n========== EDGE AI CYCLE INFERENCE ==========");
    Serial.printf("Cycle age             : %lu cycles\n", (unsigned long)cycleAge);
    Serial.printf("Cycle mean voltage    : %.4f V\n", meanV);
    Serial.printf("Cycle mean current    : %.4f A (discharge negative)\n", meanI);
    Serial.printf("Cycle mean temperature: %.2f C\n", meanT);
    Serial.printf("SOH prediction raw    : %.6f\n", sohRaw);
    Serial.printf("SOH prediction        : %.2f %%\n", sohPred * 100.0f);
    Serial.printf("SOH rolling mean      : %.4f\n", sohSmoothed);
    Serial.printf("RUL prediction raw    : %.2f cycles\n", rulRaw);
    Serial.printf("RUL prediction        : %.1f cycles (negative clipped for display)\n", rulNonNegative);
    Serial.println("NOTE: SOH/RUL require real completed-cycle statistics and a measured SOH anchor.");
    Serial.println("==============================================\n");

    cycleAge++;
    cycleActive = false;
}

void startCycle()
{
    if (cycleActive)
    {
        Serial.println("[CYCLE] Already running. Type STOP to finish it first.");
        return;
    }
    cycleStats = CycleStats();
    cycleStats.startMs = millis();
    cycleActive = true;
    lowVoltageCount = 0;
    Serial.printf("[CYCLE] STARTED (cycle age %lu). Run the discharge, then type STOP.\n",
                  (unsigned long)cycleAge);
}

void printHelp()
{
    Serial.println("\n--- EDGE AI BMS COMMANDS ---");
    Serial.println("HELP       - show commands");
    Serial.println("INFO       - model/tensor and sensor status");
    Serial.println("SAMPLE     - take one sensor reading now");
    Serial.println("START      - begin a discharge cycle (clears cycle statistics)");
    Serial.println("STOP       - end the cycle and run SOH + RUL (also auto-stops at cut-off)");
    Serial.println("ENDCYCLE   - same as STOP");
    Serial.println("STATUS     - show whether a cycle is running and for how long");
    Serial.println("SETAGE n   - set cycle age (cycles since first logged cycle)");
    Serial.println("SETSOH x   - set previous measured SOH fraction, e.g. SETSOH 0.96");
    Serial.println("RESET      - clear SOC window and cycle statistics");
    Serial.println("SOC        - run SOC inference if 12 samples are available");
    Serial.println("SOC requires 12 readings at 10-second intervals (2 minutes).");
    Serial.println("----------------------------\n");
}

void printInfo()
{
    Serial.printf("INA226: %s | SOC model: %s | SOC normalization: %s\n",
                  inaReady ? "READY" : "NOT DETECTED",
                  socModelReady ? "READY" : "FAILED",
                  SOC_NORMALIZATION_CONFIGURED ? "CONFIGURED" : "PLACEHOLDER - UPDATE FROM NOTEBOOK A3");
    Serial.printf("SOC window: %u/12 | cycle age: %lu | previous SOH: %.4f\n",
                  socCount, (unsigned long)cycleAge, sohPrevious);
    if (socInput)
        Serial.printf("SOC input bytes=%d scale=%.8f zero=%d\n",
                      socInput->bytes, socInput->params.scale, socInput->params.zero_point);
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
        cycleStats = CycleStats();
        Serial.println("[CMD] SOC window and cycle statistics cleared.");
    }
    else if (upper == "SAMPLE")
    {
        Sample s = readSensors();
        pushSocSample(s);
        addToCycleStats(s);
        Serial.printf("V=%.4f V, I=%.4f A, T=%.2f C | SOC window %u/12\n",
                      s.packV, s.currentA, s.tempC, socCount);
    }
    else if (upper == "SOC")
    {
        float soc;
        if (!SOC_NORMALIZATION_CONFIGURED)
        {
            Serial.println("[SOC] BLOCKED: set SOC_MEAN and SOC_STD from notebook A3 first.");
        }
        else if (runSocInference(soc))
        {
            Serial.printf("[AI SOC] %.2f %%\n", soc);
        }
        else
        {
            Serial.println("[SOC] Need 12 samples and a ready model.");
        }
    }
    else if (upper == "START")
        startCycle();
    else if (upper == "STOP" || upper == "ENDCYCLE")
        runCycleModels();
    else if (upper == "STATUS")
    {
        if (cycleActive)
            Serial.printf("[CYCLE] RUNNING | %lu s | %lu samples | age %lu\n",
                          (unsigned long)((millis() - cycleStats.startMs) / 1000),
                          (unsigned long)cycleStats.samples, (unsigned long)cycleAge);
        else
            Serial.printf("[CYCLE] IDLE | age %lu | previous SOH %.4f\n",
                          (unsigned long)cycleAge, sohPrevious);
    }
    else if (upper.startsWith("SETAGE "))
    {
        cycleAge = (uint32_t)cmd.substring(7).toInt();
        Serial.printf("[CMD] Cycle age set to %lu\n", (unsigned long)cycleAge);
    }
    else if (upper.startsWith("SETSOH "))
    {
        const float v = cmd.substring(7).toFloat();
        if (v > 0.0f && v <= 1.2f)
        {
            sohPrevious = v;
            Serial.printf("[CMD] Previous measured SOH set to %.4f\n", sohPrevious);
        }
        else
            Serial.println("[ERR] Use SOH fraction, e.g. SETSOH 0.96");
    }
    else
        Serial.println("[ERR] Unknown command. Type HELP.");
}

void checkSerial()
{
    while (Serial.available())
    {
        const char c = (char)Serial.read();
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
    Serial.println("\nESP32-S3 EDGE AI BMS - inference test firmware");

    pinMode(ONE_S_PIN, INPUT);
    pinMode(TWO_S_PIN, INPUT);
    pinMode(THREE_S_PIN, INPUT);
    pinMode(NTC_CELL1_PIN, INPUT);
    pinMode(NTC_CELL2_PIN, INPUT);
    pinMode(NTC_CELL3_PIN, INPUT);
    analogReadResolution(12);
    analogSetAttenuation(ADC_ATTEN_DB_11);

    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    inaReady = initINA226();
    Serial.printf("[INA226] %s at 0x%02X\n", inaReady ? "READY" : "NOT DETECTED", INA226_I2C_ADDR);

    socModelReady = initSocModel();
    Serial.printf("[SOC] Model initialization: %s\n", socModelReady ? "SUCCESS" : "FAILED");

    lastSocSampleMs = millis();
    printHelp();
    printInfo();
}

void loop()
{
    checkSerial();

    const uint32_t now = millis();
    if (now - lastSocSampleMs >= SOC_SAMPLE_INTERVAL_MS)
    {
        lastSocSampleMs = now;
        Sample s = readSensors();
        pushSocSample(s);
        addToCycleStats(s);

        Serial.printf("[SENSOR] V=%.4f V, I=%.4f A, T=%.2f C | SOC window=%u/12 | cycle %s\n",
                      s.packV, s.currentA, s.tempC, socCount, cycleActive ? "RUNNING" : "idle");

        if (cycleActive)
        {
            lowVoltageCount = (s.packV <= AUTO_STOP_PACK_V) ? lowVoltageCount + 1 : 0;
            if (lowVoltageCount >= 3)
            {
                Serial.println("[CYCLE] Cut-off voltage reached - stopping automatically.");
                runCycleModels();
            }
        }

        if (socCount == SOC_WINDOW && SOC_NORMALIZATION_CONFIGURED)
        {
            float soc;
            if (runSocInference(soc))
                Serial.printf("[AI SOC] %.2f %%\n", soc);
            else
                Serial.println("[SOC] Invoke failed.");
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