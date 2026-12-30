// ============================================================
// layout_config.cpp — Persistência NVS + Defaults + HTTP Parser
// ============================================================
#include "layout_config.h"
#include "data_store.h"
#include <Preferences.h>
#include <stddef.h>

static DashboardConfig   activeConfig;
static DashboardConfig   scratchConfig; // Único buffer compartilhado (economiza ~18 KB DRAM!)
static SemaphoreHandle_t configMutex = NULL;
static Preferences       layoutNVS;

volatile int8_t configPreviewScreen = -1;
volatile bool   configPreviewSim    = false;

// ============================================================
// CRC-16 (CCITT-FALSE) para integridade do blob NVS
// ============================================================
static uint16_t calcCrc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void addWidget(ScreenConfig &s, uint8_t metric, int16_t x, int16_t y,
                      uint8_t font, uint8_t decimals, uint8_t flags,
                      const char *prefix, const char *suffix,
                      uint8_t warnMode = WARN_OFF, float warnVal = 0.0f) {
    if (s.numWidgets >= MAX_WIDGETS_PER_SCR) return;
    WidgetConfig &w = s.widgets[s.numWidgets++];
    memset(&w, 0, sizeof(w));
    w.metric    = metric;
    w.x         = x;
    w.y         = y;
    w.font      = font;
    w.decimals  = decimals;
    w.flags     = flags;
    w.warnMode  = warnMode;
    w.warnValue = warnVal;
    if (prefix) strncpy(w.prefix, prefix, sizeof(w.prefix) - 1);
    if (suffix) strncpy(w.suffix, suffix, sizeof(w.suffix) - 1);
}

