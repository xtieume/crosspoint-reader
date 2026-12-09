#include <BatteryMonitor.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <PowerManager.h>
#include <Preferences.h>
#include <SPI.h>
#include <XteinkDetect.h>
#include <esp_sleep.h>
#ifdef ANTMAN_ES3C35P
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <Wire.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#include "Es3c35pBootButton.h"
#include "Es3c35pBrightnessGesture.h"
#include "Es3c35pTouch.h"
#endif

#if FREEINK_DEVICE_LILYGO
#include <BoardT5S3.h>
#endif

// Global HalGPIO instance
HalGPIO gpio;

namespace {
#ifdef ANTMAN_ES3C35P
Es3c35pTouch esTouch;
Es3c35pBootButton bootButton;
Es3c35pBrightnessGesture brightnessGesture;

bool readEsTouchRegister(uint16_t reg, uint8_t* data, size_t size) {
  Wire.beginTransmission(0x55);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg));
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(static_cast<uint8_t>(0x55), size) != size) return false;
  for (size_t i = 0; i < size; ++i) data[i] = Wire.read();
  return true;
}

void updateEsTouch() {
  static bool initialized = false, ready = false;
  static uint8_t maxPoints = 1;
  static uint32_t lastPoll = 0;
  if (!initialized) {
    initialized = true;
    // First update is after LCD initialization, matching the working TDDI reset order.
    pinMode(48, OUTPUT);
    digitalWrite(48, LOW);
    delay(10);
    digitalWrite(48, HIGH);
    delay(80);
    ready = Wire.begin(38, 39, 400000);
    Wire.setTimeOut(50);
    if (!ready) LOG_ERR("TOUCH", "I2C initialization failed");
    uint8_t count = 0;
    if (ready && readEsTouchRegister(0x0009, &count, 1) && count >= 1 && count <= 5) maxPoints = count;
  }

  const uint32_t now = millis();
  bool pressed = esTouch.isPressed();
  auto point = esTouch.position();
  if (ready && now - lastPoll >= 8) {
    lastPoll = now;
    uint8_t info = 0, packet[7 * 5] = {};
    if (readEsTouchRegister(0x0010, &info, 1)) {
      if (!(info & 0x08))
        pressed = false;
      else if (readEsTouchRegister(0x0014, packet, 7 * maxPoints)) {
        pressed = Es3c35pTouch::parse(packet, 7 * maxPoints, point);
      }
    }
    // Failed reads retain the contact instead of inventing a release/tap.
  }
  esTouch.update(pressed, point, now);
}
#endif
constexpr char HW_NAMESPACE[] = "cphw";
constexpr char NVS_KEY_DEV_OVERRIDE[] = "dev_ovr";  // 0=auto, 1=x4, 2=x3
constexpr char NVS_KEY_DEV_CACHED[] = "dev_det";    // 0=unknown, 1=x4, 2=x3

enum class NvsDeviceValue : uint8_t { Unknown = 0, X4 = 1, X3 = 2 };

NvsDeviceValue readNvsDeviceValue(const char* key, NvsDeviceValue defaultValue) {
  Preferences prefs;
  if (!prefs.begin(HW_NAMESPACE, true)) {
    return defaultValue;
  }
  const uint8_t raw = prefs.getUChar(key, static_cast<uint8_t>(defaultValue));
  prefs.end();
  if (raw > static_cast<uint8_t>(NvsDeviceValue::X3)) {
    return defaultValue;
  }
  return static_cast<NvsDeviceValue>(raw);
}

void writeNvsDeviceValue(const char* key, NvsDeviceValue value) {
  Preferences prefs;
  if (!prefs.begin(HW_NAMESPACE, false)) {
    return;
  }
  prefs.putUChar(key, static_cast<uint8_t>(value));
  prefs.end();
}

HalGPIO::DeviceType nvsToDeviceType(NvsDeviceValue value) {
  return value == NvsDeviceValue::X3 ? HalGPIO::DeviceType::X3 : HalGPIO::DeviceType::X4;
}

