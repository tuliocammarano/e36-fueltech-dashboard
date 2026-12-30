// ============================================================
// display_manager.cpp — Motor Dinâmico HMI (U8g2 SSD1305 128x32)
// ============================================================
// Renderiza telas dinamicamente a partir de DashboardConfig
// (salvo no NVS / editável via WebApp Wi-Fi) + tela fixa OTA/Config.
// ============================================================
#include "display_manager.h"
#include "data_store.h"
#include "layout_config.h"
#include "ota_manager.h"
#include <U8g2lib.h>
#include <WiFi.h>
#include <SPI.h>

// ============================================================
// Display SSD1305 128x32 — Software SPI
// ============================================================
static U8G2_SSD1305_128X32_ADAFRUIT_F_4W_SW_SPI u8g2(
    U8G2_R2, OLED_CLK, OLED_MOSI, OLED_CS, OLED_DC, OLED_RESET
);

static uint8_t lastAppliedContrast = 255;

// ============================================================
// Ring buffer leve para Histogramas (até 2 por tela = 128 B RAM)
// ============================================================
#define MAX_HIST_SLOTS  2
#define HIST_POINTS     64

struct HistSlot {
    int8_t        screenIdx;
    int8_t        widgetIdx;
    uint8_t       head;
    uint8_t       count;
    unsigned long lastSampleMs;
    uint8_t       vals[HIST_POINTS]; // 0..255 normalizado
};

static HistSlot histSlots[MAX_HIST_SLOTS] = {
    {-1, -1, 0, 0, 0, {0}},
    {-1, -1, 0, 0, 0, {0}}
};

static HistSlot* getHistSlot(uint8_t screenIdx, uint8_t widgetIdx) {
    for (int i = 0; i < MAX_HIST_SLOTS; i++) {
        if (histSlots[i].screenIdx == (int8_t)screenIdx &&
            histSlots[i].widgetIdx == (int8_t)widgetIdx) {
            return &histSlots[i];
        }
    }
    // Reaproveita slot de outra tela ou livre
    for (int i = 0; i < MAX_HIST_SLOTS; i++) {
        if (histSlots[i].screenIdx != (int8_t)screenIdx) {
            histSlots[i].screenIdx    = (int8_t)screenIdx;
            histSlots[i].widgetIdx    = (int8_t)widgetIdx;
            histSlots[i].head         = 0;
            histSlots[i].count        = 0;
            histSlots[i].lastSampleMs = 0;
            memset(histSlots[i].vals, 0, HIST_POINTS);
            return &histSlots[i];
        }
    }
    return nullptr;
}