// ============================================================
// Layout Padrão de Fábrica (idêntico às 7 telas da v2.1)
// ============================================================
void loadDefaultDashboardConfig(DashboardConfig &cfg) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic   = DASH_CFG_MAGIC;
    cfg.version = DASH_CFG_VERSION;

    cfg.global.injectorFlowCcMin  = INJECTOR_FLOW_CC_MIN;
    cfg.global.injectorRatedDpBar = INJECTOR_RATED_DP_BAR;
    cfg.global.injectorDeadTimeMs = INJECTOR_DEAD_TIME_MS;
    cfg.global.speedCalFactor     = SPEED_CALIBRATION_FACTOR;
    cfg.global.egtWarningC        = 700.0f;
    cfg.global.engineTempWarnC    = ENGINE_TEMP_WARNING;
    cfg.global.oilTempWarnC       = OIL_TEMP_WARNING;
    cfg.global.oilPressMinBar     = OIL_PRESS_MIN;
    cfg.global.oledContrast       = 255;
    cfg.global.deepSleepSec       = DEEP_SLEEP_TIMEOUT_MS / 1000;

    cfg.numScreens = 7;

    // Tela 0 — Principal (RPM, Gear, MAP, Lambda)
    {
        ScreenConfig &s = cfg.screens[0];
        strncpy(s.name, "Principal", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_RPM,    0,  13, FONT_HELVB14, 0, WFLAG_SUFFIX_TOP, "", "rpm");
        addWidget(s, METRIC_GEAR,   97, 13, FONT_HELVB14, 0, 0,                "", "");
        addWidget(s, METRIC_MAP,    0,  30, FONT_HELVB12, 2, 0,                "", "bar");
        addWidget(s, METRIC_LAMBDA, 60, 30, FONT_HELVB12, 2, 0,                "", "O2");
    }

    // Tela 1 — Temperaturas (ET, OT, AT, FT)
    {
        ScreenConfig &s = cfg.screens[1];
        strncpy(s.name, "Temperaturas", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_ENGINE_TEMP, 0,  13, FONT_HELVB14, 0, WFLAG_PREFIX_TOP | WFLAG_BLINK_WARN, "et", "", WARN_ABOVE, ENGINE_TEMP_WARNING);
        addWidget(s, METRIC_OIL_TEMP,    60, 13, FONT_HELVB14, 0, WFLAG_PREFIX_TOP | WFLAG_BLINK_WARN, "ot", "", WARN_ABOVE, OIL_TEMP_WARNING);
        addWidget(s, METRIC_AIR_TEMP,    0,  30, FONT_HELVB12, 0, WFLAG_PREFIX_TOP, "at", "");
        addWidget(s, METRIC_FUEL_TEMP,   60, 30, FONT_HELVB12, 0, WFLAG_PREFIX_TOP, "ft", "");
    }

    // Tela 2 — EGT (6 canais)
    {
        ScreenConfig &s = cfg.screens[2];
        strncpy(s.name, "EGT 1-6", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_EGT_1, 0,  12, FONT_HELVB10, 0, 0, "1", "");
        addWidget(s, METRIC_EGT_2, 38, 12, FONT_HELVB10, 0, 0, "2", "");
        addWidget(s, METRIC_EGT_3, 76, 12, FONT_HELVB10, 0, 0, "3", "");
        addWidget(s, METRIC_EGT_4, 0,  28, FONT_HELVB10, 0, 0, "4", "");
        addWidget(s, METRIC_EGT_5, 38, 28, FONT_HELVB10, 0, 0, "5", "");
        addWidget(s, METRIC_EGT_6, 76, 28, FONT_HELVB10, 0, 0, "6", "");
    }

    // Tela 3 — Consumo + Trip
    {
        ScreenConfig &s = cfg.screens[3];
        strncpy(s.name, "Consumo", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_FUEL_AUTO,  0,  13, FONT_HELVB14, 1, WFLAG_SUFFIX_TOP, "", "");
        addWidget(s, METRIC_AVG_KML,    68, 13, FONT_HELVB14, 1, WFLAG_PREFIX_TOP, "avg", "");
        addWidget(s, METRIC_FUEL_USED,  0,  30, FONT_HELVB12, 1, WFLAG_PREFIX_TOP, "usd", "L");
        addWidget(s, METRIC_INJ_TIME_A, 68, 30, FONT_HELVB12, 1, WFLAG_PREFIX_TOP, "inj", "ms");
    }

    // Tela 4 — Pressões (OP, FP, WP)
    {
        ScreenConfig &s = cfg.screens[4];
        strncpy(s.name, "Pressoes", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_OIL_PRESS,   0,  13, FONT_HELVB14, 1, WFLAG_PREFIX_TOP | WFLAG_BLINK_WARN, "op", "", WARN_BELOW, OIL_PRESS_MIN);
        addWidget(s, METRIC_FUEL_PRESS,  60, 13, FONT_HELVB14, 1, WFLAG_PREFIX_TOP, "fp", "");
        addWidget(s, METRIC_WATER_PRESS, 0,  30, FONT_HELVB12, 1, WFLAG_PREFIX_TOP, "wp", "");
    }

    // Tela 5 — Motor (Speed, Battery, Advance, Ethanol)
    {
        ScreenConfig &s = cfg.screens[5];
        strncpy(s.name, "Motor", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_SPEED,       0,  13, FONT_HELVB14, 0, WFLAG_SUFFIX_TOP, "", "km/h");
        addWidget(s, METRIC_BATTERY,     68, 13, FONT_HELVB14, 1, WFLAG_SUFFIX_TOP, "", "V");
        addWidget(s, METRIC_ADVANCE,     0,  30, FONT_HELVB12, 1, WFLAG_PREFIX_TOP, "av", "o");
        addWidget(s, METRIC_ETHANOL_PCT, 56, 30, FONT_HELVB12, 0, WFLAG_PREFIX_TOP, "eth", "%");
    }

    // Tela 6 — Odômetro + Horímetro
    {
        ScreenConfig &s = cfg.screens[6];
        strncpy(s.name, "Odometro", sizeof(s.name) - 1);
        s.showStatusBar = 1;
        addWidget(s, METRIC_ODOMETER,     0,  13, FONT_HELVB12, 0, 0, "", "km");
        addWidget(s, METRIC_TRIP_DIST,    0,  30, FONT_5X7,     1, 0, "T:", "");
        addWidget(s, METRIC_TRIP_TIME,    52, 30, FONT_5X7,     0, 0, "", "");
        addWidget(s, METRIC_ENGINE_HOURS, 90, 30, FONT_5X7,     1, 0, "H:", "");
    }

    cfg.crc16 = calcCrc16((const uint8_t *)&cfg, offsetof(DashboardConfig, crc16));
}