HalGPIO::DeviceType detectDeviceTypeWithFingerprint() {
  // Explicit override for recovery/support:
  // 0 = auto, 1 = force X4, 2 = force X3
  const NvsDeviceValue overrideValue = readNvsDeviceValue(NVS_KEY_DEV_OVERRIDE, NvsDeviceValue::Unknown);
  if (overrideValue == NvsDeviceValue::X3 || overrideValue == NvsDeviceValue::X4) {
    LOG_INF("HW", "Device override active: %s", overrideValue == NvsDeviceValue::X3 ? "X3" : "X4");
    return nvsToDeviceType(overrideValue);
  }

  const NvsDeviceValue cachedValue = readNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::Unknown);
  if (cachedValue == NvsDeviceValue::X3 || cachedValue == NvsDeviceValue::X4) {
    LOG_INF("HW", "Using cached device type: %s", cachedValue == NvsDeviceValue::X3 ? "X3" : "X4");
    return nvsToDeviceType(cachedValue);
  }

  // No cache yet: use FreeInk's canonical two-pass X3 fingerprint and persist
  // only confirmed results. Inconclusive probes deliberately remain uncached.
  uint8_t score1 = 0;
  uint8_t score2 = 0;
  const freeink::XteinkVerdict verdict = freeink::detectXteinkVerdict(&score1, &score2);
  LOG_INF("HW", "Xteink probe scores: pass1=%u pass2=%u verdict=%u", score1, score2, static_cast<unsigned>(verdict));

  if (verdict == freeink::XteinkVerdict::X3Confirmed) {
    writeNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::X3);
    return HalGPIO::DeviceType::X3;
  }

  if (verdict == freeink::XteinkVerdict::X4Confirmed) {
    writeNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::X4);
    return HalGPIO::DeviceType::X4;
  }

  // Conservative fallback for first boot with inconclusive probes.
  return HalGPIO::DeviceType::X4;
}

}  // namespace

void HalGPIO::begin() {
#if FREEINK_MCU_C3
  _deviceType = detectDeviceTypeWithFingerprint();
  BoardConfig::selectDevice(deviceIsX3() ? BoardConfig::Board::XteinkX3 : BoardConfig::Board::XteinkX4);

  // Resolve the per-batch controller before SPI owns the display pins. FreeInk
  // checks the OEM hw_calib/screenType value first, then falls back to its
  // two-pass display-bus probe. X3's facade keys panel selection off the sibling
  // board profile, so preserve a detected UC8279 through setDisplayX3().
  freeink::applyXteinkDisplayController();
  if (deviceIsX3() && BoardConfig::ACTIVE.displayController == BoardConfig::DisplayController::UC8279) {
    BoardConfig::selectDevice(BoardConfig::Board::XteinkX3Uc8279);
  }

  SPI.begin(EPD_SCLK, SPI_MISO, EPD_MOSI, EPD_CS);

  if (deviceIsX4()) {
    pinMode(BAT_GPIO0, INPUT);
    pinMode(UART0_RXD, INPUT);
  }
#else
  _deviceType = DeviceType::X4;
#endif
#ifdef ANTMAN_ES3C35P
  /* LCDWIKI ES3C35P: SDMMC 4-bit (CLK=5, CMD=4, D0=6, D1=7, D2=2, D3=3), Touch 0x55 (SDA=38, SCL=39, RST=48), BOOT=0 */
  BoardConfig::ACTIVE.sd.powerEnable = BoardConfig::PIN_UNASSIGNED;
  BoardConfig::ACTIVE.sdmmc = {5, 4, 6, 7, 2, 3, 4};
  BoardConfig::ACTIVE.touch = BoardConfig::NO_TOUCH;
  /* Keep input.power UNASSIGNED so CrossPoint's power-button sleep handler never hijacks BOOT (GPIO0) */
  BoardConfig::ACTIVE.input = {BoardConfig::PIN_UNASSIGNED, BoardConfig::PIN_UNASSIGNED,
                               BoardConfig::PIN_UNASSIGNED, BoardConfig::PIN_UNASSIGNED,
                               BoardConfig::PIN_UNASSIGNED, BoardConfig::PIN_UNASSIGNED,
                               BoardConfig::PIN_UNASSIGNED, false};
  BoardConfig::ACTIVE.batteryAdc = 8;
  BoardConfig::ACTIVE.batteryChargeStatus = BoardConfig::PIN_UNASSIGNED;
  // X4 Pro's RTC/gauge share a reversed I2C bus and do not exist on this board.
  BoardConfig::ACTIVE.batteryGauge = BoardConfig::NO_GAUGE;
  BoardConfig::ACTIVE.sensors = BoardConfig::NO_SENSORS;
  BoardConfig::ACTIVE.frontlight = {BoardConfig::PIN_UNASSIGNED, 0, 0, false, BoardConfig::PIN_UNASSIGNED};
  pinMode(0, INPUT_PULLUP);
#endif
  if (BoardConfig::ACTIVE.usbDetect >= 0 && !BoardConfig::ACTIVE.usbDetectActiveHigh) {
    pinMode(BoardConfig::ACTIVE.usbDetect, INPUT_PULLUP);
  }
  inputMgr.begin();
#ifdef ANTMAN_ES3C35P
  // Publish touch capability after SDK init; this HAL owns the ST77922 controller.
  BoardConfig::ACTIVE.touch.controller = BoardConfig::TouchController::St77922;
  BoardConfig::ACTIVE.touch.sda = 38;
  BoardConfig::ACTIVE.touch.scl = 39;
  BoardConfig::ACTIVE.touch.irq = 47;
  BoardConfig::ACTIVE.touch.reset = 48;
  BoardConfig::ACTIVE.touch.i2cAddress = 0x55;
  pinMode(0, INPUT_PULLUP);
#endif
#if FREEINK_DEVICE_LILYGO
  // T5S3 IO48 key sits behind the PCA9535 expander. Mirrors BoardT5S3::begin(), which also
  // re-inits I2C/SPI and is unsafe to call here. inputMgr.begin() has started Wire.
  if (BoardConfig::ACTIVE.board == BoardConfig::Board::LilyGoT5S3) {
    BoardT5S3::setPca9535PinMode(PCA9535_IO12_BUTTON, INPUT);
    InputManager::setButtonHook(
        []() -> uint8_t { return BoardT5S3::readButton() ? static_cast<uint8_t>(1U << InputManager::BTN_DOWN) : 0; });
  }
#endif
}

