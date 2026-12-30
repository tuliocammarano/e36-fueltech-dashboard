// ============================================================
// E36 FuelTech Dashboard & Gateway v2.0
// ============================================================
//
// Arquitetura Dual-Core FreeRTOS:
//
//   Core 1 (Alta Prioridade):
//     CAN Task — Polling assíncrono do MCP2515, decoder FTCAN 2.0,
//     cálculo de consumo com EMA, emulação SwitchPanel.
//
//   Core 0 (Menor Prioridade):
//     HMI Task — Display OLED SSD1305 128x32 (~20 FPS),
//     Bluetooth Classic SPP (RealDash Gateway), botões físicos.
//     Loop Arduino — ArduinoOTA, gerenciamento WiFi Track/Pit Mode.
//
//   Sincronização:
//     CarData (Single Source of Truth) protegida por FreeRTOS Mutex.
//     CAN Task escreve → HMI Task e Loop leem via snapshot.
//
// Hardware:
//   ESP32 DevKit V1 (WROOM, 4MB Flash)
//   MCP2515 + TJA1050 (Hardware SPI: GPIO 18/19/23/5)
//   OLED SSD1305 128x32 (Software SPI: GPIO 13/14/15/27/33)
//   2x Push Buttons (GPIO 26/25)
//
// Protocolo CAN: FTCAN 2.0 (FuelTech proprietário) @ 1 Mbps
// Protocolo BT:  RealDash CAN (Protocol 44 — Binary Native)
//
// ============================================================

#include <Arduino.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include "config.h"
#include "data_store.h"
#include "layout_config.h"
#include "can_reader.h"
#include "display_manager.h"
#include "bt_controller.h"
#include "ota_manager.h"
#include "ha_sync.h"

// ============================================================
// Task Handles
// ============================================================
TaskHandle_t canTaskHandle = NULL;
TaskHandle_t hmiTaskHandle = NULL;

// Handshake cooperativo de pausa (evita vTaskSuspend segurando mutex/SPI!)
static volatile bool canPauseReq = false;
static volatile bool canPaused   = false;
static volatile bool hmiPauseReq = false;
static volatile bool hmiPaused   = false;

bool pauseCANTaskSafely() {
    if (canTaskHandle == NULL) return true;
    canPauseReq = true;
    unsigned long t0 = millis();
    while (!canPaused && (millis() - t0 < 200)) {
        vTaskDelay(1);
    }
    if (canPaused) {
        Serial.println(F("[CAN] Task pausada cooperativamente"));
        return true;
    }
    Serial.println(F("[CAN] ERRO: timeout ao pausar CAN Task"));
    return false;
}

static bool pauseHMITaskSafely() {
    if (hmiTaskHandle == NULL) return true;
    hmiPauseReq = true;
    unsigned long t0 = millis();
    while (!hmiPaused && (millis() - t0 < 200)) {
        vTaskDelay(1);
    }
    if (!hmiPaused) {
        Serial.println(F("[HMI] ERRO: timeout ao pausar HMI Task"));
        return false;
    }
    return true;
}

