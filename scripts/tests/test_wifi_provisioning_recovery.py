"""Exercise the timer, Wi-Fi mode handoff, and UI after a failed configuration hotspot."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "vendor_overrides/78__esp-wifi-connect"


def between(source, first, following):
    return source[source.index(first):source.index(following, source.index(first))]


class ProvisioningRecoveryTests(unittest.TestCase):
    def test_manual_hotspot_failure_keeps_voice_available_on_saved_wifi(self):
        board = (ROOT / "main/boards/common/wifi_board.cc").read_text()
        manual = between(board, "void WifiBoard::EnterWifiConfigMode()", "bool WifiBoard::IsInWifiConfigMode()")
        before_switch = between(manual, "#ifdef CONFIG_USE_HOTSPOT_WIFI_PROVISIONING", "#else")
        self.assertIn("app.CloseAudioChannelAsync()", before_switch)
        self.assertNotIn("ResetProtocol", before_switch)
        application = (ROOT / "main/application.cc").read_text()
        activation = between(application, "void Application::InitializeProtocol()", "if (ota_->HasMqttConfig())")
        self.assertIn("RequestProtocolClose(true, false)", activation)

    def test_driver_rejection_returns_to_the_mode_manager(self):
        source = (COMPONENT / "wifi_configuration_ap.cc").read_text()
        start = between(source, "esp_err_t WifiConfigurationAp::Start()", "std::string WifiConfigurationAp::GetSsid()")
        hotspot = between(source, "esp_err_t WifiConfigurationAp::StartAccessPoint()", "esp_err_t WifiConfigurationAp::StartWebServer()")
        self.assertIn("ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP", hotspot)
        self.assertLess(hotspot.index("esp_wifi_set_config("), hotspot.index("dns_server_->Start("))
        self.assertLess(start.index("ESP_RETURN_ON_ERROR(StartAccessPoint()"), start.index("ESP_RETURN_ON_ERROR(StartWebServer()"))
        self.assertLess(start.index("esp_timer_create("), start.index("esp_event_handler_instance_register("))

    @unittest.skipUnless(shutil.which("c++"), "Host C++ compiler required")
    def test_rejected_portal_recovers_without_announcing_a_hotspot(self):
        board = (ROOT / "main/boards/common/wifi_board.cc").read_text()
        manager = (COMPONENT / "wifi_manager.cc").read_text()
        methods = between(manager, "bool WifiManager::StartConfigAp()", "void WifiManager::StopConfigAp()")
        methods += between(board, "void WifiBoard::OnWifiConnectTimeout(", "void WifiBoard::EnterWifiConfigMode()")
        harness = r"""
