#pragma once
#include <Arduino.h>

struct Sample
{
    float cellV[3];
    float currentA; // positive = charging, negative = discharging (NASA convention)
    float tempC[3];
    float packV;
};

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

struct CellSnapshot
{
    uint8_t id;
    float voltageV;
    float tempC;
    float socPct;
    float sohPct;
    float rulCycles;
    const char *status; // "Normal", "Warning", "Critical"
};

struct BmsSnapshot
{
    const char *deviceId;
    const char *name;
    const char *chemistry;
    float capacityAh;
    const char *upsStatus;     // "online" | "on_battery"
    const char *chargingState; // "charging" | "discharging" | "idle"
    uint32_t cycleAge;
    bool balancingActive;
    float packVoltageV;
    float currentA;
    float powerW;
    float avgTempC;
    float socPct;
    float sohPct;
    float rulCycles;
    CellSnapshot cells[3];
};

struct CellCycleResult
{
    float sohPct;
    float sohSmoothedPct;
    float rulCycles;
};

struct CycleSummary
{
    uint32_t cycleAge;
    const char *type; // "Discharging" | "Charging"
    uint32_t durationS;
    float minV;
    float meanV;
    float maxV;
    float meanTempC;
    float startSoc;
    float endSoc;
    float energyWh;
    CellCycleResult cells[3];
};

struct AlertEvent
{
    String title;
    String description;
    const char *severity; // "critical" | "warning" | "info" | "success"
    int cellIndex;        // 1..3, or 0 for pack-level (null in Firestore)
    bool resolved;
};
