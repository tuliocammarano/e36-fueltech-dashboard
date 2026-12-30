// ============================================================
// bt_controller.cpp — Bluetooth Classic SPP + RealDash Gateway
// ============================================================
// Protocolo: RealDash CAN (Protocol 44 — Binary Native)
// Frame: [44 33 22 11] [4B frameId] [8B data] [1B checksum]
// Total: 17 bytes por frame.
//
// Downlink: Telemetria → RealDash (20Hz fast / 5Hz slow)
// Uplink: Comandos ← RealDash (troca de tela, botões virtuais)
// ============================================================
#include "bt_controller.h"
#include "data_store.h"
#include <BluetoothSerial.h>

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled! Please run `make menuconfig` to enable it
#endif

// ============================================================
// Instâncias file-scoped
// ============================================================
static BluetoothSerial SerialBT;
static unsigned long buttonReleaseTimers[8] = {0, 0, 0, 0, 0, 0, 0, 0};

// ============================================================
// Inicialização
// ============================================================
void initBluetooth() {
    SerialBT.begin(BT_DEVICE_NAME);
    Serial.printf("[BT] Iniciado como '%s'\n", BT_DEVICE_NAME);
}

void stopBluetooth() {
    SerialBT.end();
    btStop();
    Serial.printf("[BT] Encerrado — Free heap: %u bytes\n", ESP.getFreeHeap());
}

bool isBTConnected() {
    return SerialBT.hasClient();
}

// ============================================================
// RealDash CAN Binary Frame (Protocol 44)
// ============================================================
// Header: 0x44 0x33 0x22 0x11
// FrameID: 4 bytes little-endian (bit 31 = EFF flag para IDs > 0x7FF)
// Data: 8 bytes
// Checksum: soma de todos os 16 bytes anteriores (1 byte)
// ============================================================
static void sendRDBinaryFrame(uint32_t frameId, const uint8_t* data) {
    if (!SerialBT.hasClient()) return;

    // Seta EFF flag para Extended Frame IDs (29-bit)
    if (frameId > 0x7FF) {
        frameId |= 0x80000000;
    }

    uint8_t buf[17];

    // Header RealDash CAN
    buf[0] = 0x44; buf[1] = 0x33; buf[2] = 0x22; buf[3] = 0x11;

    // Frame ID (little-endian)
    buf[4] = frameId & 0xFF;
    buf[5] = (frameId >> 8) & 0xFF;
    buf[6] = (frameId >> 16) & 0xFF;
    buf[7] = (frameId >> 24) & 0xFF;

    // Data payload (8 bytes)
    memcpy(&buf[8], data, 8);

    // Checksum (soma simples dos 16 primeiros bytes)
    uint8_t chk = 0;
    for (int i = 0; i < 16; i++) chk += buf[i];
    buf[16] = chk;

    SerialBT.write(buf, 17);
}