static void drawBarOrHistogram(const WidgetConfig &w, uint8_t screenIdx, uint8_t widgetIdx,
                               float numVal, bool hasNum, bool hideVal) {
    int16_t bx = w.x;
    int16_t by = w.y;
    int16_t bw = w.barW;
    int16_t bh = w.barH;
    if (bw < 8) bw = 8;
    if (bh < 3) bh = 3;
    if (bx + bw > SCREEN_WIDTH)  bw = SCREEN_WIDTH - bx;
    if (by + bh > SCREEN_HEIGHT) bh = SCREEN_HEIGHT - by;
    if (bw < 4 || bh < 3) return;

    float span = w.maxVal - w.minVal;
    if (span <= 0.0001f) span = 1.0f;
    float frac = hasNum ? ((numVal - w.minVal) / span) : 0.0f;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    if (w.style == WSTYLE_BAR_SOLID) {
        u8g2.drawFrame(bx, by, bw, bh);
        int16_t innerW = bw - 2;
        int16_t innerH = bh - 2;
        if (!hideVal && innerW > 0 && innerH > 0) {
            if (w.minVal < 0.0f && w.maxVal > 0.0f) {
                // Bipolar (ex: MAP vácuo ↔ boost)
                float zeroFrac = (0.0f - w.minVal) / span;
                int16_t zx = bx + 1 + (int16_t)(zeroFrac * innerW);
                int16_t vx = bx + 1 + (int16_t)(frac * innerW);
                u8g2.drawVLine(zx, by, bh);
                if (vx > zx)      u8g2.drawBox(zx, by + 1, vx - zx, innerH);
                else if (vx < zx) u8g2.drawBox(vx, by + 1, zx - vx, innerH);
            } else {
                int16_t fillW = (int16_t)(frac * innerW + 0.5f);
                if (fillW > 0) u8g2.drawBox(bx + 1, by + 1, fillW, innerH);
            }
        }
    } else if (w.style == WSTYLE_BAR_SEG) {
        int16_t segW = (bw >= 32) ? 3 : 2;
        int16_t step = segW + 1;
        int16_t totalSegs = (bw + 1) / step;
        if (totalSegs < 2) totalSegs = 2;
        int16_t litSegs = hideVal ? 0 : (int16_t)(frac * totalSegs + 0.5f);
        for (int16_t s = 0; s < totalSegs; s++) {
            int16_t sx = bx + s * step;
            if (s < litSegs) {
                u8g2.drawBox(sx, by, segW, bh);
            } else {
                // Base sutil nos segmentos apagados para mostrar a escala total
                u8g2.drawHLine(sx, by + bh - 1, segW);
            }
        }
    } else if (w.style == WSTYLE_HISTOGRAM || w.style == WSTYLE_LINE_GRAPH) {
        HistSlot *slot = getHistSlot(screenIdx, widgetIdx);
        unsigned long now = millis();
        if (slot && (slot->count == 0 || now - slot->lastSampleMs >= 100)) {
            slot->lastSampleMs = now;
            slot->vals[slot->head] = (uint8_t)(frac * 255.0f + 0.5f);
            slot->head = (slot->head + 1) % HIST_POINTS;
            if (slot->count < HIST_POINTS) slot->count++;
        }

        // Base + eixo esquerdo sutis do gráfico
        u8g2.drawHLine(bx, by + bh - 1, bw);
        u8g2.drawVLine(bx, by, bh);

        if (slot && !hideVal && slot->count > 0) {
            int16_t plotW = bw - 2;
            int16_t plotH = bh - 2;
            if (plotH < 1) plotH = 1;
            int16_t cols  = (plotW < HIST_POINTS) ? plotW : HIST_POINTS;
            int16_t nDraw = (slot->count < cols) ? slot->count : cols;

            if (w.style == WSTYLE_HISTOGRAM) {
                for (int16_t i = 0; i < nDraw; i++) {
                    int idx = ((int)slot->head - 1 - i + HIST_POINTS) % HIST_POINTS;
                    int16_t barPx = (int16_t)(((uint16_t)slot->vals[idx] * plotH) / 255U);
                    int16_t px = bx + bw - 1 - i;
                    if (barPx > 0) {
                        u8g2.drawVLine(px, by + bh - 1 - barPx, barPx);
                    }
                }
            } else {
                // Gráfico de linha contínua (osciloscópio em tempo real)
                int16_t prevX = -1, prevY = -1;
                for (int16_t i = 0; i < nDraw; i++) {
                    int idx = ((int)slot->head - 1 - i + HIST_POINTS) % HIST_POINTS;
                    int16_t px = bx + bw - 1 - i;
                    int16_t py = by + bh - 2 - (int16_t)(((uint16_t)slot->vals[idx] * plotH) / 255U);
                    if (prevX >= 0) {
                        u8g2.drawLine(prevX, prevY, px, py);
                    } else {
                        // Ponto destaque na leitura mais recente (direita)
                        u8g2.drawBox(px - 1, py - 1, 2, 2);
                    }
                    prevX = px;
                    prevY = py;
                }
            }
        }
    }
}

// ============================================================
// BMW Logo 32x32 (boot)
// ============================================================
static const unsigned char bmw_logo_bits[] U8X8_PROGMEM = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0x00,
    0x00, 0xfe, 0x7f, 0x00, 0x00, 0x4f, 0xf2, 0x00,
    0xc0, 0xc3, 0xe3, 0x03, 0xe0, 0x45, 0xa2, 0x07,
    0x70, 0x43, 0xe2, 0x0e, 0x30, 0xe5, 0xa0, 0x0c,
    0x18, 0xfb, 0x40, 0x18, 0x1c, 0xfc, 0x00, 0x38,
    0x0c, 0xfe, 0x00, 0x30, 0x0c, 0xff, 0x00, 0x30,
    0x06, 0xff, 0x00, 0x60, 0x86, 0xff, 0x00, 0x60,
    0x86, 0xff, 0x00, 0x60, 0x86, 0xff, 0x00, 0x60,
    0x06, 0x00, 0xff, 0x61, 0x06, 0x00, 0xff, 0x61,
    0x06, 0x00, 0xff, 0x61, 0x06, 0x00, 0xff, 0x60,
    0x0c, 0x00, 0xff, 0x30, 0x0c, 0x00, 0x7f, 0x30,
    0x1c, 0x00, 0x3f, 0x38, 0x18, 0x00, 0x1f, 0x18,
    0x30, 0x00, 0x07, 0x0c, 0x70, 0x00, 0x00, 0x0e,
    0xe0, 0x00, 0x00, 0x07, 0xc0, 0x03, 0xc0, 0x03,
    0x00, 0x0f, 0xf0, 0x00, 0x00, 0xfe, 0x7f, 0x00,
    0x00, 0xf0, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// ============================================================
