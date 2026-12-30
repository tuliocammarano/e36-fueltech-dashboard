// ============================================================
// data_store.cpp — Definições da CarData e Mutex
// ============================================================
#include "data_store.h"
#include "layout_config.h"

// ============================================================
// Instância global (única definição — ODR compliant)
// ============================================================
CarData carData;
SemaphoreHandle_t dataMutex = NULL;

// ============================================================
// Inicialização
// ============================================================
void initDataStore() {
    dataMutex = xSemaphoreCreateMutex();
    memset(&carData, 0, sizeof(CarData));
    carData.gear = 0;
    carData.currentScreen = 0;
    carData.loggingActive = true;
    carData.trackMode = true;       // Boot em Track Mode (WiFi OFF)
    carData.ethanolPercent = 0.0f;
    carData.fuelTemp = 0.0f;
    for (int i = 0; i < 8; i++) {
        carData.egt[i] = 0.0f;
        carData.egtError[i] = false;
    }
}

// ============================================================
// Acesso Thread-Safe
// ============================================================

CarData readCarData() {
    CarData snapshot;
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        snapshot = carData;
        xSemaphoreGive(dataMutex);
    } else {
        // Fallback: retorna zerado se não conseguir o mutex
        memset(&snapshot, 0, sizeof(CarData));
    }
    return snapshot;
}

bool lockCarData(uint32_t timeoutMs) {
    return xSemaphoreTake(dataMutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
}

void unlockCarData() {
    xSemaphoreGive(dataMutex);
}

void advanceScreen(int direction) {
    uint8_t total = getTotalScreenCount();
    if (total < 1) total = 1;
    if (lockCarData()) {
        int s = (int)carData.currentScreen + direction;
        if (s < 0) s = total - 1;
        if (s >= total) s = 0;
        carData.currentScreen = (uint8_t)s;
        unlockCarData();
    }
}

void resetTripAverage() {
    if (lockCarData()) {
        carData.totalDistanceKm = 0.0f;
        carData.totalFuelLiters = 0.0f;
        carData.avgKmL = 0.0f;
        carData.tripTimeSeconds = 0;
        carData.tripResetFlag = true;
        carData.tripResetTimestamp = millis();
        unlockCarData();
    }
    Serial.println(F("[TRIP] Trip + tempo zerados (ODO/HRS preservados)"));
}

// ============================================================
// Persistência NVS (Preferences) para Trip Data
// ============================================================
#include <Preferences.h>
static Preferences tripNVS;

void saveTripToNVS() {
    float dist = 0, fuel = 0, odo = 0, eng = 0;
    unsigned long tsec = 0;

    if (lockCarData(50)) {
        // Merge distância da sessão no odômetro base antes de gravar
        carData.odometerKm += carData.odoSessionKm;
        carData.odoSessionKm = 0.0f;
        dist = carData.totalDistanceKm;
        fuel = carData.totalFuelLiters;
        odo  = carData.odometerKm;
        eng  = carData.engineHours;
        tsec = carData.tripTimeSeconds;
        unlockCarData();
    } else {
        return;
    }

    tripNVS.begin("trip", false);
    tripNVS.putFloat("distKm", dist);
    tripNVS.putFloat("fuelL",  fuel);
    tripNVS.putFloat("odoKm",  odo);
    tripNVS.putFloat("engH",   eng);
    tripNVS.putULong("tripSec", tsec);
    tripNVS.end();
    Serial.println(F("[NVS] Trip + ODO salvo"));
}

void loadTripFromNVS() {
    tripNVS.begin("trip", false); // read/write para suportar migração de versão
    uint8_t odoVer = tripNVS.getUChar("odoVer", 0);
    float dist = tripNVS.getFloat("distKm", 0.0f);
    float fuel = tripNVS.getFloat("fuelL",  0.0f);
    float odo  = tripNVS.getFloat("odoKm",  278534.0f);  // Base alinhada: 278534 km
    float eng  = tripNVS.getFloat("engH",   0.0f);
    unsigned long tsec = tripNVS.getULong("tripSec", 0);

    // Migração única para o odômetro solicitado pelo usuário (278534 km)
    if (odoVer < 3) {
        odo = 278534.0f;
        tripNVS.putFloat("odoKm", odo);
        tripNVS.putUChar("odoVer", 3);
    }
    tripNVS.end();

    if (lockCarData()) {
        carData.totalDistanceKm = dist;
        carData.totalFuelLiters = fuel;
        carData.odometerKm      = odo;
        carData.odoSessionKm    = 0.0f;
        carData.engineHours     = eng;
        carData.tripTimeSeconds = tsec;
        if (fuel > 0.001f) {
            carData.avgKmL = dist / fuel;
        }
        unlockCarData();
    }
    Serial.printf("[NVS] ODO: %.0f km | Hrs: %.1f h | Trip: %.1f km\n", odo, eng, dist);
}

// ============================================================
// Helpers de Decodificação
// ============================================================

int16_t decodeS16BE(uint8_t hi, uint8_t lo) {
    return (int16_t)((hi << 8) | lo);
}

uint16_t decodeU16BE(uint8_t hi, uint8_t lo) {
    return (uint16_t)((hi << 8) | lo);
}

const char* gearName(int8_t gear) {
    switch (gear) {
        case -2: return "P";
        case -1: return "R";
        case  0: return "N";
        default:
            static char buf[3];
            snprintf(buf, sizeof(buf), "%d", gear);
            return buf;
    }
}

bool hasActiveAlert(const CarData &d) {
    if (d.engineTemp > ENGINE_TEMP_WARNING) return true;
    if (d.oilPressure > 0 && d.oilPressure < OIL_PRESS_MIN && d.rpm > 1000) return true;
    if (d.oilTemp > OIL_TEMP_WARNING) return true;
    for (int i = 0; i < 8; i++) {
        if (d.egt[i] > EGT_WARNING && !d.egtError[i]) return true;
    }
    return false;
}
