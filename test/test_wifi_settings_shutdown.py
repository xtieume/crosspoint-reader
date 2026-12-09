"""Run the Settings Wi-Fi result callback with a model radio, without firmware hardware."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/activities/settings/SettingsActivity.cpp").read_text()
network = source.split("case SettingAction::Network: {", 1)[1]
callback = network.split("[](const ActivityResult&) {", 1)[1].split("\n        });", 1)[0]

CHECK = r'''
#include <cassert>
constexpr int WIFI_MODE_NULL = 0, WIFI_STA = 1, WIFI_OFF = 0;
int saves = 0, restarts = 0, errors = 0, shutdowns = 0;
bool failShutdown = false;
struct {
  void saveToFile() { ++saves; }
} SETTINGS;
struct {
  int currentMode = WIFI_STA;
  int getMode() const { return currentMode; }
  bool mode(int next) {
    ++shutdowns;
    if (failShutdown) return false;
    currentMode = next;
    return true;
  }
  void disconnect(bool) {}
} WiFi;
struct RenderLock {};
void delay(int) {}
void silentRestartToSettings() { ++restarts; }
#define LOG_ERR(...) (++errors)
void complete() {
CALLBACK
}
int main() {
  // Both a successful connection and cancelled scan return through this callback.
  complete();
  assert(saves == 1);
#ifdef ANTMAN_ES3C35P
  assert(restarts == 0 && shutdowns == 1 && WiFi.getMode() == WIFI_OFF);
  WiFi.currentMode = WIFI_STA;
  failShutdown = true;
  complete();
  assert(restarts == 0 && errors == 1);
#else
  assert(restarts == 1 && shutdowns == 0);
#endif
  WiFi.currentMode = WIFI_MODE_NULL;
  const int previousRestarts = restarts, previousShutdowns = shutdowns;
  complete();
  assert(restarts == previousRestarts && shutdowns == previousShutdowns);
}
'''.replace("CALLBACK", callback)

if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="wifi-settings-", dir=ROOT / ".pio") as directory:
        work = Path(directory)
        (work / "check.cpp").write_text(CHECK)
        for flags in (["-DANTMAN_ES3C35P=1"], []):
            subprocess.run([
                "c++", "-std=c++17", *flags, str(work / "check.cpp"),
                "-o", str(work / "check"),
            ], check=True)
            subprocess.run([str(work / "check")], check=True)
    print("Settings Wi-Fi shutdown checks passed (ES3C35P and existing boards)")