// Helpers de Fonte e Formatação
// ============================================================
static bool isNumericOnlyFont(uint8_t fontId) {
    return (fontId == FONT_HELVB18    || fontId == FONT_HELVB24   ||
            fontId == FONT_LOGISOSO20 || fontId == FONT_LOGISOSO22 ||
            fontId == FONT_LOGISOSO28 || fontId == FONT_FREEDOOM25 ||
            fontId == FONT_PROFONT22  || fontId == FONT_SPLEEN32   ||
            fontId == FONT_FUB20      || fontId == FONT_OSB26      ||
            fontId == FONT_CROX5H     || fontId == FONT_INB19      ||
            fontId == FONT_VCR_OSD);
}

static bool hasAlphaChars(const char *s) {
    for (size_t i = 0; s[i] != '\0'; i++) {
        char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return true;
    }
    return false;
}

static void setWidgetFont(uint8_t fontId, const char *valText = nullptr) {
    // Se a fonte for só numérica (_tn/_mn) mas o valor tiver letras (ex: "N", "R", "ON"),
    // faz fallback automático para logisoso16_tr para nunca sumir da tela.
    if (valText && isNumericOnlyFont(fontId) && hasAlphaChars(valText)) {
        u8g2.setFont(u8g2_font_logisoso16_tr);
        return;
    }

    switch (fontId) {
        case FONT_5X7:        u8g2.setFont(u8g2_font_5x7_tr);         break;
        case FONT_6X10:       u8g2.setFont(u8g2_font_6x10_tr);        break;
        case FONT_HELVB10:    u8g2.setFont(u8g2_font_helvB10_tr);     break;
        case FONT_HELVB12:    u8g2.setFont(u8g2_font_helvB12_tr);     break;
        case FONT_HELVB14:    u8g2.setFont(u8g2_font_helvB14_tr);     break;
        case FONT_HELVB18:    u8g2.setFont(u8g2_font_helvB18_tn);     break;
        case FONT_HELVB24:    u8g2.setFont(u8g2_font_helvB24_tn);     break;
        case FONT_LOGISOSO16: u8g2.setFont(u8g2_font_logisoso16_tr);  break;
        case FONT_LOGISOSO22: u8g2.setFont(u8g2_font_logisoso22_tn);  break;
        case FONT_LOGISOSO28: u8g2.setFont(u8g2_font_logisoso28_tn);  break;
        case FONT_FREEDOOM25: u8g2.setFont(u8g2_font_freedoomr25_tn); break;
        case FONT_PROFONT22:  u8g2.setFont(u8g2_font_profont22_tn);   break;
        case FONT_SPLEEN32:   u8g2.setFont(u8g2_font_spleen16x32_mn); break;
        case FONT_FUB20:      u8g2.setFont(u8g2_font_fub20_tn);       break;
        case FONT_OSB26:      u8g2.setFont(u8g2_font_osb26_tn);       break;
        case FONT_FUR11:      u8g2.setFont(u8g2_font_fur11_tr);       break;
        case FONT_FUR14:      u8g2.setFont(u8g2_font_fur14_tr);       break;
        case FONT_LOGISOSO20: u8g2.setFont(u8g2_font_logisoso20_tn);  break;
        case FONT_CROX3H:     u8g2.setFont(u8g2_font_crox3h_tr);      break;
        case FONT_CROX4H:     u8g2.setFont(u8g2_font_crox4h_tr);      break;
        case FONT_CROX5H:     u8g2.setFont(u8g2_font_crox5h_tn);      break;
        case FONT_SPLEEN16:   u8g2.setFont(u8g2_font_spleen8x16_mr);  break;
        case FONT_INB19:      u8g2.setFont(u8g2_font_inb19_mn);       break;
        case FONT_VCR_OSD:    u8g2.setFont(u8g2_font_VCR_OSD_tn);     break;
        default:              u8g2.setFont(u8g2_font_6x10_tr);        break;
    }
}