static void sanitizeConfig(DashboardConfig &cfg) {
    cfg.magic   = DASH_CFG_MAGIC;
    cfg.version = DASH_CFG_VERSION;

    if (cfg.numScreens < 1) cfg.numScreens = 1;
    if (cfg.numScreens > MAX_CUSTOM_SCREENS) cfg.numScreens = MAX_CUSTOM_SCREENS;

    if (cfg.global.injectorFlowCcMin < 100.0f || cfg.global.injectorFlowCcMin > 5000.0f)
        cfg.global.injectorFlowCcMin = INJECTOR_FLOW_CC_MIN;
    if (cfg.global.injectorRatedDpBar < 1.0f || cfg.global.injectorRatedDpBar > 10.0f)
        cfg.global.injectorRatedDpBar = INJECTOR_RATED_DP_BAR;
    if (cfg.global.injectorDeadTimeMs < 0.0f || cfg.global.injectorDeadTimeMs > 5.0f)
        cfg.global.injectorDeadTimeMs = INJECTOR_DEAD_TIME_MS;
    if (cfg.global.speedCalFactor < 0.5f || cfg.global.speedCalFactor > 1.5f)
        cfg.global.speedCalFactor = SPEED_CALIBRATION_FACTOR;
    if (cfg.global.deepSleepSec < 5)   cfg.global.deepSleepSec = 5;
    if (cfg.global.deepSleepSec > 600) cfg.global.deepSleepSec = 600;

    for (uint8_t s = 0; s < cfg.numScreens; s++) {
        cfg.screens[s].name[sizeof(cfg.screens[s].name) - 1] = '\0';
        cfg.screens[s].showStatusBar = cfg.screens[s].showStatusBar ? 1 : 0;
        if (cfg.screens[s].numWidgets > MAX_WIDGETS_PER_SCR) {
            cfg.screens[s].numWidgets = MAX_WIDGETS_PER_SCR;
        }
        for (uint8_t w = 0; w < cfg.screens[s].numWidgets; w++) {
            WidgetConfig &wc = cfg.screens[s].widgets[w];
            if (wc.metric >= METRIC_COUNT) wc.metric = METRIC_RPM;
            if (wc.font >= FONT_COUNT)     wc.font = FONT_6X10;
            if (wc.decimals > 2)           wc.decimals = 2;
            if (wc.x < 0)                  wc.x = 0;
            if (wc.x > 127)                wc.x = 127;
            if (wc.y < 0)                  wc.y = 0;
            if (wc.y > 32)                 wc.y = 32;
            if (wc.warnMode > WARN_BELOW)  wc.warnMode = WARN_OFF;
            if (wc.style >= WSTYLE_COUNT)  wc.style = WSTYLE_TEXT;
            if (wc.barW < 8)               wc.barW = 60;
            if (wc.barW > 128)             wc.barW = 128;
            if (wc.barH < 3)               wc.barH = 6;
            if (wc.barH > 32)              wc.barH = 32;
            if (wc.maxVal <= wc.minVal)    { wc.minVal = 0.0f; wc.maxVal = 100.0f; }
            wc.prefix[sizeof(wc.prefix) - 1] = '\0';
            wc.suffix[sizeof(wc.suffix) - 1] = '\0';
        }
    }

    cfg.crc16 = calcCrc16((const uint8_t *)&cfg, offsetof(DashboardConfig, crc16));
}