// ============================================================
// CAN Task — Core 1 (Alta Prioridade)
// ============================================================
void canTask(void *parameter) {
    unsigned long lastButtonSendMs = 0;

    for (;;) {
        if (canPauseReq) {
            canPaused = true;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        canPaused = false;

        processCANMessages();

        unsigned long now = millis();
        if (now - lastButtonSendMs >= 100) {
            lastButtonSendMs = now;
            sendVirtualButtons();
        }

        vTaskDelay(1);
    }
}

// ============================================================
// HMI Task — Core 0 (Menor Prioridade)
// ============================================================
void hmiTask(void *parameter) {
    unsigned long lastDisplayMs  = 0;
    unsigned long lastBtStreamMs = 0;
    unsigned long lastBtCheckMs  = 0;
    static bool     btnNextDown    = false;
    static unsigned long btnPressAt = 0;
    static unsigned long otaExitHoldAt = 0;

    for (;;) {
        if (hmiPauseReq) {
            hmiPaused = true;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        hmiPaused = false;

        unsigned long now = millis();

        bool btnState = (digitalRead(BTN_NEXT_PIN) == LOW);

        // ---- Guarda OTA: apenas BTN_NEXT_PIN, com grace period 2s + debounce 150ms,
        //      bloqueado durante gravação OTA ativa! ----
        if (ota_mode_active) {
            if (!ota_in_progress && (now - ota_entered_ms > 2000)) {
                if (btnState) {
                    if (otaExitHoldAt == 0) otaExitHoldAt = now;
                    else if (now - otaExitHoldAt >= 150) {
                        Serial.println(F("[OTA] Saida manual pelo botao — voltando para Track Mode..."));
                        setStayOta(false);
                        delay(150);
                        ESP.restart();
                    }
                } else {
                    otaExitHoldAt = 0;
                }
            } else {
                otaExitHoldAt = 0;
            }
        } else {
            otaExitHoldAt = 0;
            if (btnState && !btnNextDown) {
                btnNextDown = true;
                btnPressAt  = now;
                lastCanActivityMs = now; // Interação offline renova timer do Deep Sleep
            }
            else if (!btnState && btnNextDown) {
                unsigned long held = now - btnPressAt;
                lastCanActivityMs = now;
                if (held > 1500) {
                    CarData snap = readCarData();
                    uint8_t otaIdx = getTotalScreenCount() - 1;
                    if (snap.currentScreen == otaIdx) {
                        ota_start_requested = true; // Executa startOTAMode() no Core 1 (loop)
                    } else {
                        resetTripAverage();
                    }
                } else if (held > 50 && held < 1000) {
                    advanceScreen(1);
                }
                btnNextDown = false;
            }
        }

        if (now - lastDisplayMs >= DISPLAY_UPDATE_MS) {
            lastDisplayMs = now;
            updateDisplay();
        }

        if (!ota_mode_active && now - lastBtStreamMs >= BT_LOG_INTERVAL_MS) {
            lastBtStreamMs = now;
            streamTelemetryBT();
        }

        if (!ota_mode_active && now - lastBtCheckMs >= BLE_CHECK_MS) {
            lastBtCheckMs = now;
            checkBTCommands();
        }

        vTaskDelay(1);
    }
}

// ============================================================
// setup()
// ============================================================
void setup() {
    Serial.begin(115200);
    delay(200);
    lastCanActivityMs = millis();

    Serial.println(F("\n\n========================================"));
    Serial.println(F("   E36 Dashboard v2.1 — Dual-Core"));
    Serial.println(F("========================================"));

    // Wake-on-CAN (ext0, GPIO 4 LOW) + Wake-on-Button (ext1, GPIO 26 LOW)
    esp_sleep_enable_ext0_wakeup((gpio_num_t)CAN_INT_WAKEUP_PIN, 0);
    esp_sleep_enable_ext1_wakeup(1ULL << BTN_NEXT_PIN, ESP_EXT1_WAKEUP_ALL_LOW);
    Serial.printf("[BOOT] Wakeup: GPIO %d (CAN/ext0) + GPIO %d (BTN/ext1)\n",
                  CAN_INT_WAKEUP_PIN, BTN_NEXT_PIN);

    esp_sleep_wakeup_cause_t wk = esp_sleep_get_wakeup_cause();
    if (wk == ESP_SLEEP_WAKEUP_EXT0) {
        Serial.println(F("[BOOT] Acordou via CAN interrupt!"));
    } else if (wk == ESP_SLEEP_WAKEUP_EXT1) {
        Serial.println(F("[BOOT] Acordou via botão NEXT!"));
    }

    initDataStore();
    initLayoutConfig();
    loadTripFromNVS();

    bool bootToOta = isStayOtaEnabled();

    // Se acordou pelo botão (e não está em Sticky Wi-Fi), inicia na última tela custom
    if (!bootToOta && wk == ESP_SLEEP_WAKEUP_EXT1) {
        uint8_t wakeScr = (getTotalScreenCount() >= 2) ? (getTotalScreenCount() - 2) : 0;
        if (lockCarData()) {
            carData.currentScreen = wakeScr;
            unlockCarData();
        }
    }

    Serial.println(F("[BOOT] DataStore + Mutex + NVS OK"));

    initDisplay();
    initOTA();

    pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
    pinMode(BTN_PREV_PIN, INPUT_PULLUP);

    if (bootToOta) {
        Serial.println(F("[BOOT] Stay-in-WiFi ATIVO — iniciando direto em Modo Wi-Fi (OTA + Config)!"));
        uint8_t otaIdx = getTotalScreenCount() - 1;
        if (lockCarData()) {
            carData.currentScreen = otaIdx;
            unlockCarData();
        }
        startOTAMode(false); // Sem BT/CAN → heap máxima e Wi-Fi instantâneo!
    } else {
        initCAN();
        xTaskCreatePinnedToCore(
            canTask, "CAN_Task", CAN_TASK_STACK, NULL,
            CAN_TASK_PRIORITY, &canTaskHandle, 1
        );
        Serial.println(F("[BOOT] CAN Task (Core 1) OK"));
        initBluetooth();
    }

    xTaskCreatePinnedToCore(
        hmiTask, "HMI_Task", HMI_TASK_STACK, NULL,
        HMI_TASK_PRIORITY, &hmiTaskHandle, 0
    );
    Serial.println(F("[BOOT] Todas as tasks iniciadas\n"));
}

// ============================================================
// loop() — OTA on-demand + Deep Sleep watchdog
// ============================================================
void loop() {
    // Ativa Modo Wi-Fi / OTA no Core 1 quando solicitado pelo HMI (Core 0)
    if (ota_start_requested && !ota_mode_active) {
        ota_start_requested = false;
        startOTAMode(true);
    }

    if (ota_mode_active) {
        handleOTA();
        delay(1);
        return;
    }

    // ---- Deep Sleep: tempo configurável sem atividade CAN ----
    // Lê lastCanActivityMs ANTES de millis() para evitar underflow unsigned!
    unsigned long sleepTimeoutMs = (unsigned long)getGlobalConfig().deepSleepSec * 1000UL;
    unsigned long lastCan = lastCanActivityMs;
    unsigned long now     = millis();

    if (!ota_mode_active && !ota_start_requested &&
        now >= lastCan && (now - lastCan) > sleepTimeoutMs) {
        Serial.println(F("[POWER] Inativo — pausando tasks, sincronizando e deep sleep..."));
        if (!pauseCANTaskSafely() || !pauseHMITaskSafely()) {
            Serial.println(F("[POWER] Abortando deep sleep (task não confirmou pausa)"));
            canPauseReq = false;
            hmiPauseReq = false;
            lastCanActivityMs = millis();
            delay(10);
            return;
        }
        stopBluetooth();
        syncHomeAssistant();
        saveTripToNVS();
        powerSaveDisplay();
        prepareCANForSleep();
        rtc_gpio_pullup_en((gpio_num_t)CAN_INT_WAKEUP_PIN);
        rtc_gpio_pulldown_dis((gpio_num_t)CAN_INT_WAKEUP_PIN);
        rtc_gpio_pullup_en((gpio_num_t)BTN_NEXT_PIN);
        rtc_gpio_pulldown_dis((gpio_num_t)BTN_NEXT_PIN);
        delay(100);
        esp_deep_sleep_start();
    }

    delay(10);
}