static void fmtFloat(char *buf, size_t sz, float v, uint8_t dec) {
    if      (dec == 0) snprintf(buf, sz, "%.0f", v);
    else if (dec == 1) snprintf(buf, sz, "%.1f", v);
    else               snprintf(buf, sz, "%.2f", v);
}

static void formatMetric(const WidgetConfig &w, const CarData &d,
                         char *valBuf, size_t sz,
                         const char *&autoSuffix,
                         float &numVal, bool &hasNum) {
    autoSuffix = "";
    numVal = 0.0f;
    hasNum = true;

    switch (w.metric) {
        case METRIC_RPM:
            numVal = (float)d.rpm;
            snprintf(valBuf, sz, "%u", d.rpm);
            break;
        case METRIC_MAP:
            numVal = d.map;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_TPS:
            numVal = d.tps;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_GEAR:
            hasNum = false;
            snprintf(valBuf, sz, "%s", gearName(d.gear));
            break;
        case METRIC_LAMBDA:
            numVal = d.exhaustO2;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_ADVANCE:
            numVal = d.advance;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_SPEED:
            numVal = d.speed;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_BATTERY:
            numVal = d.battery;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_TWO_STEP:
            numVal = (float)d.twoStepState;
            snprintf(valBuf, sz, "%s", d.twoStepState ? "ON" : "OFF");
            break;
        case METRIC_PIT_LIMIT:
            numVal = (float)d.pitLimit;
            snprintf(valBuf, sz, "%s", d.pitLimit ? "ON" : "OFF");
            break;

        // Temperaturas
        case METRIC_ENGINE_TEMP:
            numVal = d.engineTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_OIL_TEMP:
            numVal = d.oilTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_AIR_TEMP:
            numVal = d.airTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_FUEL_TEMP:
            numVal = d.fuelTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_TRANS_TEMP:
            numVal = d.transTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_INTERCOOLER_TEMP:
            numVal = d.intercoolerTemp;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;

        // Pressões
        case METRIC_OIL_PRESS:
            numVal = d.oilPressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_FUEL_PRESS:
            numVal = d.fuelPressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_WATER_PRESS:
            numVal = d.waterPressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_DIFF_FUEL_PRESS:
            numVal = d.fuelPressure - d.map;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_WG_PRESS:
            numVal = d.wgPressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_BACK_PRESS:
            numVal = d.backPressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_BRAKE_PRESS:
            numVal = d.brakePressure;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;

        // Injeção & Combustível
        case METRIC_INJ_TIME_A:
            numVal = d.injTimeA;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_INJ_TIME_B:
            numVal = d.injTimeB;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_DUTY_A:
            numVal = d.dutyA;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_LAMBDA_CORR:
            numVal = d.lambdaCorrection;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_ETHANOL_PCT:
            numVal = d.ethanolPercent;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_FUEL_AUTO:
            if (d.speed >= 1.0f && d.fuelEffKML > 0.1f) {
                numVal = d.fuelEffKML;
                autoSuffix = "kml";
            } else {
                numVal = d.fuelFlowLPH;
                autoSuffix = "L/h";
            }
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_FUEL_LPH:
            numVal = d.fuelFlowLPH;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_FUEL_KML:
            numVal = d.fuelEffKML;
            if (d.fuelEffKML > 0.1f) fmtFloat(valBuf, sz, numVal, w.decimals);
            else snprintf(valBuf, sz, "--");
            break;

        // EGT 1..8
        case METRIC_EGT_1: case METRIC_EGT_2: case METRIC_EGT_3: case METRIC_EGT_4:
        case METRIC_EGT_5: case METRIC_EGT_6: case METRIC_EGT_7: case METRIC_EGT_8: {
            uint8_t ch = w.metric - METRIC_EGT_1;
            if (d.egtError[ch]) {
                hasNum = false;
                snprintf(valBuf, sz, "--");
            } else {
                numVal = d.egt[ch];
                fmtFloat(valBuf, sz, numVal, w.decimals);
            }
            break;
        }
        case METRIC_EGT_MAX: {
            float mx = -1.0f;
            for (int i = 0; i < 6; i++) {
                if (!d.egtError[i] && d.egt[i] > mx) mx = d.egt[i];
            }
            if (mx < 0.0f) {
                hasNum = false;
                snprintf(valBuf, sz, "--");
            } else {
                numVal = mx;
                fmtFloat(valBuf, sz, numVal, w.decimals);
            }
            break;
        }
        case METRIC_EGT_DELTA: {
            float mn = 9999.0f, mx = -1.0f;
            int valid = 0;
            for (int i = 0; i < 6; i++) {
                if (!d.egtError[i] && d.egt[i] > 0.0f) {
                    if (d.egt[i] < mn) mn = d.egt[i];
                    if (d.egt[i] > mx) mx = d.egt[i];
                    valid++;
                }
            }
            if (valid < 2) {
                hasNum = false;
                snprintf(valBuf, sz, "--");
            } else {
                numVal = mx - mn;
                fmtFloat(valBuf, sz, numVal, w.decimals);
            }
            break;
        }

        // Trip, Odômetro & Sistema
        case METRIC_AVG_KML:
            numVal = d.avgKmL;
            if (d.avgKmL > 0.1f) fmtFloat(valBuf, sz, numVal, w.decimals);
            else snprintf(valBuf, sz, "--");
            break;
        case METRIC_FUEL_USED:
            numVal = d.totalFuelLiters;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_TRIP_DIST:
            numVal = d.totalDistanceKm;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_TRIP_TIME: {
            hasNum = false;
            unsigned long th = d.tripTimeSeconds / 3600;
            unsigned long tm = (d.tripTimeSeconds % 3600) / 60;
            snprintf(valBuf, sz, "%lu:%02lu", th, tm);
            break;
        }
        case METRIC_ODOMETER:
            numVal = d.odometerKm + d.odoSessionKm;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_ENGINE_HOURS:
            numVal = d.engineHours;
            fmtFloat(valBuf, sz, numVal, w.decimals);
            break;
        case METRIC_STATIC_TEXT:
            hasNum = false;
            snprintf(valBuf, sz, "%s", w.prefix);
            break;
        default:
            hasNum = false;
            snprintf(valBuf, sz, "?");
            break;
    }
}