// ============================================================
// Inicialização + NVS Load/Save
// ============================================================
void initLayoutConfig() {
    configMutex = xSemaphoreCreateMutex();

    bool valid = false;

    memset(&scratchConfig, 0, sizeof(DashboardConfig));
    layoutNVS.begin("dashcfg", true);
    size_t len = layoutNVS.getBytesLength("blob");
    if (len == sizeof(DashboardConfig)) {
        layoutNVS.getBytes("blob", &scratchConfig, sizeof(DashboardConfig));
        uint16_t expectedCrc = calcCrc16((const uint8_t *)&scratchConfig, offsetof(DashboardConfig, crc16));
        if (scratchConfig.magic == DASH_CFG_MAGIC &&
            scratchConfig.version == DASH_CFG_VERSION &&
            scratchConfig.crc16 == expectedCrc) {
            valid = true;
        }
    }
    layoutNVS.end();

    if (valid) {
        sanitizeConfig(scratchConfig);
        activeConfig = scratchConfig;
        Serial.printf("[CFG] Layout carregado do NVS (%u telas)\n", activeConfig.numScreens);
    } else {
        loadDefaultDashboardConfig(activeConfig);
        Serial.printf("[CFG] Layout padrao carregado (%u telas)\n", activeConfig.numScreens);
    }
}

