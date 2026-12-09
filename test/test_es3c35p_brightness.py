"""Native checks for edge-drag ownership, PWM limits, persistence and sleep restore."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
display = (ROOT / "lib/hal/HalDisplay_es3c35p.inl").read_text()
methods = display.split("void HalDisplay::screenOff() {", 1)[1].split("void HalDisplay::deepSleep()", 1)[0]
methods = "void HalDisplay::screenOff() {" + methods
gpio_source = (ROOT / "lib/hal/HalGPIO.cpp").read_text()
handler = gpio_source.split("bool HalGPIO::handleReaderBrightnessGesture() {", 1)[1].split("\n}\n#endif", 1)[0]
menu = (ROOT / "src/activities/reader/EpubReaderMenuActivity.cpp").read_text()
menu_handler = menu.split("bool EpubReaderMenuActivity::handleDeviceAction(MenuAction action) {", 1)[1].split("\n}\n#endif", 1)[0]
check = r'''
#include <cassert>
#include <cstdint>
#include <vector>
#include "Es3c35pBrightnessGesture.h"
#include "Es3c35pTouch.h"
int duty = -1, writes = 0, errors = 0, saved = 0, saves = 0, elapsed = 0;
bool pwmOk = true, nvsOk = true;
constexpr int ES_PIN_BL = 41, ESP_OK = 0, ESP_FAIL = 1;
uint8_t s_brightness = 80, s_savedBrightness = 80;
bool s_screenOff = false;
std::vector<int> commands;
int constrain(int value, int lo, int hi) { return std::clamp(value, lo, hi); }
bool ledcWrite(int pin, int value) { assert(pin == 41); ++writes; if (pwmOk) duty = value; return pwmOk; }
void st_cmd(int cmd, const void*, int) { commands.push_back(cmd); }
void st_flush_fb() { commands.push_back(256); }
void delay(int ms) { elapsed += ms; }
#define ESP_ERROR_CHECK(result) assert((result) == ESP_OK)
#define LOG_ERR(...) (++errors)
struct Preferences {
  bool begin(const char*, bool) { return nvsOk; }
  int putUChar(const char*, uint8_t value) { saved = value; ++saves; return 1; }
  void end() {}
};
struct HalDisplay {
  void screenOff(); void screenOn();
  uint8_t getBacklightBrightness() const;
  void setBacklightBrightness(int);
  void saveBacklightBrightness() const;
};
METHODS
HalDisplay display;
Es3c35pTouch esTouch;
Es3c35pBrightnessGesture brightnessGesture;
struct HalGPIO { bool handleReaderBrightnessGesture(); };
bool HalGPIO::handleReaderBrightnessGesture() {
HANDLER
}
int sleepRequests = 0, reboots = 0;
struct { void requestScreenOff() { ++sleepRequests; } } powerManager;
void antman_reboot_to_mochi() { ++reboots; }
struct EpubReaderMenuActivity {
  enum class MenuAction { SLEEP, MOCHI, BRIGHTNESS_DOWN, BRIGHTNESS_UP, OTHER };
  static bool handleDeviceAction(MenuAction action);
};
bool EpubReaderMenuActivity::handleDeviceAction(MenuAction action) {
MENU_HANDLER
}
int main() {
  Es3c35pBrightnessGesture gesture;
  assert(!gesture.update(true, 80, 200, 80).consumed);
  assert(!gesture.update(true, 20, 100, 80).consumed); // entering edge mid-contact is not a drag
  gesture.update(false, 20, 100, 80);
  assert(gesture.update(true, 20, 200, 80).consumed);
  auto up = gesture.update(true, 20, 140, 80);
  assert(up.consumed && up.percent == 98 && !up.save);
  auto lift = gesture.update(false, 20, 140, 98);
  assert(lift.consumed && lift.save);
  gesture.update(true, 10, 200, 80);
  assert(gesture.update(true, 10, 470, 80).percent == 10);
  gesture.update(false, 10, 470, 10);
  gesture.update(true, 10, 200, 80);
  assert(gesture.update(true, 10, 0, 80).percent == 100);
  gesture.update(false, 10, 0, 100);
  gesture.update(true, 10, 200, 80);
  assert(!gesture.update(false, 10, 200, 80).consumed); // edge tap still turns pages
  gesture.update(true, 10, 200, 80);
  assert(!gesture.update(true, 80, 201, 80).consumed); // horizontal page swipe survives
  assert(!gesture.update(false, 80, 201, 80).save);
  HalDisplay display;
  display.setBacklightBrightness(-10); assert(duty == 26 && display.getBacklightBrightness() == 10);
  display.setBacklightBrightness(200); assert(duty == 255 && display.getBacklightBrightness() == 100);
  display.setBacklightBrightness(73); assert(duty == 186);
  display.saveBacklightBrightness(); display.saveBacklightBrightness();
  assert(saved == 73 && saves == 1);
  display.screenOff(); assert(duty == 0);
  display.setBacklightBrightness(80); assert(duty == 0);
  display.screenOn(); assert(duty == 204 && display.getBacklightBrightness() == 80);
  assert((commands == std::vector<int>{0x28, 0x10, 0x11, 256, 0x29}) && elapsed == 260);
  pwmOk = false; display.setBacklightBrightness(50);
  assert(display.getBacklightBrightness() == 80 && errors == 1);
  nvsOk = false; display.saveBacklightBrightness();
  assert(errors == 2 && saves == 1);
  // The actual HAL suppresses while held, before global navigation sees the release.
  pwmOk = nvsOk = true;
  HalGPIO gpio;
  esTouch.update(true, {20, 430}, 0);
  assert(gpio.handleReaderBrightnessGesture());
  esTouch.update(true, {20, 350}, 50);
  assert(gpio.handleReaderBrightnessGesture());
  esTouch.update(false, {20, 350}, 100);
  esTouch.update(false, {20, 350}, 140);
  float sx, sy, ex, ey;
  assert(!esTouch.swipe(sx, sy, ex, ey) && !esTouch.tap(sx, sy));
  assert(gpio.handleReaderBrightnessGesture());
  using Menu = EpubReaderMenuActivity;
  assert(Menu::handleDeviceAction(Menu::MenuAction::SLEEP) && sleepRequests == 1);
  assert(Menu::handleDeviceAction(Menu::MenuAction::MOCHI) && reboots == 1);
  display.setBacklightBrightness(60);
  assert(Menu::handleDeviceAction(Menu::MenuAction::BRIGHTNESS_DOWN));
  assert(s_brightness == 50 && saved == 50);
  assert(Menu::handleDeviceAction(Menu::MenuAction::BRIGHTNESS_UP));
  assert(s_brightness == 60 && saved == 60);
  assert(!Menu::handleDeviceAction(Menu::MenuAction::OTHER));
}
'''.replace("METHODS", methods).replace("MENU_HANDLER", menu_handler).replace("HANDLER", handler)

with tempfile.TemporaryDirectory(prefix="es3c35p-brightness-") as directory:
    work = Path(directory)
    (work / "check.cpp").write_text(check)
    subprocess.run(["c++", "-std=c++17", "-I", str(ROOT / "lib/hal"), str(work / "check.cpp"),
                    "-o", str(work / "check")], check=True)
    subprocess.run([str(work / "check")], check=True)
print("ES3C35P edge swipe, tap/page-swipe preservation, PWM clamp, NVS and sleep restore passed")
