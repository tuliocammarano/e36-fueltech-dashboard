// ============================================================
// ota_manager.cpp — OTA + HTTP Config Server On-Demand
// ============================================================
// Ativado sob demanda (long press na tela OTA / CFG).
// Desliga BT Classic, suspende CAN Task, conecta no Wi-Fi,
// sobe ArduinoOTA (porta 3232) e WebServer HTTP (porta 80)
// para o WebApp configurador_e36_dashboard.html.
// ============================================================
#include "ota_manager.h"
#include "data_store.h"
#include "layout_config.h"
#include "bt_controller.h"
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <WebServer.h>
#include <Preferences.h>

// ============================================================
// Estado global (volatile para segurança cross-core)
// ============================================================
volatile bool ota_mode_active     = false;
volatile bool ota_in_progress     = false;
volatile bool ota_start_requested = false;
volatile unsigned long ota_entered_ms = 0;

bool isStayOtaEnabled() {
    Preferences prefs;
    if (!prefs.begin("ota", true)) return false;
    bool stay = prefs.getBool("stay", false);
    prefs.end();
    return stay;
}

bool setStayOta(bool enabled) {
    Preferences prefs;
    if (!prefs.begin("ota", false)) {
        Serial.println(F("[OTA] ERRO ao abrir NVS 'ota'"));
        return false;
    }
    size_t w = prefs.putBool("stay", enabled);
    prefs.end();
    Serial.printf("[OTA] Stay-in-WiFi = %s (ok=%u)\n", enabled ? "ON" : "OFF", (unsigned)w);
    return (w > 0);
}

static bool otaInitialized        = false;
static bool wifiStarted           = false;
static bool rebootRequested       = false;
static unsigned long rebootAt     = 0;
static unsigned long lastReconnectMs = 0;
static unsigned long lastOtaActivityMs = 0;
static int lastOtaPct             = -1;

#define OTA_IDLE_BATTERY_GUARD_MS  (30UL * 60UL * 1000UL) // 30 min sem atividade → protege bateria 12V

static WebServer       configServer(80);
static DashboardConfig httpCfgBuf; // Único buffer HTTP (economiza ~9 KB DRAM)

// ============================================================
// CORS + Private Network Access (para file:// → http://IP)
// ============================================================
static void sendCorsHeaders() {
    configServer.sendHeader("Access-Control-Allow-Origin", "*");
    configServer.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    configServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
    configServer.sendHeader("Access-Control-Allow-Private-Network", "true");
    configServer.sendHeader("Cache-Control", "no-store");
}

static void handleOptions() {
    sendCorsHeaders();
    configServer.send(204, "text/plain", "");
}