extern "C" void antman_reboot_to_mochi(void) {
#ifdef ANTMAN_ES3C35P
  const esp_partition_t* ota0 =
      esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  if (ota0) {
    const esp_err_t err = esp_ota_set_boot_partition(ota0);
    LOG_INF("BOOT", "Switch to Mochi ota_0: %s", esp_err_to_name(err));
    if (err == ESP_OK) {
      delay(50);
      esp_restart();
    }
  }
#endif
}

void HalGPIO::update() {
  inputMgr.update();
#ifdef ANTMAN_ES3C35P
  switch (bootButton.update(digitalRead(0) == LOW, millis())) {
    case Es3c35pBootButton::Action::Sleep:
      powerManager.requestScreenOff();
      break;
    case Es3c35pBootButton::Action::Mochi:
      antman_reboot_to_mochi();
      break;
    case Es3c35pBootButton::Action::None:
      break;
  }
  updateEsTouch();
#endif
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  tapPressEdge = false;
  if (tapPhase == 2) {
    tapPhase = 0;
  } else if (tapPhase == 1 && millis() - tapDownMs >= tapHoldMs) {
    tapPhase = 2;
  }
#endif
  const uint8_t pageButtons = inputMgr.capacitivePageButtonMask();
  capacitivePagePressed = (pageButtons & ~previousCapacitivePageButtons) != 0;
  previousCapacitivePageButtons = pageButtons;
  const bool connected = isUsbConnected();
  usbStateChanged = (connected != lastUsbConnected);
  lastUsbConnected = connected;
}

bool HalGPIO::wasUsbStateChanged() const { return usbStateChanged; }

#ifdef ANTMAN_ES3C35P
void HalGPIO::consumeWakeInput() {
  bootButton.consumeUntilRelease();
  brightnessGesture = Es3c35pBrightnessGesture{};
  esTouch.suppress();
}

bool HalGPIO::handleReaderBrightnessGesture() {
  const auto point = esTouch.position();
  const auto result = brightnessGesture.update(esTouch.isPressed(), point.x, point.y, display.getBacklightBrightness());
  // Suppress before the release reaches global Home/Back gestures, while raw tracking continues.
  if (brightnessGesture.ownsContact() || result.save) esTouch.suppress();
  display.setBacklightBrightness(result.percent);
  if (result.save) {
    display.saveBacklightBrightness();
  }
  return result.consumed;
}
#endif

bool HalGPIO::isPressed(uint8_t buttonIndex) const { return inputMgr.isPressed(buttonIndex); }

void HalGPIO::prepareForDeepSleep() {
  if (!inputMgr.prepareForDeepSleep()) LOG_ERR("GPIO", "Failed to put touch controller to sleep");
}

bool HalGPIO::wasPressed(uint8_t buttonIndex) const { return inputMgr.wasPressed(buttonIndex); }

bool HalGPIO::wasAnyPressed() const { return inputMgr.wasAnyPressed(); }

