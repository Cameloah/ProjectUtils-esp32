#include "WebUi.h"

// The JSON answers that describe the device: menu, status, device info, network search.

#include <WiFi.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "Clock.h"
#include "GithubUpdater.h"
#include "HttpHelpers.h"
#include "Settings.h"
#include "SettingsKeys.h"
#include "WifiManager.h"

namespace pu {

namespace {
const char* apModeName(ApMode mode) {
    switch (mode) {
    case ApMode::Never:
        return "never";
    case ApMode::Always:
        return "always";
    default:
        return "failure";
    }
}

void addIpFields(JsonObject target, const String& address, const String& gateway,
                 const String& subnet, const String& dns1, const String& dns2) {
    target["ip"] = address;
    target["gateway"] = gateway;
    target["subnet"] = subnet;
    target["dns1"] = dns1;
    target["dns2"] = dns2;
}

void addApFields(JsonObject target, const ApSettings& ap) {
    target["mode"] = apModeName(ap.mode);
    target["timeout"] = ap.timeoutMs / 1000U;
    target["grace"] = ap.graceMs / 1000U;
    target["passwordSet"] = !ap.password.isEmpty(); // never the password itself
}

const char* resetReasonText() {
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return "power on";
    case ESP_RST_SW:
        return "restart requested by software";
    case ESP_RST_PANIC:
        return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "watchdog (firmware hung)";
    case ESP_RST_DEEPSLEEP:
        return "wake from deep sleep";
    case ESP_RST_BROWNOUT:
        return "supply voltage dropped";
    case ESP_RST_EXT:
        return "reset pin";
    default:
        return "unknown";
    }
}
} // namespace

void WebUi::handleNav(AsyncWebServerRequest* request) const {
    JsonDocument doc;
    doc["deviceName"] = wifi_->deviceName();
    JsonArray project = doc["project"].to<JsonArray>();
    for (const MenuEntry& entry : menu_) {
        JsonObject item = project.add<JsonObject>();
        item["path"] = entry.path;
        item["title"] = entry.title;
    }
    JsonArray device = doc["device"].to<JsonArray>();
    const auto add = [&device](const char* path, const char* title) {
        JsonObject item = device.add<JsonObject>();
        item["path"] = path;
        item["title"] = title;
    };
    add("/settings", "Settings");
    add("/update", "Update");
    if (config_->enableConsole) {
        add("/console", "Console");
    }
    add("/memory", "Memory");
    add("/info", "Device info");
    http::sendJson(request, 200, doc);
}

void WebUi::handleInfo(AsyncWebServerRequest* request) const {
    char version[24];
    config_->firmwareVersion.format(version, sizeof(version));

    JsonDocument doc;
    doc["deviceName"] = wifi_->deviceName();
    doc["hostname"] = wifi_->hostname();
    doc["defaultName"] = wifi_->defaultName();
    doc["firmware"] = version;
    doc["connected"] = wifi_->isConnected();
    doc["mode"] = WifiManager::modeName();
    doc["ssid"] = WiFi.SSID();
    doc["rssi"] = WiFi.RSSI();
    doc["ip"] = WiFi.localIP().toString();
    doc["mac"] = WiFi.macAddress();
    doc["time"] = clock_->now();
    doc["uptimeSeconds"] = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    doc["resetReason"] = resetReasonText();
    doc["heapFree"] = ESP.getFreeHeap();
    doc["heapMinFree"] = ESP.getMinFreeHeap();
    doc["heapSize"] = ESP.getHeapSize();
    doc["sketchSize"] = sketchSize_;
    doc["sketchFree"] = ESP.getFreeSketchSpace() - sketchSize_;
    doc["chip"] = ESP.getChipModel();
    doc["chipRevision"] = ESP.getChipRevision();
    doc["cores"] = ESP.getChipCores();
    doc["cpuMHz"] = ESP.getCpuFreqMHz();
#if !CONFIG_IDF_TARGET_ESP32
    // The original ESP32 has no usable sensor (most chips report a fixed value), so it is left out.
    doc["temperatureC"] = temperatureRead();
#endif
    doc["flashSize"] = ESP.getFlashChipSize();
    doc["sdk"] = ESP.getSdkVersion();
    http::sendJson(request, 200, doc);
}

