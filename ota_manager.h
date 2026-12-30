// ============================================================
// ota_manager.h — OTA + Config HTTP On-Demand + Sticky Wi-Fi
// ============================================================
#ifndef OTA_MANAGER_H
#define OTA_MANAGER_H

// Persistência NVS para manter o ESP32 em Modo Wi-Fi após reboots/OTA
bool isStayOtaEnabled();
bool setStayOta(bool enabled);

// Inicializa WiFi em OFF e configura callbacks OTA.
void initOTA();

// Inicia WiFi + ArduinoOTA + HTTP Config (executar no Core 1 / loop).
void startOTAMode(bool btWasStarted = true);

// Processa OTA + HTTP Config (chamar no loop apenas se ota_mode_active).
void handleOTA();

// Flags cross-core (volatile)
extern volatile bool ota_mode_active;
extern volatile bool ota_in_progress;
extern volatile bool ota_start_requested;
extern volatile unsigned long ota_entered_ms;

// Pausa cooperativa da CAN Task (definida em e36_dashboard_v2.ino)
bool pauseCANTaskSafely();

#endif // OTA_MANAGER_H