// ============================================================
// Status Bar (14px direita — ícones + indicador de página)
// ============================================================
static void drawStatusBar(const CarData &d, const GlobalConfig &g, uint8_t screenIdx, uint8_t totalScreens) {
    int spacing = (totalScreens <= 6) ? 5 : 4;
    int totalH  = (totalScreens - 1) * spacing + 2;
    int startY  = (SCREEN_HEIGHT - totalH) / 2;
    if (startY < 1) startY = 1;

    for (uint8_t i = 0; i < totalScreens; i++) {
        int y = startY + (i * spacing);
        if (y > 30) break;
        if (i == screenIdx)
            u8g2.drawBox(126, y, 2, 2);
        else
            u8g2.drawPixel(126, y);
    }

    u8g2.setFont(u8g2_font_5x7_tr);

    if (d.btConnected) {
        u8g2.setCursor(118, 7);
        u8g2.print("B");
    }

    if (d.twoStepState) {
        u8g2.setCursor(115, 15);
        u8g2.print("2S");
    }

    if (d.switchState & (1 << 2)) {
        u8g2.setCursor(115, 23);
        u8g2.print("AL");
    }

    for (int i = 0; i < 6; i++) {
        if (!d.egtError[i] && d.egt[i] >= g.egtWarningC) {
            if ((millis() / 100) % 2 == 0) {
                u8g2.setCursor(115, 31);
                u8g2.print("!!");
            }
            break;
        }
    }
}