// ============================================================
// Telemetry Streaming (Downlink → RealDash)
// ============================================================
// Frames rápidos (20Hz): dados críticos para o piloto
// Frames lentos (5Hz): temperaturas, EGT, bateria
// ============================================================
void streamTelemetryBT() {
    if (!SerialBT.hasClient()) return;

    // Lê snapshot thread-safe
    CarData d = readCarData();

    // Atualiza flag btConnected para o display
    if (lockCarData(2)) {
        carData.btConnected = true;
        unlockCarData();
    }

    static uint8_t slowCounter = 0;
    slowCounter++;
    if (slowCounter >= 4) slowCounter = 0; // Divide: 20Hz → 5Hz

    uint8_t payload[8];

    // ================================================================
    // FRAMES RÁPIDOS (20 Hz)
    // ================================================================

    // ID 100: RPM, MAP(×1000→bar), TPS(×10), Gear
    payload[0] = d.rpm & 0xFF;
    payload[1] = d.rpm >> 8;
    int16_t rdMap = d.map * 1000;
    payload[2] = rdMap & 0xFF;
    payload[3] = rdMap >> 8;
    int16_t rdTps = d.tps * 10;
    payload[4] = rdTps & 0xFF;
    payload[5] = rdTps >> 8;
    payload[6] = d.gear & 0xFF;
    payload[7] = (d.gear >> 8) & 0xFF;
    sendRDBinaryFrame(100, payload);

    // ID 102: OilPress, FuelPress, WaterPress, BrakePress (×1000→bar)
    int16_t op = d.oilPressure * 1000;
    payload[0] = op & 0xFF; payload[1] = op >> 8;
    int16_t fp = d.fuelPressure * 1000;
    payload[2] = fp & 0xFF; payload[3] = fp >> 8;
    int16_t wp = d.waterPressure * 1000;
    payload[4] = wp & 0xFF; payload[5] = wp >> 8;
    int16_t bp = d.brakePressure * 1000;
    payload[6] = bp & 0xFF; payload[7] = bp >> 8;
    sendRDBinaryFrame(102, payload);

    // ID 103: Lambda(×100), InjA(×100), LambdaCorr(×100), FuelFlow(×10)
    int16_t lam = d.exhaustO2 * 100;
    payload[0] = lam & 0xFF; payload[1] = lam >> 8;
    int16_t injA = d.injTimeA * 100;
    payload[2] = injA & 0xFF; payload[3] = injA >> 8;
    int16_t lCorr = d.lambdaCorrection * 100;
    payload[4] = lCorr & 0xFF; payload[5] = lCorr >> 8;
    int16_t fFlow = d.fuelFlowTotal * 10;
    payload[6] = fFlow & 0xFF; payload[7] = fFlow >> 8;
    sendRDBinaryFrame(103, payload);

    // ID 107: DutyA(×10), DutyB(×10), Fan, WGPress(×1000)
    uint16_t duA = d.dutyA * 10;
    payload[0] = duA & 0xFF; payload[1] = duA >> 8;
    payload[2] = 0; payload[3] = 0; // DutyB
    payload[4] = 0; payload[5] = 0; // Fan
    int16_t wgP = d.wgPressure * 1000;
    payload[6] = wgP & 0xFF; payload[7] = wgP >> 8;
    sendRDBinaryFrame(107, payload);

    // ID 108: DiffFuelPress (placeholder)
    memset(payload, 0, 8);
    sendRDBinaryFrame(108, payload);

    // ID 110: Speed(×10), FuelFlowLPH(×10), FuelEffKML(×10), AvgKmL(×10)
    int16_t spd = d.speed * 10;
    payload[0] = spd & 0xFF; payload[1] = spd >> 8;
    int16_t flph = d.fuelFlowLPH * 10;
    payload[2] = flph & 0xFF; payload[3] = flph >> 8;
    int16_t fkml = d.fuelEffKML * 10;
    payload[4] = fkml & 0xFF; payload[5] = fkml >> 8;
    int16_t avgk = d.avgKmL * 10;
    payload[6] = avgk & 0xFF; payload[7] = avgk >> 8;
    sendRDBinaryFrame(110, payload);

    // ================================================================
    // FRAMES LENTOS (5 Hz) — a cada 4ª chamada
    // ================================================================
    if (slowCounter == 0) {

        // ID 101: EngTemp, AirTemp, OilTemp, TransTemp (×10→°C)
        int16_t engT = d.engineTemp * 10;
        payload[0] = engT & 0xFF; payload[1] = engT >> 8;
        int16_t airT = d.airTemp * 10;
        payload[2] = airT & 0xFF; payload[3] = airT >> 8;
        int16_t oilT = d.oilTemp * 10;
        payload[4] = oilT & 0xFF; payload[5] = oilT >> 8;
        int16_t transT = d.transTemp * 10;
        payload[6] = transT & 0xFF; payload[7] = transT >> 8;
        sendRDBinaryFrame(101, payload);

        // ID 104: EGT 1-4 (°C direto)
        for (int i = 0; i < 4; i++) {
            int16_t ev = (int16_t)d.egt[i];
            payload[i * 2]     = ev & 0xFF;
            payload[i * 2 + 1] = ev >> 8;
        }
        sendRDBinaryFrame(104, payload);

        // ID 105: EGT 5-8 (°C direto)
        for (int i = 0; i < 4; i++) {
            int16_t ev = (int16_t)d.egt[i + 4];
            payload[i * 2]     = ev & 0xFF;
            payload[i * 2 + 1] = ev >> 8;
        }
        sendRDBinaryFrame(105, payload);

        // ID 106: Advance(×10), Battery(×100), Ethanol(×10), FuelTemp(×10)
        int16_t adv = d.advance * 10;
        payload[0] = adv & 0xFF; payload[1] = adv >> 8;
        uint16_t bat = d.battery * 100;
        payload[2] = bat & 0xFF; payload[3] = bat >> 8;
        int16_t eth = d.ethanolPercent * 10;
        payload[4] = eth & 0xFF; payload[5] = eth >> 8;
        int16_t ftmp = d.fuelTemp * 10;
        payload[6] = ftmp & 0xFF; payload[7] = ftmp >> 8;
        sendRDBinaryFrame(106, payload);

        // ID 109: 2-Step(0/1), Antilag/3-Step(0/1)
        uint16_t twoS = d.twoStepState;
        uint16_t threeS = (d.switchState & (1 << 2)) ? 1 : 0;
        payload[0] = twoS & 0xFF;   payload[1] = twoS >> 8;
        payload[2] = threeS & 0xFF; payload[3] = threeS >> 8;
        payload[4] = 0; payload[5] = 0;
        payload[6] = 0; payload[7] = 0;
        sendRDBinaryFrame(109, payload);

        // ID 111: Feedback individual SW1..SW8 (1 byte 0/1 cada — cor dos botões no RealDash)
        for (int b = 0; b < 8; b++) {
            payload[b] = (d.switchState & (1 << b)) ? 1 : 0;
        }
        sendRDBinaryFrame(111, payload);
    }
}