bool HalGPIO::wasReleased(uint8_t buttonIndex) const { return inputMgr.wasReleased(buttonIndex); }

bool HalGPIO::wasAnyReleased() const { return inputMgr.wasAnyReleased(); }

bool HalGPIO::rawInputActive() {
#ifdef ANTMAN_ES3C35P
  if (digitalRead(0) == LOW) return true;
#endif
  if (inputMgr.isPowerButtonPhysicallyPressed()) return true;
#if FREEINK_DEVICE_LILYGO
  if (BoardConfig::ACTIVE.board == BoardConfig::Board::LilyGoT5S3 && BoardT5S3::readButton()) return true;
#endif
  // XteinkAdcLadder profiles hold ladder button numbers in these fields, not GPIOs.
  if (BoardConfig::ACTIVE.inputStyle != BoardConfig::InputStyle::XteinkAdcLadder) {
    const int8_t pins[] = {BoardConfig::ACTIVE.input.back, BoardConfig::ACTIVE.input.confirm,
                           BoardConfig::ACTIVE.input.left, BoardConfig::ACTIVE.input.right,
                           BoardConfig::ACTIVE.input.up,   BoardConfig::ACTIVE.input.down};
    for (const int8_t pin : pins) {
      if (pin >= 0 && digitalRead(pin) == LOW) return true;
    }
  }
  return inputMgr.isAdcLadderPhysicallyPressed();
}

unsigned long HalGPIO::getHeldTime() const { return inputMgr.getHeldTime(); }

unsigned long HalGPIO::getPowerButtonHeldTime() const { return inputMgr.getPowerButtonHeldTime(); }

bool HalGPIO::hasTouch() const {
#ifdef ANTMAN_ES3C35P
  return true;
#else
  return inputMgr.hasTouch();
#endif
}

bool HalGPIO::hasHomeKey() const { return BoardConfig::hasHomeKey(); }

bool HalGPIO::wasHomeKeyPressed() const { return inputMgr.wasHomeKeyPressed(); }

bool HalGPIO::wasHomeKeyTapped() const { return inputMgr.wasHomeKeyTapped(); }

bool HalGPIO::hasToggleSwitch() const { return inputMgr.hasToggleSwitch(); }

bool HalGPIO::isToggleSwitchOn() const { return inputMgr.isToggleSwitchOn(); }

bool HalGPIO::wasHomeKeyLongPressed() const { return inputMgr.wasHomeKeyLongPressed(); }

bool HalGPIO::wasTouchTap(float& nx, float& ny) const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase == 2) {
    nx = tapNx;
    ny = tapNy;
    return true;
  }
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.tap(nx, ny);
#else
  return inputMgr.wasTouchTap(nx, ny);
#endif
}

bool HalGPIO::wasTouchDown(float& nx, float& ny) const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPressEdge) {
    nx = tapNx;
    ny = tapNy;
    return true;
  }
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.pressedAt(nx, ny);
#else
  return inputMgr.wasTouchPressedAt(nx, ny);
#endif
}

bool HalGPIO::wasTouchReleased() const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase != 0) return tapPhase == 2;
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.released();
#else
  return inputMgr.wasTouchReleased();
#endif
}

bool HalGPIO::isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase == 1) {
    nx = tapNx;
    ny = tapNy;
    heldMs = millis() - tapDownMs;
    return true;
  }
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.candidate(nx, ny, heldMs, millis());
#else
  return inputMgr.isTouchTapCandidate(nx, ny, heldMs);
#endif
}

bool HalGPIO::isTouchHeldAt(float& nx, float& ny) const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase == 1) {
    nx = tapNx;
    ny = tapNy;
    return true;
  }
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.held(nx, ny);
#else
  return inputMgr.isTouchHeldAt(nx, ny);
#endif
}

bool HalGPIO::wasTouchLongPress(float& nx, float& ny) const {
#ifdef ANTMAN_ES3C35P
  return esTouch.longPress(nx, ny);
#else
  return inputMgr.wasTouchLongPress(nx, ny);
#endif
}

void HalGPIO::suppressTouchContact() {
#ifdef ANTMAN_ES3C35P
  esTouch.suppress();
#else
  inputMgr.suppressTouchContact();
#endif
}

unsigned long HalGPIO::lastTouchHeldMs() const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase == 2) return tapHoldMs;
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.duration();
#else
  return inputMgr.lastTouchHeldMs();
#endif
}