// ============================================================
// Renderizador Dinâmico de Tela Configurável
// ============================================================
static void drawCustomScreen(const ScreenConfig &sc, const CarData &d, uint8_t screenIdx) {
    char valBuf[24];

    for (uint8_t i = 0; i < sc.numWidgets; i++) {
        const WidgetConfig &w = sc.widgets[i];
        const char *autoSuffix = "";
        float numVal = 0.0f;
        bool hasNum = false;

        formatMetric(w, d, valBuf, sizeof(valBuf), autoSuffix, numVal, hasNum);

        // Checa alerta do widget
        bool inWarn = false;
        if (hasNum && w.warnMode == WARN_ABOVE && numVal > w.warnValue) inWarn = true;
        if (hasNum && w.warnMode == WARN_BELOW && numVal < w.warnValue) inWarn = true;

        bool hideVal = (inWarn && (w.flags & WFLAG_BLINK_WARN) && ((millis() / 250) % 2 == 1));

        // Barrinha / Histograma
        if (w.style != WSTYLE_TEXT) {
            drawBarOrHistogram(w, screenIdx, i, numVal, hasNum, hideVal);
            continue;
        }

        int16_t curX = w.x;

        // Prefixo (exceto texto estático, que já usa prefix como valor)
        if (w.metric != METRIC_STATIC_TEXT && w.prefix[0] != '\0') {
            u8g2.setFont(u8g2_font_5x7_tr);
            int16_t py = (w.flags & WFLAG_PREFIX_TOP) ? (w.y - 6) : w.y;
            if (py < 6) py = 6;
            u8g2.setCursor(curX, py);
            u8g2.print(w.prefix);
            curX = u8g2.tx + 2;
        }

        // Valor principal
        setWidgetFont(w.font, valBuf);
        if (!hideVal) {
            u8g2.setCursor(curX, w.y);
            u8g2.print(valBuf);
            curX = u8g2.tx + 1;
        } else {
            curX += u8g2.getStrWidth(valBuf) + 1;
        }

        // Sufixo (manual ou automático do FUEL_AUTO)
        const char *suf = (w.suffix[0] != '\0') ? w.suffix : autoSuffix;
        if (suf && suf[0] != '\0') {
            u8g2.setFont(u8g2_font_5x7_tr);
            int16_t sy = (w.flags & WFLAG_SUFFIX_TOP) ? (w.y - 6) : w.y;
            if (sy < 6) sy = 6;
            u8g2.setCursor(curX, sy);
            u8g2.print(suf);
        }
    }
}

// ============================================================
// Tela Fixa Final — SYSTEM / OTA / CONFIG WI-FI
// ============================================================
static void drawScreenOTA(const CarData &d) {
    u8g2.setFont(u8g2_font_helvB12_tr);

    if (!ota_mode_active) {
        u8g2.setCursor(0, 13);
        u8g2.print("OTA / CFG");
        u8g2.setFont(u8g2_font_5x7_tr);
        u8g2.setCursor(0, 30);
        u8g2.print("Long press p/ WiFi");
    } else if (!d.wifiConnected) {
        u8g2.setCursor(0, 13);
        u8g2.print("WiFi...");
        u8g2.setFont(u8g2_font_5x7_tr);
        u8g2.setCursor(0, 24);
        u8g2.print("Conectando rede");
        u8g2.setCursor(0, 32);
        u8g2.print("Btn = reiniciar");
    } else {
        u8g2.setCursor(0, 13);
        u8g2.print("WIFI READY");
        u8g2.setFont(u8g2_font_5x7_tr);
        u8g2.setCursor(0, 24);
        u8g2.print(WiFi.localIP().toString());
        u8g2.setCursor(0, 32);
        u8g2.print("OTA + Config HTTP");
    }
}

// ============================================================
// Dados simulados para Preview ao vivo durante Modo Config
// ============================================================
static CarData makePreviewCarData() {
    CarData s;
    memset(&s, 0, sizeof(s));
    s.canActive        = true;
    s.btConnected      = true;
    s.rpm              = 3450;
    s.map              = 0.45f;
    s.tps              = 38.5f;
    s.gear             = 3;
    s.exhaustO2        = 0.88f;
    s.advance          = 24.5f;
    s.speed            = 92.0f;
    s.battery          = 13.9f;
    s.engineTemp       = 88.0f;
    s.oilTemp          = 96.0f;
    s.airTemp          = 34.0f;
    s.fuelTemp         = 38.0f;
    s.transTemp        = 74.0f;
    s.intercoolerTemp  = 41.0f;
    s.oilPressure      = 4.2f;
    s.fuelPressure     = 4.6f;
    s.waterPressure    = 1.1f;
    s.wgPressure       = 0.65f;
    s.backPressure     = 0.82f;
    s.brakePressure    = 0.0f;
    s.injTimeA         = 8.4f;
    s.injTimeB         = 0.0f;
    s.dutyA            = 24.1f;
    s.lambdaCorrection = 2.5f;
    s.ethanolPercent   = 75.0f;
    s.fuelFlowLPH      = 14.2f;
    s.fuelEffKML       = 6.5f;
    s.avgKmL           = 5.8f;
    s.totalFuelLiters  = 18.4f;
    s.totalDistanceKm  = 106.7f;
    s.tripTimeSeconds  = 4920;
    s.odometerKm       = 278534.0f;
    s.engineHours      = 42.3f;
    float egts[8]      = {520, 535, 528, 542, 550, 531, 0, 0};
    for (int i = 0; i < 8; i++) {
        s.egt[i] = egts[i];
        s.egtError[i] = (i >= 6);
    }
    return s;
}