// Máscara de botões Toggle gerenciados no ESP32:
//   Bit 2 (SW3): Antilag / 3-Step
//   Bit 3 (SW4): 2-Step
//   Bit 5 (SW6): Eletroventilador Manual / Cool-down
//   Bit 6 (SW7): Pit Limit / Modo Valet (Manobrista)
//   Bit 7 (SW8): Modo Burnout
// Demais (SW1 Datalogger, SW2 Partida, SW5 Troca Mapa) são momentâneos (auto-release 200ms).
static constexpr uint8_t TOGGLE_BUTTON_MASK =
    (1 << 2) | (1 << 3) | (1 << 5) | (1 << 6) | (1 << 7);

// ============================================================
// BT Command Handler (Uplink ← RealDash)
// ============================================================
// Processa frames RealDash CAN recebidos via BT.
// Suporta:
//   0x800 → Next Screen
//   0x801 → Prev Screen
//   0x500-0x50F → Virtual Buttons ON/OFF/Toggle
// ============================================================
void checkBTCommands() {
    bool connected = SerialBT.hasClient();

    // Atualiza flag de conexão BT
    if (lockCarData(5)) {
        carData.btConnected = connected;

        // Auto-release de botões momentâneos (200ms)
        unsigned long now = millis();
        for (int b = 0; b < 8; b++) {
            if (TOGGLE_BUTTON_MASK & (1 << b)) continue;

            if ((carData.switchState & (1 << b)) &&
                (now - buttonReleaseTimers[b] > 200)) {
                carData.switchState &= ~(1 << b);
            }
        }
        unlockCarData();
    }

    static uint8_t rxBuf[17];
    static uint8_t rxPos = 0;

    if (!connected) {
        rxPos = 0;
        return;
    }

    // Processa frames RealDash CAN (17 bytes) com sincronização byte a byte
    // Header: 0x44 0x33 0x22 0x11 | ID(4B LE) | Data(8B) | Checksum(1B)
    while (SerialBT.available() > 0) {
        uint8_t byteIn = (uint8_t)SerialBT.read();

        if (rxPos == 0) {
            if (byteIn == 0x44) rxBuf[rxPos++] = byteIn;
            continue;
        }
        if (rxPos == 1) {
            if (byteIn == 0x33) rxBuf[rxPos++] = byteIn;
            else rxPos = (byteIn == 0x44) ? 1 : 0;
            continue;
        }
        if (rxPos == 2) {
            if (byteIn == 0x22) rxBuf[rxPos++] = byteIn;
            else rxPos = (byteIn == 0x44) ? 1 : 0;
            continue;
        }
        if (rxPos == 3) {
            if (byteIn == 0x11) rxBuf[rxPos++] = byteIn;
            else rxPos = (byteIn == 0x44) ? 1 : 0;
            continue;
        }

        rxBuf[rxPos++] = byteIn;
        if (rxPos < 17) continue;
        rxPos = 0;

        // Valida checksum (soma simples dos 16 primeiros bytes)
        uint8_t chk = 0;
        for (int i = 0; i < 16; i++) chk += rxBuf[i];
        if (chk != rxBuf[16]) {
            continue;
        }

        uint32_t frameId = rxBuf[4] | ((uint32_t)rxBuf[5] << 8) |
                           ((uint32_t)rxBuf[6] << 16) | ((uint32_t)rxBuf[7] << 24);
        uint32_t cleanId = frameId & 0x1FFFFFFF;

        // ---- Navegação de Tela ----
        if (cleanId == 0x800) {
            advanceScreen(1);
        }
        else if (cleanId == 0x801) {
            advanceScreen(-1);
        }
        // ---- Botões Virtuais do SwitchPanel (0x500..0x50F) ----
        else if (cleanId >= 0x500 && cleanId <= 0x50F && lockCarData(5)) {
            unsigned long nowMs = millis();
            uint8_t btnIdx = (uint8_t)((cleanId - 0x500) >> 1); // 0..7 -> SW1..SW8
            bool isOnCmd   = ((cleanId & 1U) != 0U);            // ímpar = ON, par = OFF
            uint8_t bit    = (uint8_t)(1U << btnIdx);

            if (TOGGLE_BUTTON_MASK & bit) {
                // Botões Toggle no ESP32: alterna no ON com debounce 250ms; ignora release OFF
                if (isOnCmd && (buttonReleaseTimers[btnIdx] == 0 || (nowMs - buttonReleaseTimers[btnIdx] > 250))) {
                    carData.switchState ^= bit;
                    buttonReleaseTimers[btnIdx] = nowMs;
                }
            } else {
                // Botões Momentâneos: SET no ON + renova auto-release; CLEAR no OFF
                if (isOnCmd) {
                    carData.switchState |= bit;
                    buttonReleaseTimers[btnIdx] = nowMs;
                } else {
                    carData.switchState &= (uint8_t)~bit;
                }
            }

            unlockCarData();
        }
    }
}