#include <atomic>
#include <cassert>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#define CONFIG_USE_HOTSPOT_WIFI_PROVISIONING 1
#define ESP_LOGW(...) (void)0
#define ESP_LOGE(...) (void)0
#define ESP_LOGI(...) (void)0
#define ESP_ERROR_CHECK_WITHOUT_ABORT(f) (void)(f)
using esp_err_t = int;
constexpr int ESP_OK = 0, pdPASS = 1, kDeviceStateWifiConfiguring = 1;
constexpr unsigned long long WIFI_RETRY_DELAY_US = 10000000;
static unsigned long long deadline;
static std::function<void()> worker;
static bool task_available = true;
static int esp_timer_start_once(int, unsigned long long delay) { deadline = delay; return 0; }
static void esp_timer_stop(int) { deadline = 0; }
static int xTaskCreate(void(*fn)(void*), const char*, int, void* arg, int, void*) {
    if (!task_available) return 0;
    assert(!worker);
    worker = [=] { fn(arg); };
    return pdPASS;
}
static void vTaskDelete(void*) {}
enum class WifiEvent { Disconnected, ConfigModeEnter };
struct Station { int stops = 0; void Stop() { ++stops; } };
struct Portal {
    int result = 9, starts = 0, stops = 0;
    bool resources = false;
    void SetSsidPrefix(const std::string&) {}
    void SetLanguage(const std::string&) {}
    void SetShowOtaConfig(bool) {}
    void SetShowSleepConfig(bool) {}
    void OnExitRequested(std::function<void()>) {}
    int Start() { assert(!resources); resources = true; ++starts; return result; }
    void Stop() { assert(resources); resources = false; ++stops; }
};
struct WifiManager {
    std::mutex mutex_;
    bool initialized_ = true, station_active_ = true, config_mode_active_ = false, connected = false;
    struct { std::string ssid_prefix, language; bool show_ota_config, show_sleep_config; } config_{};
    Station station;
    Station* station_ = &station;
    Portal portal;
    Portal* config_ap_ = &portal;
    std::vector<WifiEvent> events;
    static WifiManager& GetInstance() { static WifiManager w; return w; }
    bool StartConfigAp();
    void StopConfigAp() {}
    void NotifyEvent(WifiEvent event) { events.push_back(event); }
    bool IsInitialized() const { return initialized_; }
    bool IsConnected() const { return connected; }
    bool IsConfigMode() const { return config_mode_active_; }
    std::string GetApWebUrl() const { return "url"; }
    std::string GetApSsid() const { return "ssid"; }
};
namespace Lang {
    namespace Strings { const char* CONNECT_TO_HOTSPOT=""; const char* ACCESS_VIA_BROWSER=""; const char* WIFI_CONFIG_MODE=""; }
    namespace Sounds { const char* OGG_WIFICONFIG=""; }
}
struct Application {
    int alerts=0, states=0;
    static Application& GetInstance() { static Application a; return a; }
    void Schedule(std::function<void()> job) { job(); }
    void SetDeviceState(int) { ++states; }
    void Alert(const char*,const char*,const char*,const char*) { ++alerts; }
};
struct WifiBoard {
    std::atomic<bool> timeout_work_pending_{false}, retry_saved_wifi_{false};
    int connect_timer_=1, attempts=0;
    static void OnWifiConnectTimeout(void*);
    void StartWifiConfigMode();
    void ScheduleWifiRetry();
    void StartNetwork() { ++attempts; }
    void TryWifiConnect() { ++attempts; }
};
"""
        cases = r"""
static void run_worker() {
    assert(worker);
    auto work = std::move(worker);
    worker = {};
    work();
}
int main() {
    WifiBoard board;
    auto& wifi = WifiManager::GetInstance();
    auto& app = Application::GetInstance();
    WifiBoard::OnWifiConnectTimeout(&board);
    assert(wifi.portal.starts == 0); // The shared timer must never execute a driver command.
    WifiBoard::OnWifiConnectTimeout(&board);
    run_worker();
    assert(wifi.station.stops == 1 && wifi.portal.starts == 1 && wifi.portal.stops == 1);
    assert(!wifi.portal.resources && !wifi.IsConfigMode() && app.alerts == 0 && app.states == 0);
    assert(wifi.events.size() == 1 && wifi.events[0] == WifiEvent::Disconnected);
    assert(deadline == WIFI_RETRY_DELAY_US);
    WifiBoard::OnWifiConnectTimeout(&board);
    run_worker();
    assert(board.attempts == 1 && wifi.portal.starts == 1);
    // With saved Wi-Fi back, a late timeout must leave the connection alone.
    wifi.connected = true;
    WifiBoard::OnWifiConnectTimeout(&board);
    run_worker();
    assert(wifi.portal.starts == 1 && !wifi.IsConfigMode());
    wifi.connected = false;
    wifi.portal.result = ESP_OK;
    task_available = false;
    WifiBoard::OnWifiConnectTimeout(&board);
    assert(!worker && !board.timeout_work_pending_ && deadline == WIFI_RETRY_DELAY_US);
    task_available = true;
    WifiBoard::OnWifiConnectTimeout(&board);
    run_worker();
    assert(wifi.IsConfigMode() && wifi.portal.resources && app.alerts == 1 && app.states == 1);
    assert(wifi.events.size() == 2 && wifi.events.back() == WifiEvent::ConfigModeEnter);
    WifiBoard::OnWifiConnectTimeout(&board);
    run_worker();
    assert(wifi.portal.starts == 2 && app.alerts == 1);
}
"""
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "recovery.cc"
            test.write_text(harness + methods + cases)
            binary = test.with_suffix("")
            subprocess.run(["c++", "-std=c++17", str(test), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
