/* LCDWIKI ES3C35P (ST77922 QSPI 320x480 IPS) backend for CrossPoint HalDisplay.
 * Renders CrossPoint's 800x480 1-bit framebuffer (Portrait 480x800) with 4-level
 * anti-aliased warm-paper scaling directly to ST77922 QSPI via ESP-IDF spi_master. */
#include <Logging.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_attr.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <sdkconfig.h>
#include <string.h>

static_assert(CONFIG_PARTITION_TABLE_OFFSET == 0xF000, "Rebuild the ES3C35P SDK for Mochi's partition table at 0xF000");

namespace {
constexpr int ES_LCD_W = 320;
constexpr int ES_LCD_H = 480;
constexpr int ES_PIN_CS = 10;
constexpr int ES_PIN_CLK = 12;
constexpr int ES_PIN_D0 = 11;
constexpr int ES_PIN_D1 = 13;
constexpr int ES_PIN_D2 = 14;
constexpr int ES_PIN_D3 = 9;
constexpr int ES_PIN_BL = 41;
uint8_t s_brightness = 80;
uint8_t s_savedBrightness = 80;
bool s_screenOff = false;

struct StCmd {
  uint8_t cmd;
  const uint8_t* data;
  uint8_t len;
  uint16_t delay_ms;
};

static const uint8_t d_f1[] = {0x00};
static const uint8_t d_60[] = {0x00, 0x00, 0x00};
static const uint8_t d_65[] = {0x80};
static const uint8_t d_79[] = {0x06};
static const uint8_t d_7b1[] = {0x00, 0x08, 0x08};
static const uint8_t d_80[] = {0x55, 0x62, 0x2F, 0x17, 0xF0, 0x52, 0x70, 0xD2, 0x52, 0x62, 0xEA};
static const uint8_t d_81[] = {0x26, 0x52, 0x72, 0x27};
static const uint8_t d_84[] = {0x92, 0x25};
static const uint8_t d_87[] = {0x10, 0x10, 0x58, 0x00, 0x02, 0x3A};
static const uint8_t d_88[] = {0x00, 0x00, 0x2C, 0x10, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x06};
static const uint8_t d_89[] = {0x00, 0x00, 0x00};
static const uint8_t d_8a[] = {0x13, 0x00, 0x2C, 0x00, 0x00, 0x2C, 0x10, 0x10, 0x00, 0x3E, 0x19};
static const uint8_t d_8b[] = {0x15, 0xB1, 0xB1, 0x44, 0x96, 0x2C, 0x10, 0x97, 0x8E};
static const uint8_t d_8c[] = {0x1D, 0xB1, 0xB1, 0x44, 0x96, 0x2C, 0x10, 0x50, 0x0F, 0x01, 0xC5, 0x12, 0x09};
static const uint8_t d_8d[] = {0x0C};
static const uint8_t d_8e[] = {0x33, 0x01, 0x0C, 0x13, 0x01, 0x01};
static const uint8_t d_b3[] = {0x00, 0x30};
static const uint8_t d_71[] = {0xD0};
static const uint8_t d_66[] = {0x02, 0x3F};
static const uint8_t d_be[] = {0x26, 0x00, 0x9D};
static const uint8_t d_70[] = {0x01, 0xA0, 0x11, 0x40, 0xE0, 0x00, 0x11, 0x69, 0x11, 0x00, 0x00, 0x1A};
static const uint8_t d_90[] = {0x04, 0x04, 0x55, 0x74, 0x00, 0x40, 0x43, 0x27, 0x27};
static const uint8_t d_91[] = {0x04, 0x04, 0x55, 0x75, 0x00, 0x40, 0x42, 0x27, 0x27};
static const uint8_t d_92[] = {0x04, 0x44, 0x55, 0xC0, 0x06, 0x00, 0x07, 0x05, 0x90, 0x27};
static const uint8_t d_93[] = {0x04, 0x43, 0x11, 0x00, 0x00, 0x00, 0x00, 0x05, 0x90, 0x27};
static const uint8_t d_94[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t d_95[] = {0x96, 0x16, 0x00, 0x00, 0xFF};
static const uint8_t d_96[] = {0x44, 0x53, 0x03, 0x12, 0x23, 0x24, 0x06, 0x05, 0x94, 0x27, 0x00, 0x44};
static const uint8_t d_97[] = {0x44, 0x53, 0x47, 0x56, 0x20, 0x20, 0x02, 0x01, 0x94, 0x27, 0x00, 0x44};
static const uint8_t d_ba[] = {0x55, 0x94, 0x2D, 0x94, 0x27};
static const uint8_t d_9a[] = {0x40, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00};
static const uint8_t d_9b[] = {0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00};
static const uint8_t d_9c[] = {0x5C, 0x12, 0x00, 0x00, 0x10, 0x12, 0x00, 0x00, 0x10, 0x02, 0x00, 0x00, 0x00};
static const uint8_t d_9d[] = {0x8A, 0x51, 0x00, 0x00, 0x00, 0x80, 0x1E, 0x01};
static const uint8_t d_9e[] = {0x51, 0x00, 0x00, 0x00, 0x80, 0x1E, 0x01};
static const uint8_t d_b4[] = {0x1D, 0x1C, 0x1E, 0x0B, 0x14, 0x02, 0x13, 0x09, 0x1E, 0x00, 0x1E, 0x10};
static const uint8_t d_b5[] = {0x1D, 0x1C, 0x1E, 0x0A, 0x15, 0x03, 0x11, 0x08, 0x1E, 0x01, 0x1E, 0x12};
static const uint8_t d_b6[] = {0x77, 0x77, 0x00, 0x0A, 0xFF, 0x0A, 0xFF};
static const uint8_t d_86[] = {0xCD, 0x04, 0xB1, 0x02, 0x58, 0x12, 0x58, 0x0C, 0x13, 0x01, 0xA5, 0x00, 0xA5, 0xA5};
static const uint8_t d_b7[] = {0x07, 0x0A, 0x0E, 0x06, 0x05, 0x03, 0x2B, 0x03, 0x03, 0x42, 0x07, 0x10, 0x10, 0x2E, 0x3F, 0x0D};
static const uint8_t d_b8[] = {0x07, 0x0A, 0x0D, 0x05, 0x05, 0x02, 0x2B, 0x02, 0x03, 0x42, 0x06, 0x10, 0x0F, 0x2E, 0x3F, 0x0D};
static const uint8_t d_b9[] = {0x23, 0x23};
static const uint8_t d_bf1[] = {0x10, 0x14, 0x14, 0x0B, 0x0B, 0x0B};
static const uint8_t d_73[] = {0x04, 0xDA, 0x12, 0x54, 0x47};
static const uint8_t d_77[] = {0x6B, 0x5B, 0xFD, 0xC3, 0xC5};
static const uint8_t d_7a[] = {0x15, 0x27};
static const uint8_t d_7b2[] = {0x04, 0x57};
static const uint8_t d_7e[] = {0x01, 0x0E};
static const uint8_t d_bf2[] = {0x36};
static const uint8_t d_e3[] = {0x40, 0x40};
static const uint8_t d_2a[] = {0x00, 0x00, 0x01, 0x3F};
static const uint8_t d_2b[] = {0x00, 0x00, 0x01, 0xDF};
static const uint8_t d_3a[] = {0x01}; /* ST77922 16-bit RGB565 */
static const uint8_t d_36[] = {0x00}; /* ST77922 MADCTL */
static const uint8_t d_35[] = {0x01};

static const StCmd ST_INIT[] = {
    {0xF1, d_f1, 1, 0}, {0x60, d_60, 3, 0}, {0x65, d_65, 1, 0}, {0x79, d_79, 1, 0},
    {0x7B, d_7b1, 3, 0}, {0x80, d_80, 11, 0}, {0x81, d_81, 4, 0}, {0x84, d_84, 2, 0},
    {0x87, d_87, 6, 0}, {0x88, d_88, 15, 0}, {0x89, d_89, 3, 0}, {0x8A, d_8a, 11, 0},
    {0x8B, d_8b, 9, 0}, {0x8C, d_8c, 13, 0}, {0x8D, d_8d, 1, 0}, {0x8E, d_8e, 6, 0},
    {0xB3, d_b3, 2, 0}, {0xF1, d_f1, 1, 0}, {0x71, d_71, 1, 0}, {0x66, d_66, 2, 0},
    {0xBE, d_be, 3, 0}, {0x70, d_70, 12, 0}, {0x90, d_90, 9, 0}, {0x91, d_91, 9, 0},
    {0x92, d_92, 10, 0}, {0x93, d_93, 10, 0}, {0x94, d_94, 6, 0}, {0x95, d_95, 5, 0},
    {0x96, d_96, 12, 0}, {0x97, d_97, 12, 0}, {0xBA, d_ba, 5, 0}, {0x9A, d_9a, 7, 0},
    {0x9B, d_9b, 7, 0}, {0x9C, d_9c, 13, 0}, {0x9D, d_9d, 8, 0}, {0x9E, d_9e, 7, 0},
    {0xB4, d_b4, 12, 0}, {0xB5, d_b5, 12, 0}, {0xB6, d_b6, 7, 0}, {0x86, d_86, 14, 0},
    {0xB7, d_b7, 16, 0}, {0xB8, d_b8, 16, 0}, {0xB9, d_b9, 2, 0}, {0xBF, d_bf1, 6, 0},
    {0xF2, d_f1, 1, 0}, {0x73, d_73, 5, 0}, {0x77, d_77, 5, 0}, {0x7A, d_7a, 2, 0},
    {0x7B, d_7b2, 2, 0}, {0x7E, d_7e, 2, 0}, {0xBF, d_bf2, 1, 0}, {0xE3, d_e3, 2, 0},
    {0xF0, d_f1, 1, 0}, {0xD0, d_f1, 1, 0}, {0x2A, d_2a, 4, 0}, {0x2B, d_2b, 4, 0},
    {0x21, nullptr, 0, 0}, {0x11, nullptr, 0, 120}, {0x29, nullptr, 0, 0},
    {0x3A, d_3a, 1, 0}, {0x36, d_36, 1, 0}, {0x35, d_35, 1, 20},
};

esp_lcd_panel_io_handle_t s_io = nullptr;
uint8_t* s_fb = nullptr;
uint8_t* s_tint_fb = nullptr; /* 1-bit solid light-gray selection plane (48 KB in PSRAM) */
uint16_t* s_strip = nullptr; /* 320 * 16 lines DMA buffer */
bool s_inv = false;
StaticSemaphore_t s_done_buf;
SemaphoreHandle_t s_done = nullptr;

bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void*) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(s_done, &woken);
  return woken == pdTRUE;
}

