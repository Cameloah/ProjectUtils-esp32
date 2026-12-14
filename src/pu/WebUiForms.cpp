#include "WebUi.h"

// The forms of the settings and update pages: checked as a whole, then stored.

#include <WiFi.h>

#include "GithubUpdater.h"
#include "HttpHelpers.h"
#include "Ipv4.h"
#include "Numbers.h"
#include "RamLog.h"
#include "Settings.h"
#include "SettingsKeys.h"
#include "WifiManager.h"

namespace pu {

namespace {
const size_t kMinAdminPassword = 8;
const uint32_t kMaxApSeconds = 7U * 24U * 3600U; // a week
const size_t kMinApPassword = 8;                 // limits of WPA2
const size_t kMaxApPassword = 63;

/// An optional address field: empty, or an IPv4 address.
bool isIpOrEmpty(const String& text) {
    uint32_t ip = 0;
    return text.isEmpty() || ipv4::parse(text.c_str(), ip);
}

/// The access point mode chosen on the settings page; "default" = the firmware's (-1).
bool parseApMode(const String& text, int32_t& out) {
    const struct {
        const char* name;
        int32_t value;
    } modes[] = {{"default", -1},
                 {"never", static_cast<int32_t>(ApMode::Never)},
                 {"failure", static_cast<int32_t>(ApMode::OnFailure)},
                 {"always", static_cast<int32_t>(ApMode::Always)}};
    for (const auto& mode : modes) {
        if (text == mode.name) {
            out = mode.value;
            return true;
        }
    }
    return false;
}

/// "" = firmware default (-1), otherwise whole seconds within [minimum, kMaxApSeconds].
bool parseApSeconds(const String& text, uint32_t minimum, int32_t& out) {
    if (text.isEmpty()) {
        out = -1;
        return true;
    }
    double seconds = 0.0;
    if (!parseNumber(text.c_str(), seconds) || !isWholeNumber(seconds) || seconds < minimum ||
        seconds > kMaxApSeconds) {
        return false;
    }
    out = static_cast<int32_t>(seconds);
    return true;
}
} // namespace

bool WebUi::arrivedViaAp(AsyncWebServerRequest* request) const {
    return wifi_->portalActive() && request->client() != nullptr &&
           request->client()->localIP() == WiFi.softAPIP();
}

bool WebUi::readIpConfig(AsyncWebServerRequest* request, IpConfig& out, String& error) const {
    out = wifi_->ipConfig();
    if (!request->hasParam("staticIP", true)) {
        return true; // address settings not part of this form
    }
    out.isStatic = http::postValue(request, "staticIP") == "true";
    if (!out.isStatic) {
        return true; // the static values stay stored for the next time
    }
    const String address = http::postValue(request, "ip");
    const String subnet = http::postValue(request, "subnet");
    const String gateway = http::postValue(request, "gateway");
    const String dns1 = http::postValue(request, "dns1");
    const String dns2 = http::postValue(request, "dns2");
    uint32_t addressBits = 0;
    uint32_t subnetBits = 0;
    uint32_t gatewayBits = 0;
    if (!ipv4::parse(address.c_str(), addressBits) || !ipv4::parse(subnet.c_str(), subnetBits) ||
        !ipv4::parse(gateway.c_str(), gatewayBits)) {
        error = "IP address, subnet mask and gateway must be IPv4 addresses like 192.168.1.20";
        return false;
    }
    const ipv4::StaticIpError problem = ipv4::checkStatic(addressBits, subnetBits, gatewayBits);
    if (problem != ipv4::StaticIpError::None) {
        error = ipv4::describe(problem);
        return false;
    }
    if (!isIpOrEmpty(dns1) || !isIpOrEmpty(dns2)) {
        error = "the DNS servers must be IPv4 addresses or empty";
        return false;
    }
    out.address = address;
    out.subnet = subnet;
    out.gateway = gateway;
    out.dns1 = dns1;
    out.dns2 = dns2;
    return true;
}

bool WebUi::saveApSettings(AsyncWebServerRequest* request, String& error) {
    if (!request->hasParam("apMode", true)) {
        return true; // access point settings not part of this form
    }
    int32_t mode = -1;
    int32_t timeout = -1;
    int32_t grace = -1;
    if (!parseApMode(http::postValue(request, "apMode"), mode)) {
        error = "unknown access point mode";
        return false;
    }
    if (!parseApSeconds(http::postValue(request, "apTimeout"), 0, timeout) ||
        !parseApSeconds(http::postValue(request, "apGrace"), 1, grace)) {
        error = "access point times must be whole seconds, at most a week";
        return false;
    }
    const String passMode = http::postValue(request, "apPassMode");
    const AsyncWebParameter* passParam = request->getParam("apPass", true);
    const String password = passParam != nullptr ? passParam->value() : String();
    const bool keepOwn = passMode == "custom" && password.isEmpty() &&
                         settings_->getBool(keys::kApPassOwn) &&
                         !settings_->getString(keys::kApPass).isEmpty();
    if (passMode == "custom" && !keepOwn &&
        (password.length() < kMinApPassword || password.length() > kMaxApPassword)) {
        error = "the access point password needs 8 to 63 characters";
        return false;
    }
    if (passMode != "default" && passMode != "open" && passMode != "custom") {
        error = "unknown access point password choice";
        return false;
    }

    settings_->set(keys::kApMode, static_cast<int>(mode));
    settings_->set(keys::kApTimeout, static_cast<int>(timeout));
    settings_->set(keys::kApGrace, static_cast<int>(grace));
    settings_->set(keys::kApPassOwn, passMode != "default");
    if (passMode == "open") {
        settings_->set(keys::kApPass, "");
    } else if (passMode == "custom" && !keepOwn) {
        settings_->set(keys::kApPass, password);
    }
    return true;
}

bool WebUi::saveAdminPassword(AsyncWebServerRequest* request, bool write, String& error) {
    if (!request->hasParam("adminProtect", true)) {
        return true; // not part of this form
    }
    const bool protect = http::postValue(request, "adminProtect") == "true";
    const AsyncWebParameter* param = request->getParam("adminPass", true);
    const String password = param != nullptr ? param->value() : String();
    if (!protect) {
        if (write) {
            settings_->set(kAdminPasswordKey, "");
        }
        return true;
    }
    if (password.isEmpty()) {
        if (settings_->getString(kAdminPasswordKey).isEmpty()) {
            error = "enter an admin password";
            return false;
        }
        return true; // keep the one that is set
    }
    if (password.length() < kMinAdminPassword) {
        error = "the admin password needs at least 8 characters";
        return false;
    }
    if (write) {
        settings_->set(kAdminPasswordKey, password);
    }
    return true;
}

void WebUi::handleSettingsPost(AsyncWebServerRequest* request) {
    IpConfig ip;
    String error;
    if (!readIpConfig(request, ip, error) || !saveAdminPassword(request, false, error)) {
        http::sendResult(request, 400, error.c_str());
        return;
    }
    // Validated as a whole before anything is stored, so a rejected form changes nothing.
    if (request->hasParam("apMode", true) && config_->apLocked) {
        http::sendResult(request, 403, "the access point settings are fixed in the firmware");
        return;
    }
    if (!saveApSettings(request, error)) {
        http::sendResult(request, 400, error.c_str());
        return;
    }

    if (request->hasParam("deviceName", true)) {
        settings_->set(keys::kDeviceName, http::postValue(request, "deviceName"));
    }
    if (request->hasParam("ssid", true)) {
        settings_->set(keys::kSsid, http::postValue(request, "ssid"));
    }
    // Sent only when changed on the page; empty = a network without password.
    const AsyncWebParameter* password = request->getParam("pass", true);
    if (password != nullptr) {
        settings_->set(keys::kPassword, password->value());
    }
    saveAdminPassword(request, true, error);

    // A new static address is tried out first, unless it comes from the access point, from
    // where nobody could check that the device is reachable at its new address.
    const bool changed = ip != wifi_->ipConfig();
    const bool trial = changed && ip.isStatic && !arrivedViaAp(request);
    if (changed) {
        wifi_->saveIpConfig(ip, trial);
    }

    log_->info("Settings changed via web interface, restarting");
    requestRestart(kRestartDelayMs);
    JsonDocument doc;
    doc["ok"] = true;
    doc["trial"] = trial;
    doc["address"] = ip.isStatic ? ip.address : String(); // where the device will answer
    doc["trialSeconds"] = WifiManager::kIpTrialMs / 1000U;
    doc["message"] = trial ? "Saved. The device restarts with the new address; confirm it there."
                           : "Saved. The device restarts and connects to the configured WiFi.";
    http::sendJson(request, 200, doc);
}

void WebUi::handleAutoUpdatesPost(AsyncWebServerRequest* request) {
    if (!request->hasParam("enabled", true)) {
        http::sendResult(request, 400, "missing parameter 'enabled'");
        return;
    }
    const bool enabled = http::postValue(request, "enabled") == "true";
    if (settings_->set(keys::kAutoUpdates, enabled) != ESP_OK) {
        http::sendResult(request, 500, "could not save setting");
        return;
    }
    http::sendResult(request, 200, enabled ? "automatic updates on" : "automatic updates off");
}

void WebUi::handleInstallPost(AsyncWebServerRequest* request) {
    {
        std::lock_guard<std::mutex> lock(installMutex_);
        installTag_ = http::postValue(request, "version"); // empty = latest found by the last check
    }
    installRequested_.store(true);
    http::sendResult(request, 202, "installing");
}

} // namespace pu
