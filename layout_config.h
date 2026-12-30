// ============================================================
// layout_config.h — Configuração Dinâmica do Display & NVS
// ============================================================
// Define o catálogo completo de métricas FTCAN 2.0, estrutura
// das telas configuráveis, persistência NVS (com CRC-16) e
// serialização para a API HTTP do WebApp Configurador.
// ============================================================
#ifndef LAYOUT_CONFIG_H
#define LAYOUT_CONFIG_H

#include <Arduino.h>
#include "config.h"

#define DASH_CFG_MAGIC       0x45333644UL  // "E36D"
#define DASH_CFG_VERSION     2U
#define MAX_CUSTOM_SCREENS   8U
#define MAX_WIDGETS_PER_SCR  8U

// ============================================================
// Catálogo Completo de Métricas (FTCAN 2.0 + EGT + Trip)
// ============================================================
enum MetricId : uint8_t {
    // Motor & Performance (0..9)
    METRIC_RPM              = 0,
    METRIC_MAP              = 1,
    METRIC_TPS              = 2,
    METRIC_GEAR             = 3,
    METRIC_LAMBDA           = 4,
    METRIC_ADVANCE          = 5,
    METRIC_SPEED            = 6,
    METRIC_BATTERY          = 7,
    METRIC_TWO_STEP         = 8,
    METRIC_PIT_LIMIT        = 9,

    // Temperaturas (10..15)
    METRIC_ENGINE_TEMP      = 10,
    METRIC_OIL_TEMP         = 11,
    METRIC_AIR_TEMP         = 12,
    METRIC_FUEL_TEMP        = 13,
    METRIC_TRANS_TEMP       = 14,
    METRIC_INTERCOOLER_TEMP = 15,

    // Pressões (16..22)
    METRIC_OIL_PRESS        = 16,
    METRIC_FUEL_PRESS       = 17,
    METRIC_WATER_PRESS      = 18,
    METRIC_DIFF_FUEL_PRESS  = 19,
    METRIC_WG_PRESS         = 20,
    METRIC_BACK_PRESS       = 21,
    METRIC_BRAKE_PRESS      = 22,

    // Injeção & Combustível (23..30)
    METRIC_INJ_TIME_A       = 23,
    METRIC_INJ_TIME_B       = 24,
    METRIC_DUTY_A           = 25,
    METRIC_LAMBDA_CORR      = 26,
    METRIC_ETHANOL_PCT      = 27,
    METRIC_FUEL_AUTO        = 28,  // L/h parado, km/L em movimento
    METRIC_FUEL_LPH         = 29,
    METRIC_FUEL_KML         = 30,

    // EGT (31..40)
    METRIC_EGT_1            = 31,
    METRIC_EGT_2            = 32,
    METRIC_EGT_3            = 33,
    METRIC_EGT_4            = 34,
    METRIC_EGT_5            = 35,
    METRIC_EGT_6            = 36,
    METRIC_EGT_7            = 37,
    METRIC_EGT_8            = 38,
    METRIC_EGT_MAX          = 39,
    METRIC_EGT_DELTA        = 40,

    // Trip, Odômetro & Sistema (41..47)
    METRIC_AVG_KML          = 41,
    METRIC_FUEL_USED        = 42,
    METRIC_TRIP_DIST        = 43,
    METRIC_TRIP_TIME        = 44,
    METRIC_ODOMETER         = 45,
    METRIC_ENGINE_HOURS     = 46,
    METRIC_STATIC_TEXT      = 47,

    METRIC_COUNT            = 48
};

// ============================================================
// Fontes U8g2 disponíveis (15 estilos e tamanhos até 32px)
// ============================================================
enum FontId : uint8_t {
    // Clássicas (texto + números)
    FONT_5X7         = 0,  // u8g2_font_5x7_tr        (7px)
    FONT_6X10        = 1,  // u8g2_font_6x10_tr       (9px)
    FONT_HELVB10     = 2,  // u8g2_font_helvB10_tr    (10px)
    FONT_HELVB12     = 3,  // u8g2_font_helvB12_tr    (12px)
    FONT_HELVB14     = 4,  // u8g2_font_helvB14_tr    (14px)
    // Clássicas Gigantes (numéricas)
    FONT_HELVB18     = 5,  // u8g2_font_helvB18_tn    (18px)
    FONT_HELVB24     = 6,  // u8g2_font_helvB24_tn    (24px)
    // Motorsport / Condensada (estilo MoTeC / Aim)
    FONT_LOGISOSO16  = 7,  // u8g2_font_logisoso16_tr (16px texto+num)
    FONT_LOGISOSO22  = 8,  // u8g2_font_logisoso22_tn (22px num)
    FONT_LOGISOSO28  = 9,  // u8g2_font_logisoso28_tn (28px full-height num)
    // Digital / Retrô / Técnica (numéricas)
    FONT_FREEDOOM25  = 10, // u8g2_font_freedoomr25_tn (25px arcade/digital)
    FONT_PROFONT22   = 11, // u8g2_font_profont22_tn   (22px técnica mono)
    FONT_SPLEEN32    = 12, // u8g2_font_spleen16x32_mn (32px pixel retrô)
    // Esportiva / Ultra-Bold (numéricas)
    FONT_FUB20       = 13, // u8g2_font_fub20_tn       (20px esportiva)
    FONT_OSB26       = 14, // u8g2_font_osb26_tn       (26px ultra-bold impacto)
    // Clean / Motorsport Menores & Intermediária
    FONT_FUR11       = 15, // u8g2_font_fur11_tr       (11px clean fina texto+num)
    FONT_FUR14       = 16, // u8g2_font_fur14_tr       (14px clean fina texto+num)
    FONT_LOGISOSO20  = 17, // u8g2_font_logisoso20_tn  (20px motorsport num)
    // Polidas / OEM Modernas (Crox, Spleen, Inconsolata, VCR HUD)
    FONT_CROX3H      = 18, // u8g2_font_crox3h_tr      (12px polida moderna texto+num)
    FONT_CROX4H      = 19, // u8g2_font_crox4h_tr      (15px polida moderna texto+num)
    FONT_CROX5H      = 20, // u8g2_font_crox5h_tn      (18px polida moderna num)
    FONT_SPLEEN16    = 21, // u8g2_font_spleen8x16_mr  (16px clean mono texto+num)
    FONT_INB19       = 22, // u8g2_font_inb19_mn       (19px inconsolata bold num)
    FONT_VCR_OSD     = 23, // u8g2_font_VCR_OSD_tn     (15px VCR HUD num)
    FONT_COUNT       = 24
};