static void setupConfigHttpRoutes() {
    configServer.on("/", HTTP_GET, []() {
        sendCorsHeaders();
        String html = F("<!doctype html><meta charset=utf-8><body style='background:#0f1217;color:#e8edf5;font-family:sans-serif;padding:24px'>"
                        "<h2>E36 Dashboard v2.2 — Modo Wi-Fi (OTA + Config)</h2>"
                        "<p>IP: <b>");
        html += WiFi.localIP().toString();
        html += F("</b> | RSSI: ");
        html += String(WiFi.RSSI());
        html += F(" dBm | Telas configuradas: ");
        html += String(getTotalScreenCount() - 1);
        html += F("</p><p>Abra o arquivo <code>configurador_e36_dashboard.html</code> no navegador e conecte neste IP.</p></body>");
        configServer.send(200, "text/html", html);
    });

    configServer.on("/api/ping", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/ping", HTTP_GET, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        String json = "{\"ok\":true,\"fw\":\"e36_dashboard_v2.3\",\"ip\":\"" +
                      WiFi.localIP().toString() +
                      "\",\"rssi\":" + String(WiFi.RSSI()) +
                      ",\"heap\":" + String(ESP.getFreeHeap()) +
                      ",\"screens\":" + String(getTotalScreenCount() - 1) + "}";
        configServer.send(200, "application/json", json);
    });

    configServer.on("/api/config", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/config", HTTP_GET, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        copyDashboardConfig(&httpCfgBuf);
        configServer.send(200, "application/json", serializeConfigToJson(httpCfgBuf));
    });

    configServer.on("/api/apply", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/apply", HTTP_POST, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        const String& body = configServer.arg("plain");
        if (body.length() == 0 || body.length() > 8192) {
            configServer.send(413, "application/json", "{\"ok\":false,\"err\":\"payload_size\"}");
            return;
        }
        if (!parseCompactConfig(body, httpCfgBuf)) {
            configServer.send(400, "application/json", "{\"ok\":false,\"err\":\"invalid_payload\"}");
            return;
        }
        bool ok = setDashboardConfig(httpCfgBuf, false);
        configServer.send(ok ? 200 : 500, "application/json",
                          ok ? "{\"ok\":true,\"saved\":false}" : "{\"ok\":false,\"err\":\"apply_failed\"}");
    });

    configServer.on("/api/save", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/save", HTTP_POST, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        const String& body = configServer.arg("plain");
        if (body.length() == 0 || body.length() > 8192) {
            configServer.send(413, "application/json", "{\"ok\":false,\"err\":\"payload_size\"}");
            return;
        }
        if (!parseCompactConfig(body, httpCfgBuf)) {
            configServer.send(400, "application/json", "{\"ok\":false,\"err\":\"invalid_payload\"}");
            return;
        }
        bool ok = setDashboardConfig(httpCfgBuf, true);
        configServer.send(ok ? 200 : 500, "application/json",
                          ok ? "{\"ok\":true,\"saved\":true}" : "{\"ok\":false,\"err\":\"nvs_failed\"}");
    });

    configServer.on("/api/preview", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/preview", HTTP_POST, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        int scr = configServer.hasArg("screen") ? configServer.arg("screen").toInt() : -1;
        bool sim = configServer.hasArg("sim") ? (configServer.arg("sim").toInt() != 0) : true;
        configPreviewScreen = (int8_t)scr;
        configPreviewSim    = sim;
        String json = "{\"ok\":true,\"screen\":" + String(scr) + ",\"sim\":" + (sim ? "true" : "false") + "}";
        configServer.send(200, "application/json", json);
    });

    configServer.on("/api/reset", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/reset", HTTP_POST, []() {
        lastOtaActivityMs = millis();
        sendCorsHeaders();
        resetDashboardConfig();
        configPreviewScreen = -1;
        copyDashboardConfig(&httpCfgBuf);
        configServer.send(200, "application/json", serializeConfigToJson(httpCfgBuf));
    });

    configServer.on("/api/reboot", HTTP_OPTIONS, handleOptions);
    configServer.on("/api/reboot", HTTP_POST, []() {
        sendCorsHeaders();
        bool keepWifi = configServer.hasArg("stay") && configServer.arg("stay") == "1";
        setStayOta(keepWifi);
        configServer.send(200, "application/json",
                          keepWifi ? "{\"ok\":true,\"rebooting\":true,\"stay\":true}"
                                   : "{\"ok\":true,\"rebooting\":true,\"stay\":false}");
        rebootRequested = true;
        rebootAt = millis() + 300;
    });

    configServer.onNotFound([]() {
        if (configServer.method() == HTTP_OPTIONS) {
            handleOptions();
            return;
        }
        sendCorsHeaders();
        configServer.send(404, "application/json", "{\"ok\":false,\"err\":\"not_found\"}");
    });
}

// ============================================================
// setupOTAHandlers() — Callbacks (chamado 1x no init)
// ============================================================
static void setupOTAHandlers() {
    ArduinoOTA.setHostname("E36-Dashboard");
    ArduinoOTA.setPassword(OTA_PASSWORD);
    ArduinoOTA.setPort(3232);

    ArduinoOTA.onStart([]() {
        ota_in_progress = true;
        lastOtaPct = -1;
        lastOtaActivityMs = millis();
        configPreviewScreen = -1;
        String type = (ArduinoOTA.getCommand() == U_FLASH)
                      ? "Firmware" : "SPIFFS";
        Serial.printf("\n[OTA] >>> Atualizando %s <<<\n", type.c_str());
        Serial.printf("[OTA] Free heap: %u bytes\n", ESP.getFreeHeap());
    });

    ArduinoOTA.onEnd([]() {
        ota_in_progress = false;
        Serial.println(F("\n[OTA] >>> Atualização completa! Reiniciando... <<<"));
    });

    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
        lastOtaActivityMs = millis();
        if (total == 0) return;
        int pct = (progress * 100) / total;
        if (pct != lastOtaPct) {
            Serial.printf("[OTA] %d%%\r", pct);
            lastOtaPct = pct;
        }
    });

    ArduinoOTA.onError([](ota_error_t error) {
        ota_in_progress = false;
        Serial.printf("\n[OTA] ERRO [%u]: ", error);
        switch (error) {
            case OTA_AUTH_ERROR:    Serial.println("Auth falhou"); break;
            case OTA_BEGIN_ERROR:   Serial.println("Begin falhou"); break;
            case OTA_CONNECT_ERROR: Serial.println("Connect falhou"); break;
            case OTA_RECEIVE_ERROR: Serial.println("Receive falhou"); break;
            case OTA_END_ERROR:     Serial.println("End falhou"); break;
        }
    });
}