void st_cmd(uint8_t cmd, const uint8_t* data, size_t len) {
  int lcd_cmd = (0x02 << 24) | ((int)cmd << 8);
  ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_io, lcd_cmd, len ? data : nullptr, len));
}

void st_blit_strip(int y0, int rows, const uint16_t* px) {
  uint8_t ca[4] = {0x00, 0x00, 0x01, 0x3F};
  uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFF), (uint8_t)((y0 + rows - 1) >> 8),
                   (uint8_t)((y0 + rows - 1) & 0xFF)};
  st_cmd(0x2A, ca, 4);
  st_cmd(0x2B, ra, 4);
  int color_cmd = (0x32 << 24) | (0x2C << 8);
  ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(s_io, color_cmd, px, (size_t)ES_LCD_W * rows * sizeof(uint16_t)));
  // The single strip must remain untouched until the LCD DMA has consumed it.
  ESP_ERROR_CHECK(xSemaphoreTake(s_done, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT);
}

static inline uint16_t swap16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

void st_flush_fb() {
  if (!s_io || !s_fb || !s_strip) return;
  /* 16-level exact box-filtered warm-paper (#FAF3E3) -> deep ink (#24324D) ramp (RGB565 byte-swapped).
   * Exact 5:3 vertical (800->480) x 3:2 horizontal (480->320) area integration (total weight = 15)
   * eliminates Moire horizontal stripes on CrossPoint's dithered selection highlights and sharpens text. */
  static uint16_t RAMP[16];
  static uint16_t RAMP_TINT[16];
  static bool ramp_init = false;
  if (!ramp_init) {
    const int r0 = 0xFA, g0 = 0xF3, b0 = 0xE3; /* warm paper */
    const int rt = 0xE2, gt = 0xE6, bt = 0xEC; /* clean solid light gray for selection */
    const int r1 = 0x24, g1 = 0x32, b1 = 0x4D; /* navy ink */
    for (int i = 0; i <= 15; i++) {
      int r = r0 + ((r1 - r0) * i) / 15;
      int g = g0 + ((g1 - g0) * i) / 15;
      int b = b0 + ((b1 - b0) * i) / 15;
      RAMP[i] = swap16((uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)));

      int tr = rt + ((r1 - rt) * i) / 15;
      int tg = gt + ((g1 - gt) * i) / 15;
      int tb = bt + ((b1 - bt) * i) / 15;
      RAMP_TINT[i] = swap16((uint16_t)(((tr & 0xF8) << 8) | ((tg & 0xFC) << 3) | (tb >> 3)));
    }
    ramp_init = true;
  }

  auto is_ink = [&](int px, int py) -> int {
    uint8_t b = s_fb[py * 100 + (px >> 3)];
    bool bit = (b & (0x80u >> (px & 7))) != 0; /* 1=white, 0=black */
    if (s_inv) bit = !bit;
    return bit ? 0 : 1;
  };
  auto is_tinted = [&](int px, int py) -> bool {
    if (!s_tint_fb) return false;
    return (s_tint_fb[py * 100 + (px >> 3)] & (0x80u >> (px & 7))) != 0;
  };

  constexpr int STRIP_H = 16;
  for (int y0 = 0; y0 < ES_LCD_H; y0 += STRIP_H) {
    for (int dy = 0; dy < STRIP_H; dy++) {
      int sy = y0 + dy;
      /* Exact vertical 5/3 area weights for sy (always sum to 5) */
      int sy_grp = (sy / 3) * 5;
      int sy_mod = sy % 3;
      int ly[3], wy[3], ny = 2;
      if (sy_mod == 0) {
        ly[0] = sy_grp;     wy[0] = 3;
        ly[1] = sy_grp + 1; wy[1] = 2;
      } else if (sy_mod == 1) {
        ly[0] = sy_grp + 1; wy[0] = 1;
        ly[1] = sy_grp + 2; wy[1] = 3;
        ly[2] = sy_grp + 3; wy[2] = 1;
        ny = 3;
      } else {
        ly[0] = sy_grp + 3; wy[0] = 2;
        ly[1] = sy_grp + 4; wy[1] = 3;
      }

      uint16_t* dst = s_strip + dy * ES_LCD_W;
      for (int sx = 0; sx < ES_LCD_W; sx++) {
        /* Exact horizontal 3/2 area weights for sx (always sum to 3) */
        int sx_grp = (sx >> 1) * 3;
        int lx0, lx1, wx0, wx1;
        if ((sx & 1) == 0) {
          lx0 = sx_grp;     wx0 = 2;
          lx1 = sx_grp + 1; wx1 = 1;
        } else {
          lx0 = sx_grp + 1; wx0 = 1;
          lx1 = sx_grp + 2; wx1 = 2;
        }
        int py0 = 479 - lx0;
        int py1 = 479 - lx1;

        int ink = 0;
        for (int k = 0; k < ny; k++) {
          int row_ink = is_ink(ly[k], py0) * wx0 + is_ink(ly[k], py1) * wx1;
          ink += row_ink * wy[k];
        }
        dst[sx] = is_tinted(ly[0], py0) ? RAMP_TINT[ink] : RAMP[ink];
      }
    }
    st_blit_strip(y0, STRIP_H, s_strip);
  }
}
}  // namespace

