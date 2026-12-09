"""Exercise the actual ES3C35P BOOT polling code on the host."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "lib/hal/HalGPIO.cpp").read_text()
poll = source.split("void HalGPIO::update() {", 1)[1].split("#ifdef ANTMAN_ES3C35P", 1)[1]
poll = poll.split("  updateEsTouch();", 1)[0]
header = ROOT / "lib/hal/Es3c35pBootButton.h"
check = r'''
#include <cassert>
#include <cstdint>
HEADER
constexpr int LOW = 0;
uint32_t clockMs = 0;
bool down = false;
int sleepRequests = 0, reboots = 0;
struct { void requestScreenOff() { ++sleepRequests; } } powerManager;
unsigned long millis() { return clockMs; }
int digitalRead(int) { return down ? LOW : 1; }
void antman_reboot_to_mochi() { ++reboots; }
void poll(uint32_t now, bool pressed) {
  clockMs = now;
  down = pressed;
  POLL
}
int main() {
  poll(0, false); poll(30, false);
  poll(100, true); poll(130, true);
  poll(200, false); poll(230, false);
  assert(sleepRequests == 1 && reboots == 0);
  // Contact bounce must not make another click.
  poll(300, true); poll(310, false); poll(340, false);
  assert(sleepRequests == 1 && reboots == 0);
  poll(400, true); poll(430, true); poll(1199, true);
  assert(reboots == 0);
  poll(1200, true);
  assert(reboots == 1);
  poll(1300, false); poll(1330, false);
  assert(sleepRequests == 1);
WAKE_TEST
}
'''.replace("POLL", poll)
check = check.replace("HEADER", '#include "Es3c35pBootButton.h"\nEs3c35pBootButton bootButton;' if header.exists() else "")
check = check.replace("WAKE_TEST", r'''
  bootButton.consumeUntilRelease();
  poll(2000, true); poll(4000, true);
  poll(4010, false); poll(4020, true); poll(4040, false); poll(4070, false);
  assert(sleepRequests == 1 && reboots == 1);
  poll(4100, true); poll(4130, true); poll(4200, false); poll(4230, false);
  assert(sleepRequests == 2 && reboots == 1);
  // Unsigned subtraction keeps the hold threshold correct across millis wrap.
  poll(UINT32_MAX - 400, true); poll(UINT32_MAX - 370, true); poll(399, true);
  assert(reboots == 2);
''' if header.exists() else "")

with tempfile.TemporaryDirectory(prefix="es3c35p-sleep-") as directory:
    work = Path(directory)
    (work / "check.cpp").write_text(check)
    subprocess.run(["c++", "-std=c++17", "-I", str(ROOT / "lib/hal"), str(work / "check.cpp"),
                    "-o", str(work / "check")], check=True)
    subprocess.run([str(work / "check")], check=True)
print("ES3C35P BOOT debounce, short/long press, wake consumption and timer wrap passed")

power = (ROOT / "lib/hal/HalPowerManager.cpp").read_text()
sleep_body = power.split("void HalPowerManager::lightSleep(HalGPIO& gpio) const {", 1)[1].split("\n}\n#endif", 1)[0]
sleep_check = r'''
#include <cassert>
#include <cstdint>
#include <string>
using esp_err_t = int;
constexpr int ESP_OK = 0, WIFI_MODE_NULL = 0, LOW = 0;
constexpr int GPIO_NUM_0 = 0, GPIO_INTR_LOW_LEVEL = 1, GPIO_INTR_DISABLE = 0, ESP_SLEEP_WAKEUP_GPIO = 7;
uint32_t clockMs = 0, wakeHeldUntil = 0;
int stopError = 0, armError = 0, sleepError = 0, errors = 0;
bool wifiOn = true;
std::string events;
unsigned long millis() { return clockMs; }
void delay(unsigned ms) { clockMs += ms; }
int digitalRead(int) { return clockMs < wakeHeldUntil ? LOW : 1; }
const char* esp_err_to_name(int) { return "error"; }
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) (++errors)
struct { int getMode() const { return wifiOn ? 1 : WIFI_MODE_NULL; } } WiFi;
esp_err_t esp_wifi_stop() { events += "stop "; return stopError; }
esp_err_t esp_wifi_start() { events += "start "; return ESP_OK; }
esp_err_t gpio_wakeup_enable(int pin, int level) {
  assert(pin == GPIO_NUM_0 && level == GPIO_INTR_LOW_LEVEL && clockMs >= wakeHeldUntil + 30);
  events += "arm "; return armError;
}
esp_err_t esp_sleep_enable_gpio_wakeup() { events += "enable "; return ESP_OK; }
esp_err_t esp_light_sleep_start() {
  events += "sleep "; clockMs += 5000; wakeHeldUntil = clockMs + 1500; return sleepError;
}
esp_err_t gpio_wakeup_disable(int) { events += "disarm "; return ESP_OK; }
esp_err_t gpio_set_intr_type(int, int) { events += "interrupt-off "; return ESP_OK; }
esp_err_t esp_sleep_disable_wakeup_source(int) { events += "wake-off "; return ESP_OK; }
struct HalGPIO {
  void consumeWakeInput() { assert(clockMs >= wakeHeldUntil + 30); events += "consume "; }
};
struct { void screenOff() { events += "off "; } void screenOn() { events += "on "; } } display;
void lightSleep(HalGPIO& gpio) {
BODY
}
int main() {
  HalGPIO gpio;
  // The sleep-request button can still be held; wake can be held longer than 800 ms.
  wakeHeldUntil = 100;
  lightSleep(gpio);
  assert(events == "stop off arm enable sleep disarm interrupt-off wake-off consume on start ");
  assert(errors == 0);
  events.clear(); stopError = 1;
  lightSleep(gpio);
  assert(events == "stop " && errors == 1);
  events.clear(); stopError = 0; armError = 1;
  lightSleep(gpio);
  assert(events == "stop off arm disarm interrupt-off wake-off consume on start " && errors == 2);
  events.clear(); armError = 0; sleepError = 1; wifiOn = false;
  lightSleep(gpio);
  assert(events == "off arm enable sleep disarm interrupt-off wake-off consume on " && errors == 3);
}
'''.replace("BODY", sleep_body)

with tempfile.TemporaryDirectory(prefix="es3c35p-power-") as directory:
    work = Path(directory)
    (work / "check.cpp").write_text(sleep_check)
    subprocess.run(["c++", "-std=c++17", str(work / "check.cpp"), "-o", str(work / "check")], check=True)
    subprocess.run([str(work / "check")], check=True)
print("ES3C35P light-sleep wake arming, long wake hold, WiFi restore and failure recovery passed")
