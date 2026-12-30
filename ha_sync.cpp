// ============================================================
// ha_sync.cpp — Sincronização automática com Home Assistant
// ============================================================
// Executado apenas na chegada em casa (pré-sleep).
// Desativa BT, testa WiFi ("salim") por até 3.5s.
// Se conectar, envia JSON via Webhook HTTP e desliga WiFi.
// Se não encontrar o WiFi (fora de casa), aborta imediatamente.
// ============================================================
#include "ha_sync.h"
#include "config.h"
#include "data_store.h"
#include <WiFi.h>
#include <HTTPClient.h>

void syncHomeAssistant() {
#if HA_ENABLED
    Serial.println(F("[HA] Verificando WiFi para sincronizar com Home Assistant..."));

    // Desativa Bluetooth para liberar heap e evitar conflito de rádio
    btStop();
    delay(50);

    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - start < HA_CONNECT_TIMEOUT_MS)) {
        delay(100);
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.println(F("[HA] Conectado ao WiFi de casa! Enviando telemetria..."));
        HTTPClient http;
        http.begin(HA_WEBHOOK_URL);
        http.setTimeout(3000); // 3 segundos timeout maximo para nao travar o sleep
        http.addHeader("Content-Type", "application/json");

        CarData d = readCarData();
        char payload[230];
        snprintf(payload, sizeof(payload),
            "{\"odometer_km\":%.1f,\"trip_km\":%.1f,\"fuel_liters\":%.2f,\"avg_kml\":%.1f,\"engine_hours\":%.1f,\"trip_sec\":%lu,\"ethanol_percent\":%.1f,\"fuel_temp\":%.1f}",
            d.odometerKm + d.odoSessionKm,
            d.totalDistanceKm,
            d.totalFuelLiters,
            d.avgKmL,
            d.engineHours,
            d.tripTimeSeconds,
            d.ethanolPercent,
            d.fuelTemp
        );

        int code = http.POST(payload);
        if (code > 0) {
            Serial.printf("[HA] Webhook enviado com sucesso! HTTP Code: %d\n", code);
        } else {
            Serial.printf("[HA] Falha no envio HTTP: %s\n", http.errorToString(code).c_str());
        }
        http.end();
    } else {
        Serial.println(F("[HA] Fora de casa (WiFi nao encontrado). Pulando sincronizacao."));
    }

    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
#endif
}