void WebUi::handleScanGet(AsyncWebServerRequest* request) const {
    const int16_t count = wifi_->scanStatus();
    JsonDocument doc;
    doc["scanning"] = count == WIFI_SCAN_RUNNING;
    JsonArray networks = doc["networks"].to<JsonArray>();
    for (int16_t index = 0; index < count; ++index) {
        const String ssid = WiFi.SSID(index);
        bool known = ssid.isEmpty(); // hidden networks cannot be picked from a list
        for (JsonObject network : networks) {
            known = known || network["ssid"] == ssid; // results are sorted, strongest first
        }
        if (!known) {
            JsonObject network = networks.add<JsonObject>();
            network["ssid"] = ssid;
            network["rssi"] = WiFi.RSSI(index);
            network["secure"] = WiFi.encryptionType(index) != WIFI_AUTH_OPEN;
        }
    }
    http::sendJson(request, 200, doc);
}

void WebUi::handleStatus(AsyncWebServerRequest* request) const {
    char version[24];
    config_->firmwareVersion.format(version, sizeof(version));
    const UpdateStatus update = updater_->status();

    JsonDocument doc;
    doc["deviceName"] = wifi_->deviceName();
    doc["hostname"] = wifi_->hostname();
    doc["firmware"] = version;
    doc["autoUpdates"] = settings_->getBool(keys::kAutoUpdates);

    JsonObject wifi = doc["wifi"].to<JsonObject>();
    wifi["connected"] = wifi_->isConnected();
    wifi["portal"] = wifi_->portalActive();
    wifi["mode"] = WifiManager::modeName();
    wifi["ip"] = WiFi.localIP().toString();
    wifi["ssid"] = settings_->getString(keys::kSsid);
    wifi["passwordSet"] =
        !settings_->getString(keys::kPassword).isEmpty(); // never the password itself
    wifi["viaAp"] = arrivedViaAp(request);

    const IpConfig ip = wifi_->ipConfig();
    JsonObject address = doc["address"].to<JsonObject>();
    address["static"] = ip.isStatic;
    addIpFields(address["saved"].to<JsonObject>(), ip.address, ip.gateway, ip.subnet, ip.dns1,
                ip.dns2);
    addIpFields(address["current"].to<JsonObject>(), WiFi.localIP().toString(),
                WiFi.gatewayIP().toString(), WiFi.subnetMask().toString(), WiFi.dnsIP(0).toString(),
                WiFi.dnsIP(1).toString());
    address["trialSeconds"] = (wifi_->ipTrialRemainingMs() + 999U) / 1000U;
    address["reverted"] = wifi_->ipReverted();

    JsonObject ap = doc["ap"].to<JsonObject>();
    ap["locked"] = config_->apLocked;
    ap["open"] = wifi_->portalActive();
    addApFields(ap["active"].to<JsonObject>(), wifi_->apSettings());
    addApFields(ap["defaults"].to<JsonObject>(), WifiManager::apDefaults(*config_));
    // what this device changed: -1 = firmware default
    JsonObject own = ap["own"].to<JsonObject>();
    const int32_t ownMode = settings_->getInt(keys::kApMode, -1);
    own["mode"] = ownMode < 0 ? "default" : apModeName(static_cast<ApMode>(ownMode));
    own["timeout"] = settings_->getInt(keys::kApTimeout, -1);
    own["grace"] = settings_->getInt(keys::kApGrace, -1);
    own["password"] = !settings_->getBool(keys::kApPassOwn)           ? "default"
                      : settings_->getString(keys::kApPass).isEmpty() ? "open"
                                                                      : "custom";

    JsonObject admin = doc["admin"].to<JsonObject>();
    admin["user"] = config_->adminUser;
    admin["set"] = !settings_->getString(kAdminPasswordKey).isEmpty(); // never the password
    admin["firmware"] = !config_->adminPassword.isEmpty();

    JsonObject updateJson = doc["update"].to<JsonObject>();
    updateJson["configured"] = updater_->configured();
    updateJson["state"] = GithubUpdater::stateName(update.state);
    updateJson["latest"] = update.latestTag;
    updateJson["message"] = update.message;

    http::sendJson(request, 200, doc);
}

} // namespace pu