HalDisplay display;
HalDisplay::HalDisplay() : einkDisplay(EPD_SCLK, EPD_MOSI, EPD_CS, EPD_DC, EPD_RST, EPD_BUSY) {}
HalDisplay::~HalDisplay() {}
HalDisplay::Controller HalDisplay::getController() const { return BoardConfig::ACTIVE.displayController; }

void HalDisplay::begin(bool seamless) {
  (void)seamless;
  if (s_io) return;
  if (!s_fb) s_fb = (uint8_t*)heap_caps_malloc(BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_fb) s_fb = (uint8_t*)malloc(BUFFER_SIZE);
  if (s_fb) memset(s_fb, 0xFF, BUFFER_SIZE);
  if (!s_tint_fb) s_tint_fb = (uint8_t*)heap_caps_malloc(BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (s_tint_fb) memset(s_tint_fb, 0x00, BUFFER_SIZE);
  if (!s_strip) s_strip = (uint16_t*)heap_caps_malloc(ES_LCD_W * 16 * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  ESP_ERROR_CHECK(s_fb && s_strip ? ESP_OK : ESP_ERR_NO_MEM);
  s_done = xSemaphoreCreateBinaryStatic(&s_done_buf);
  ESP_ERROR_CHECK(s_done ? ESP_OK : ESP_ERR_NO_MEM);

  Preferences prefs;
  if (prefs.begin("cplcd", true)) {
    s_brightness = constrain(prefs.getUChar("brightness", 80), 10, 100);
    s_savedBrightness = s_brightness;
    prefs.end();
  }
  ESP_ERROR_CHECK(ledcAttach(ES_PIN_BL, 5000, 8) ? ESP_OK : ESP_FAIL);
  ESP_ERROR_CHECK(ledcWrite(ES_PIN_BL, 0) ? ESP_OK : ESP_FAIL);

  spi_bus_config_t bus = {};
  bus.sclk_io_num = ES_PIN_CLK;
  bus.data0_io_num = ES_PIN_D0;
  bus.data1_io_num = ES_PIN_D1;
  bus.data2_io_num = ES_PIN_D2;
  bus.data3_io_num = ES_PIN_D3;
  bus.max_transfer_sz = ES_LCD_W * 16 * 2 + 16;
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_spi_config_t io_cfg = {};
  io_cfg.cs_gpio_num = ES_PIN_CS;
  io_cfg.dc_gpio_num = -1;
  io_cfg.spi_mode = 0;
  io_cfg.pclk_hz = 40 * 1000 * 1000;
  io_cfg.trans_queue_depth = 10;
  io_cfg.on_color_trans_done = on_color_trans_done;
  io_cfg.lcd_cmd_bits = 32;
  io_cfg.lcd_param_bits = 8;
  io_cfg.flags.quad_mode = 1;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &s_io));

  st_cmd(0x01, nullptr, 0); /* SWRESET */
  delay(120);
  for (size_t i = 0; i < sizeof(ST_INIT) / sizeof(ST_INIT[0]); i++) {
    st_cmd(ST_INIT[i].cmd, ST_INIT[i].data, ST_INIT[i].len);
    if (ST_INIT[i].delay_ms) delay(ST_INIT[i].delay_ms);
  }
  st_flush_fb();
  ESP_ERROR_CHECK(ledcWrite(ES_PIN_BL, (s_brightness * 255 + 50) / 100) ? ESP_OK : ESP_FAIL);
  const esp_err_t ota_err = esp_ota_mark_app_valid_cancel_rollback();
  if (ota_err != ESP_OK) LOG_ERR("LCD", "OTA validation failed: %s", esp_err_to_name(ota_err));
}