// ============================================================
// Flags de layout do widget
// ============================================================
#define WFLAG_SUFFIX_TOP   0x01U  // Sufixo alinhado no topo (y-6) como "rpm" / "km/h"
#define WFLAG_PREFIX_TOP   0x02U  // Prefixo alinhado no topo (y-6) como "et" / "op"
#define WFLAG_BLINK_WARN   0x04U  // Pisca o widget quando em alerta

enum WarnMode : uint8_t {
    WARN_OFF   = 0,
    WARN_ABOVE = 1,  // Alerta se valor > warnValue
    WARN_BELOW = 2   // Alerta se valor < warnValue
};

enum WidgetStyle : uint8_t {
    WSTYLE_TEXT       = 0,  // Número / texto normal
    WSTYLE_BAR_SOLID  = 1,  // Barra horizontal sólida com moldura
    WSTYLE_BAR_SEG    = 2,  // Barra segmentada (estilo tacômetro)
    WSTYLE_HISTOGRAM  = 3,  // Histograma (barras verticais ao longo do tempo)
    WSTYLE_LINE_GRAPH = 4,  // Gráfico de linha contínua (osciloscópio tempo real)
    WSTYLE_COUNT      = 5
};

// ============================================================
// Estruturas de Configuração
// ============================================================
struct WidgetConfig {
    uint8_t  metric;
    int16_t  x;
    int16_t  y;
    uint8_t  font;
    uint8_t  decimals;
    uint8_t  flags;
    uint8_t  warnMode;
    float    warnValue;
    char     prefix[8];
    char     suffix[8];
    // Barrinha / Histograma (v2)
    uint8_t  style;      // WidgetStyle (0=texto, 1=barra sólida, 2=segmentada, 3=histograma)
    uint8_t  barW;       // Largura em px (8..128)
    uint8_t  barH;       // Altura em px (3..32)
    float    minVal;     // Escala mínima
    float    maxVal;     // Escala máxima
};

struct ScreenConfig {
    char         name[16];
    uint8_t      showStatusBar;
    uint8_t      numWidgets;
    WidgetConfig widgets[MAX_WIDGETS_PER_SCR];
};

struct GlobalConfig {
    float    injectorFlowCcMin;
    float    injectorRatedDpBar;
    float    injectorDeadTimeMs;
    float    speedCalFactor;
    float    egtWarningC;
    float    engineTempWarnC;
    float    oilTempWarnC;
    float    oilPressMinBar;
    uint8_t  oledContrast;
    uint16_t deepSleepSec;
};

struct DashboardConfig {
    uint32_t     magic;
    uint8_t      version;
    GlobalConfig global;
    uint8_t      numScreens;  // 1..MAX_CUSTOM_SCREENS (tela OTA fica sempre no índice numScreens)
    ScreenConfig screens[MAX_CUSTOM_SCREENS];
    uint16_t     crc16;
};

// ============================================================
// API Pública (Thread-Safe — zero cópia grande na stack!)
// ============================================================
void initLayoutConfig();
void loadDefaultDashboardConfig(DashboardConfig &cfg);

void         copyDashboardConfig(DashboardConfig *dst);
bool         copyScreenConfig(uint8_t idx, ScreenConfig *dst, GlobalConfig *outGlobal, uint8_t *outNumScreens);
GlobalConfig getGlobalConfig();
uint8_t      getTotalScreenCount();  // numScreens + 1 (inclui tela OTA fixa)

bool setDashboardConfig(const DashboardConfig &cfg, bool persistToNvs);
void resetDashboardConfig();

// Serialização / Parsing para HTTP API
String serializeConfigToJson(const DashboardConfig &cfg);
bool   parseCompactConfig(const String &body, DashboardConfig &out);

// Preview temporário no OLED durante Modo Config/OTA
extern volatile int8_t  configPreviewScreen;  // -1 = mostra tela OTA/IP, 0..N-1 = mostra tela N
extern volatile bool    configPreviewSim;     // true = usa valores simulados no preview

#endif // LAYOUT_CONFIG_H