void copyDashboardConfig(DashboardConfig *dst) {
    if (!dst) return;
    if (configMutex && xSemaphoreTake(configMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        *dst = activeConfig;
        xSemaphoreGive(configMutex);
    } else {
        loadDefaultDashboardConfig(*dst);
    }
}

bool copyScreenConfig(uint8_t idx, ScreenConfig *dst, GlobalConfig *outGlobal, uint8_t *outNumScreens) {
    bool ok = false;
    if (configMutex && xSemaphoreTake(configMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (outGlobal)     *outGlobal     = activeConfig.global;
        if (outNumScreens) *outNumScreens = activeConfig.numScreens;
        if (dst && idx < activeConfig.numScreens) {
            *dst = activeConfig.screens[idx];
            ok = true;
        }
        xSemaphoreGive(configMutex);
    }
    return ok;
}

GlobalConfig getGlobalConfig() {
    GlobalConfig g;
    if (configMutex && xSemaphoreTake(configMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        g = activeConfig.global;
        xSemaphoreGive(configMutex);
    } else {
        g.injectorFlowCcMin  = INJECTOR_FLOW_CC_MIN;
        g.injectorRatedDpBar = INJECTOR_RATED_DP_BAR;
        g.injectorDeadTimeMs = INJECTOR_DEAD_TIME_MS;
        g.speedCalFactor     = SPEED_CALIBRATION_FACTOR;
        g.egtWarningC        = 700.0f;
        g.engineTempWarnC    = ENGINE_TEMP_WARNING;
        g.oilTempWarnC       = OIL_TEMP_WARNING;
        g.oilPressMinBar     = OIL_PRESS_MIN;
        g.oledContrast       = 255;
        g.deepSleepSec       = DEEP_SLEEP_TIMEOUT_MS / 1000;
    }
    return g;
}

uint8_t getTotalScreenCount() {
    uint8_t n = 7;
    if (configMutex && xSemaphoreTake(configMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        n = activeConfig.numScreens;
        xSemaphoreGive(configMutex);
    }
    return n + 1; // +1 para a tela OTA/Config fixa no final
}

bool setDashboardConfig(const DashboardConfig &cfg, bool persistToNvs) {
    if (&cfg != &scratchConfig) {
        scratchConfig = cfg;
    }
    sanitizeConfig(scratchConfig);

    if (configMutex && xSemaphoreTake(configMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        activeConfig = scratchConfig;
        xSemaphoreGive(configMutex);
    } else {
        return false;
    }

    // Garante que currentScreen não fique fora do range
    uint8_t total = scratchConfig.numScreens + 1;
    if (lockCarData(10)) {
        if (carData.currentScreen >= total) {
            carData.currentScreen = total - 1;
        }
        unlockCarData();
    }

    if (persistToNvs) {
        layoutNVS.begin("dashcfg", false);
        size_t written = layoutNVS.putBytes("blob", &scratchConfig, sizeof(DashboardConfig));
        layoutNVS.end();
        Serial.printf("[CFG] Layout salvo no NVS (%u bytes, %u telas)\n",
                      (unsigned)written, scratchConfig.numScreens);
        return (written == sizeof(DashboardConfig));
    }

    Serial.printf("[CFG] Layout aplicado em RAM (%u telas)\n", scratchConfig.numScreens);
    return true;
}

void resetDashboardConfig() {
    loadDefaultDashboardConfig(scratchConfig);
    setDashboardConfig(scratchConfig, true);
}

// ============================================================
// Serialização JSON (para GET /api/config)
// ============================================================
static void appendJsonEscaped(String &out, const char *s) {
    out += '"';
    for (size_t i = 0; s[i] != '\0'; i++) {
        char c = s[i];
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if ((uint8_t)c >= 0x20) {
            out += c;
        }
    }
    out += '"';
}

String serializeConfigToJson(const DashboardConfig &cfg) {
    String j;
    j.reserve(8192);
    char buf[160];

    j += F("{\"version\":");
    j += cfg.version;
    j += F(",\"global\":{");
    snprintf(buf, sizeof(buf),
             "\"injFlow\":%.1f,\"injDp\":%.2f,\"injDead\":%.2f,\"spdCal\":%.4f,"
             "\"egtWarn\":%.0f,\"engWarn\":%.0f,\"oilWarn\":%.0f,\"oilMin\":%.2f,"
             "\"contrast\":%u,\"sleepSec\":%u",
             cfg.global.injectorFlowCcMin,
             cfg.global.injectorRatedDpBar,
             cfg.global.injectorDeadTimeMs,
             cfg.global.speedCalFactor,
             cfg.global.egtWarningC,
             cfg.global.engineTempWarnC,
             cfg.global.oilTempWarnC,
             cfg.global.oilPressMinBar,
             cfg.global.oledContrast,
             cfg.global.deepSleepSec);
    j += buf;
    j += F("},\"screens\":[");

    for (uint8_t s = 0; s < cfg.numScreens; s++) {
        if (s > 0) j += ',';
        const ScreenConfig &sc = cfg.screens[s];
        j += F("{\"name\":");
        appendJsonEscaped(j, sc.name);
        j += F(",\"statusBar\":");
        j += (sc.showStatusBar ? F("true") : F("false"));
        j += F(",\"widgets\":[");

        for (uint8_t w = 0; w < sc.numWidgets; w++) {
            if (w > 0) j += ',';
            const WidgetConfig &wc = sc.widgets[w];
            snprintf(buf, sizeof(buf),
                     "{\"m\":%u,\"x\":%d,\"y\":%d,\"f\":%u,\"d\":%u,\"fl\":%u,\"wm\":%u,\"wv\":%.2f,\"st\":%u,\"bw\":%u,\"bh\":%u,\"mn\":%.2f,\"mx\":%.2f,\"p\":",
                     wc.metric, wc.x, wc.y, wc.font, wc.decimals, wc.flags, wc.warnMode, wc.warnValue,
                     wc.style, wc.barW, wc.barH, wc.minVal, wc.maxVal);
            j += buf;
            appendJsonEscaped(j, wc.prefix);
            j += F(",\"s\":");
            appendJsonEscaped(j, wc.suffix);
            j += '}';
        }
        j += F("]}");
    }
    j += F("]}");
    return j;
}

// ============================================================
// Parser Compacto por Linhas (para POST /api/apply e /api/save)
// ============================================================
// Formato (separador '|'):
//   G|injFlow|injDp|injDead|spdCal|egtWarn|engWarn|oilWarn|oilMin|contrast|sleepSec
//   S|scrIdx|name|statusBar
//   W|scrIdx|metric|x|y|font|dec|flags|warnMode|warnVal|prefix|suffix
// ============================================================
static int splitPipe(const String &line, String parts[], int maxParts) {
    int count = 0;
    int start = 0;
    while (count < maxParts) {
        int idx = line.indexOf('|', start);
        if (idx < 0) {
            parts[count++] = line.substring(start);
            break;
        }
        parts[count++] = line.substring(start, idx);
        start = idx + 1;
    }
    return count;
}

bool parseCompactConfig(const String &body, DashboardConfig &out) {
    loadDefaultDashboardConfig(out);
    out.numScreens = 0;
    for (uint8_t s = 0; s < MAX_CUSTOM_SCREENS; s++) {
        memset(&out.screens[s], 0, sizeof(ScreenConfig));
    }

    int pos = 0;
    int len = body.length();
    bool gotAnyScreen = false;
    String tok[18];

    while (pos < len) {
        int nl = body.indexOf('\n', pos);
        if (nl < 0) nl = len;
        String line = body.substring(pos, nl);
        pos = nl + 1;
        line.trim();
        if (line.length() == 0) continue;

        int n = splitPipe(line, tok, 18);
        if (n < 2) continue;

        if (tok[0] == "G" && n >= 11) {
            out.global.injectorFlowCcMin  = tok[1].toFloat();
            out.global.injectorRatedDpBar = tok[2].toFloat();
            out.global.injectorDeadTimeMs = tok[3].toFloat();
            out.global.speedCalFactor     = tok[4].toFloat();
            out.global.egtWarningC        = tok[5].toFloat();
            out.global.engineTempWarnC    = tok[6].toFloat();
            out.global.oilTempWarnC       = tok[7].toFloat();
            out.global.oilPressMinBar     = tok[8].toFloat();
            out.global.oledContrast       = (uint8_t)constrain(tok[9].toInt(), 0, 255);
            out.global.deepSleepSec       = (uint16_t)constrain(tok[10].toInt(), 5, 600);
        } else if (tok[0] == "S" && n >= 4) {
            int idx = tok[1].toInt();
            if (idx >= 0 && idx < (int)MAX_CUSTOM_SCREENS) {
                ScreenConfig &sc = out.screens[idx];
                memset(&sc, 0, sizeof(ScreenConfig));
                strncpy(sc.name, tok[2].c_str(), sizeof(sc.name) - 1);
                sc.showStatusBar = (tok[3].toInt() != 0) ? 1 : 0;
                if ((uint8_t)(idx + 1) > out.numScreens) {
                    out.numScreens = (uint8_t)(idx + 1);
                }
                gotAnyScreen = true;
            }
        } else if (tok[0] == "W" && n >= 12) {
            int sIdx = tok[1].toInt();
            if (sIdx >= 0 && sIdx < (int)MAX_CUSTOM_SCREENS) {
                ScreenConfig &sc = out.screens[sIdx];
                if (sc.numWidgets < MAX_WIDGETS_PER_SCR) {
                    WidgetConfig &wc = sc.widgets[sc.numWidgets++];
                    memset(&wc, 0, sizeof(WidgetConfig));
                    wc.metric    = (uint8_t)tok[2].toInt();
                    wc.x         = (int16_t)tok[3].toInt();
                    wc.y         = (int16_t)tok[4].toInt();
                    wc.font      = (uint8_t)tok[5].toInt();
                    wc.decimals  = (uint8_t)tok[6].toInt();
                    wc.flags     = (uint8_t)tok[7].toInt();
                    wc.warnMode  = (uint8_t)tok[8].toInt();
                    wc.warnValue = tok[9].toFloat();
                    strncpy(wc.prefix, tok[10].c_str(), sizeof(wc.prefix) - 1);
                    strncpy(wc.suffix, tok[11].c_str(), sizeof(wc.suffix) - 1);
                    if (n >= 17) {
                        wc.style  = (uint8_t)tok[12].toInt();
                        wc.barW   = (uint8_t)tok[13].toInt();
                        wc.barH   = (uint8_t)tok[14].toInt();
                        wc.minVal = tok[15].toFloat();
                        wc.maxVal = tok[16].toFloat();
                    } else {
                        wc.style  = WSTYLE_TEXT;
                        wc.barW   = 60;
                        wc.barH   = 6;
                        wc.minVal = 0.0f;
                        wc.maxVal = 100.0f;
                    }
                }
            }
        }
    }

    if (!gotAnyScreen || out.numScreens == 0) {
        return false;
    }

    sanitizeConfig(out);
    return true;
}