// ============================================================
// initOTA() — Boot com WiFi OFF, configura callbacks
// ============================================================
void initOTA() {
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    WiFi.mode(WIFI_OFF);

    setupOTAHandlers();

    Serial.printf("[OTA] Sketch: %u bytes, OTA space: %u bytes\n",
                  ESP.getSketchSize(), ESP.getFreeSketchSpace());
    Serial.println(F("[OTA] Modo On-Demand — WiFi OFF"));
}

// ============================================================
// startOTAMode() — Ativa WiFi + OTA + HTTP Config sob demanda
// ============================================================
void startOTAMode(bool btWasStarted) {
    if (ota_mode_active) return;

    // Mantém em Modo Wi-Fi através de reboots/OTA até sair pelo botão ou WebApp
    setStayOta(true);

    Serial.printf("[OTA] Free heap antes: %u bytes\n", ESP.getFreeHeap());

    // Libera Bluedroid + SPP + rádio compartilhado (se BT foi iniciado)
    if (btWasStarted) {
        stopBluetooth();
    }

    // Pausa CAN Task cooperativamente (fora de qualquer mutex/SPI!)
    pauseCANTaskSafely();

    Serial.printf("[OTA] Free heap após cleanup: %u bytes\n", ESP.getFreeHeap());
    Serial.printf("[OTA] Conectando a '%s'...\n", WIFI_SSID);

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false); // Desativa Modem Sleep para HTTP/OTA sem latência
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    wifiStarted         = true;
    otaInitialized      = false;
    ota_in_progress     = false;
    ota_entered_ms      = millis();
    lastOtaActivityMs   = millis();
    lastReconnectMs     = millis();
    configPreviewScreen = -1;
    ota_mode_active     = true; // Sempre por último após inicializar tudo!

    if (lockCarData()) {
        carData.trackMode = false;
        carData.btConnected = false;
        carData.wifiConnected = false;
        unlockCarData();
    }
}

// ============================================================
// handleOTA() — Loop não-blocante: WiFi → OTA + Config HTTP
// ============================================================
void handleOTA() {
    if (!ota_mode_active) return;

    unsigned long now = millis();

    if (rebootRequested && now >= rebootAt) {
        Serial.println(F("[CFG] Reiniciando ESP32 a pedido do WebApp..."));
        ESP.restart();
    }

    // Proteção de bateria 12V: 30 min sem atividade HTTP/OTA → sai do Sticky Wi-Fi e reinicia
    if (!ota_in_progress && (now - lastOtaActivityMs) > OTA_IDLE_BATTERY_GUARD_MS) {
        Serial.println(F("[OTA] 30 min sem atividade — saindo do Modo Wi-Fi para proteger bateria..."));
        setStayOta(false);
        Serial.flush();
        ESP.restart();
    }

    bool connected = (WiFi.status() == WL_CONNECTED);

    // Aguarda primeira conexão WiFi de forma assíncrona
    if (wifiStarted && !otaInitialized) {
        if (connected) {
            WiFi.setSleep(false);
            ArduinoOTA.begin();
            setupConfigHttpRoutes();
            configServer.begin(80);
            otaInitialized = true;
            lastOtaActivityMs = now;

            if (lockCarData()) {
                carData.wifiConnected = true;
                unlockCarData();
            }

            Serial.printf("[OTA] Pronto! IP: %s  RSSI: %d dBm  Heap: %u B (OTA:3232 + HTTP:80)\n",
                          WiFi.localIP().toString().c_str(), WiFi.RSSI(), ESP.getFreeHeap());
        } else if (now - lastReconnectMs >= 10000) {
            lastReconnectMs = now;
            Serial.println(F("[OTA] Re-tentando conexao WiFi..."));
            WiFi.reconnect();
        }
        return;
    }

    // Mantém status do OLED honesto caso o Wi-Fi oscile
    static unsigned long lastStatusSyncMs = 0;
    if (now - lastStatusSyncMs >= 1000) {
        lastStatusSyncMs = now;
        if (lockCarData(5)) {
            carData.wifiConnected = connected;
            unlockCarData();
        }
        if (!connected && (now - lastReconnectMs >= 10000)) {
            lastReconnectMs = now;
            WiFi.reconnect();
        }
    }

    // Processa pacotes OTA e requisições HTTP do Configurador
    if (otaInitialized && connected) {
        ArduinoOTA.handle();
        if (!ota_in_progress) {
            configServer.handleClient();
        }
    }
}