bool HalGPIO::wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const {
#ifdef ANTMAN_ES3C35P
  return esTouch.swipe(nxStart, nyStart, nxEnd, nyEnd);
#else
  return inputMgr.wasSwipe(nxStart, nyStart, nxEnd, nyEnd);
#endif
}

bool HalGPIO::wasTouchActivity() const {
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
  if (tapPhase != 0) return true;
#endif
#ifdef ANTMAN_ES3C35P
  return esTouch.activity();
#else
  return inputMgr.wasTouchActivity();
#endif
}

void HalGPIO::setSharedConfirmPowerShortPressEmitsPower(const bool enabled) {
  InputManager::setSharedConfirmPowerShortPressEmitsPower(enabled);
}

bool HalGPIO::hasEdgeSideButtons() const {
  return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Pro ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Classic;
}

bool HalGPIO::isXteinkDevice() const {
  return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4;
}

bool HalGPIO::verifyPowerButtonWakeup() {
  // M5Paper v1.1: the classic ESP32's reset-to-setup() latency exceeds a normal
  // wheel click, so a click wake is always released before this samples and
  // verification would re-sleep on every wake. Its wheel has hard external
  // pull-ups, so the ghost-wake debounce this implements is not needed.
  if (BoardConfig::isPaperMono() || BoardConfig::isM5PaperV11() || BoardConfig::ACTIVE.input.power < 0) {
    return true;
  }

  constexpr unsigned long POWER_WAKE_STABILITY_MS = 10;
  const bool heldAtFirstSample = inputMgr.isPowerButtonPhysicallyPressed();
  const unsigned long sampleStart = millis();
  inputMgr.update();
  while (millis() - sampleStart < POWER_WAKE_STABILITY_MS || inputMgr.isDebouncePending()) {
    delay(1);
    inputMgr.update();
  }
  return heldAtFirstSample && inputMgr.isPowerButtonPhysicallyPressed();
}

bool HalGPIO::isUsbConnected() const {
  if (!deviceIsX3() && BoardConfig::ACTIVE.usbDetect >= 0) {
    return digitalRead(BoardConfig::ACTIVE.usbDetect) == (BoardConfig::ACTIVE.usbDetectActiveHigh ? HIGH : LOW);
  }
  // X3 uses GPIO20 for I2C, not USB detection. Boards without a digital
  // USB-detect line (e.g. Sticky, whose PWR_IN_VOLT is an analog
  // divider): infer external power from charging state instead. BatteryMonitor
  // picks the board's best source — charger IC status, gauge Current() sign, or
  // a /STAT pin — and reports false on boards with no battery telemetry at all.
  // A charger IC that reports its input rail (BQ25896, SGM41562, M5 PMIC)
  // answers directly; otherwise infer from charging state, where charge
  // termination at 100% reads as "not connected".
  static const BatteryMonitor battery;
  bool known = false;
  const bool present = battery.isExternalPowerPresent(&known);
  if (known) return present;
  return battery.isCharging();
}

bool HalGPIO::coldBootImpliesPowerButton() const {
  // Xteink-style power topology: the power button energizes the rail until
  // firmware latches it, so a no-USB POWERON can only be a still-held button
  // boot, and plugging USB into an off device should charge-sleep, not boot.
  // Everything else boots on any cold boot: boards with no USB detection at
  // all (M5Paper v1.1, PaperColor, Murphy, de-link) would misread USB and
  // post-flash boots as battery button boots, and STAT-only boards like the
  // EEGO A4 misread them the same way once the charger terminates at 100%
  // (STAT inactive reads as "no USB").
  // The Metalio sleeps powered off and only its button turns it back on.
  return isXteinkDevice() || BoardConfig::isPaperMono() || BoardConfig::isSticky() || BoardConfig::isMetalioEInk4();
}

HalGPIO::WakeupReason HalGPIO::getWakeupReason() const {
  const auto wakeupCause = esp_sleep_get_wakeup_cause();
  const auto resetReason = esp_reset_reason();

  const bool usbConnected = isUsbConnected();

  if (resetReason == ESP_RST_DEEPSLEEP &&
      (wakeupCause == ESP_SLEEP_WAKEUP_GPIO || wakeupCause == ESP_SLEEP_WAKEUP_EXT1)) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && !usbConnected &&
      coldBootImpliesPowerButton()) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_UNKNOWN && usbConnected) {
    return WakeupReason::AfterFlash;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && usbConnected) {
    return WakeupReason::AfterUSBPower;
  }
  return WakeupReason::Other;
}