// ============================================================
// initDisplay()
// ============================================================
void initDisplay() {
    pinMode(MCP2515_CS_PIN, OUTPUT);
    digitalWrite(MCP2515_CS_PIN, HIGH);

    u8g2.begin();
    GlobalConfig g = getGlobalConfig();
    u8g2.setContrast(g.oledContrast);
    lastAppliedContrast = g.oledContrast;

    u8g2.clearBuffer();
    u8g2.drawXBMP(48, 0, 32, 32, bmw_logo_bits);
    u8g2.sendBuffer();
    delay(2000);

    Serial.println(F("[DISPLAY] SSD1305 128x32 OK (Dynamic Engine)"));
}

// ============================================================
// updateDisplay()
// ============================================================
void updateDisplay() {
    CarData d = readCarData();
    static ScreenConfig scBuf;
    GlobalConfig g;
    uint8_t numScreens = 7;

    copyScreenConfig(0, nullptr, &g, &numScreens);
    uint8_t totalScreens = numScreens + 1;
    uint8_t otaIdx       = numScreens;

    if (g.oledContrast != lastAppliedContrast) {
        u8g2.setContrast(g.oledContrast);
        lastAppliedContrast = g.oledContrast;
    }

    u8g2.clearBuffer();

    // ---- Preview ao vivo enviado pelo WebApp durante Modo Config/OTA ----
    if (ota_mode_active && configPreviewScreen >= 0 && configPreviewScreen < (int8_t)numScreens) {
        if (copyScreenConfig((uint8_t)configPreviewScreen, &scBuf, &g, &numScreens)) {
            CarData src = configPreviewSim ? makePreviewCarData() : d;
            drawCustomScreen(scBuf, src, (uint8_t)configPreviewScreen);
            if (scBuf.showStatusBar) {
                drawStatusBar(src, g, (uint8_t)configPreviewScreen, totalScreens);
            }
            u8g2.sendBuffer();
            return;
        }
    }

    // ---- Overlay "TRIP RESET" por 500ms após long press ----
    if (d.tripResetFlag && (millis() - d.tripResetTimestamp < 500)) {
        u8g2.setFont(u8g2_font_helvB12_tr);
        u8g2.setCursor(8, 20);
        u8g2.print("TRIP RESET");
        u8g2.sendBuffer();
        return;
    }

    if (d.tripResetFlag && (millis() - d.tripResetTimestamp >= 500)) {
        if (lockCarData(5)) {
            carData.tripResetFlag = false;
            unlockCarData();
        }
    }

    uint8_t cur = d.currentScreen;
    if (cur >= totalScreens) cur = 0;

    // Permite ver Odômetro (última custom) e OTA mesmo com CAN offline
    bool allowOffline = (cur == otaIdx) || (numScreens > 0 && cur == numScreens - 1);

    if (!d.canActive && !allowOffline) {
        u8g2.setFont(u8g2_font_helvB12_tr);
        u8g2.setCursor(18, 20);
        u8g2.print("sleeping...");
    } else if (cur == otaIdx) {
        drawScreenOTA(d);
        drawStatusBar(d, g, cur, totalScreens);
    } else if (copyScreenConfig(cur, &scBuf, &g, &numScreens)) {
        drawCustomScreen(scBuf, d, cur);
        if (scBuf.showStatusBar) {
            drawStatusBar(d, g, cur, totalScreens);
        }
    }

    u8g2.sendBuffer();
}

void powerSaveDisplay() {
    u8g2.clearBuffer();
    u8g2.sendBuffer();
    u8g2.setPowerSave(1);
}