void HalDisplay::clearScreen(uint8_t color) const {
  if (s_fb) memset(s_fb, color, BUFFER_SIZE);
  if (s_tint_fb) memset(s_tint_fb, 0x00, BUFFER_SIZE);
}

extern "C" void antman_lcd_set_tint_pixel(int px, int py, bool on) {
  if (!s_tint_fb || px < 0 || px >= 800 || py < 0 || py >= 480) return;
  uint8_t& byte = s_tint_fb[py * 100 + (px >> 3)];
  uint8_t mask = (uint8_t)(0x80u >> (px & 7));
  if (on) byte |= mask;
  else byte &= (uint8_t)~mask;
}

extern "C" void antman_lcd_fill_tint_rect(int phyX0, int phyY0, int phyX1, int phyY1, bool on) {
  if (!s_tint_fb) return;
  if (phyX0 < 0) phyX0 = 0;
  if (phyY0 < 0) phyY0 = 0;
  if (phyX1 >= 800) phyX1 = 799;
  if (phyY1 >= 480) phyY1 = 479;
  if (phyX0 > phyX1 || phyY0 > phyY1) return;
  const int b0 = phyX0 >> 3;
  const int b1 = phyX1 >> 3;
  const uint8_t hMask = (uint8_t)(0xFFu >> (phyX0 & 7));
  const uint8_t tMask = (uint8_t)(0xFFu << (7 - (phyX1 & 7)));
  for (int py = phyY0; py <= phyY1; ++py) {
    uint8_t* row = s_tint_fb + py * 100;
    if (b0 == b1) {
      uint8_t m = hMask & tMask;
      if (on) row[b0] |= m;
      else row[b0] &= (uint8_t)~m;
    } else {
      if (on) {
        row[b0] |= hMask;
        if (b1 > b0 + 1) memset(row + b0 + 1, 0xFF, (size_t)(b1 - b0 - 1));
        row[b1] |= tMask;
      } else {
        row[b0] &= (uint8_t)~hMask;
        if (b1 > b0 + 1) memset(row + b0 + 1, 0x00, (size_t)(b1 - b0 - 1));
        row[b1] &= (uint8_t)~tMask;
      }
    }
  }
}
void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h, bool) const {
  if (!s_fb || !imageData) return;
  uint16_t wb = w / 8;
  for (uint16_t row = 0; row < h && (y + row) < DISPLAY_HEIGHT; row++) {
    memcpy(s_fb + (y + row) * DISPLAY_WIDTH_BYTES + (x / 8), imageData + row * wb, wb);
  }
}
void HalDisplay::displayBuffer(RefreshMode, bool) { st_flush_fb(); }
void HalDisplay::displayBufferAsync(RefreshMode) { st_flush_fb(); }
void HalDisplay::waitRefreshComplete() {}
bool HalDisplay::supportsAsyncRefresh() const { return false; }
HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode) const { return {}; }
void HalDisplay::setInverted(bool inverted) { s_inv = inverted; }
bool HalDisplay::isInverted() const { return s_inv; }
void HalDisplay::screenOff() {
  s_screenOff = true;
  ESP_ERROR_CHECK(ledcWrite(ES_PIN_BL, 0) ? ESP_OK : ESP_FAIL);
  st_cmd(0x28, nullptr, 0);  // DISPOFF
  st_cmd(0x10, nullptr, 0);  // SLPIN
  delay(120);
}
void HalDisplay::screenOn() {
  st_cmd(0x11, nullptr, 0);  // SLPOUT
  delay(120);
  st_flush_fb();
  st_cmd(0x29, nullptr, 0);  // DISPON
  delay(20);
  s_screenOff = false;
  ESP_ERROR_CHECK(ledcWrite(ES_PIN_BL, (s_brightness * 255 + 50) / 100) ? ESP_OK : ESP_FAIL);
}
uint8_t HalDisplay::getBacklightBrightness() const { return s_brightness; }
void HalDisplay::setBacklightBrightness(int percent) {
  const uint8_t next = constrain(percent, 10, 100);
  if (next == s_brightness) return;
  if (!ledcWrite(ES_PIN_BL, s_screenOff ? 0 : (next * 255 + 50) / 100)) {
    LOG_ERR("LCD", "Backlight PWM update failed");
    return;
  }
  s_brightness = next;
}
void HalDisplay::saveBacklightBrightness() const {
  if (s_brightness == s_savedBrightness) return;
  Preferences prefs;
  if (!prefs.begin("cplcd", false)) {
    LOG_ERR("LCD", "Brightness preferences unavailable");
    return;
  }
  if (prefs.putUChar("brightness", s_brightness) == 1) s_savedBrightness = s_brightness;
  else LOG_ERR("LCD", "Brightness save failed");
  prefs.end();
}
void HalDisplay::deepSleep() { screenOff(); }
void HalDisplay::controllerIdle() {}
uint8_t* HalDisplay::getFrameBuffer() const { return s_fb; }
uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) {
  if (sizeOut) *sizeOut = 0;
  return nullptr;
}
void HalDisplay::returnFrameBufferStorage() {}
bool HalDisplay::displayGrayscaleBase(GrayscaleMode, RefreshMode, bool) { st_flush_fb(); return false; }
void HalDisplay::displayGrayscaleBase(RefreshMode, bool) { st_flush_fb(); }
void HalDisplay::preconditionGrayscale() {}
void HalDisplay::preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}
void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t*) {}
void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t*) {}
void HalDisplay::cleanupGrayscaleBuffers(const uint8_t*) {}
void HalDisplay::displayGrayBuffer(bool) {
  /* No-op: s_fb holds a temporary E-Ink grayscale plane mask here (0x00 background + stippled AA bits).
   * The clean anti-aliased page was already flushed by displayBuffer() / displayGrayscaleBase(). */
}
void HalDisplay::writeGrayscalePlaneStrip(bool, const uint8_t*, uint16_t, uint16_t) {}
uint16_t HalDisplay::getDisplayWidth() const { return DISPLAY_WIDTH; }
uint16_t HalDisplay::getDisplayHeight() const { return DISPLAY_HEIGHT; }
uint16_t HalDisplay::getDisplayWidthBytes() const { return DISPLAY_WIDTH_BYTES; }
uint32_t HalDisplay::getBufferSize() const { return BUFFER_SIZE; }
