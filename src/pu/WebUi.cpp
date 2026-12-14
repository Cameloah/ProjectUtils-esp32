#include "WebUi.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <nvs_flash.h>

#include "Console.h"
#include "GithubUpdater.h"
#include "HttpHelpers.h"
#include "Numbers.h"
#include "RamLog.h"
#include "Settings.h"
#include "SettingsKeys.h"
#include "WifiManager.h"
#include "web_assets.gen.h"

// Setup, login, the project's pages and the routes. The JSON answers describing the device are
// in WebUiStatus.cpp, the settings and update forms in WebUiForms.cpp.

namespace pu {

namespace {
const char kRealm[] = "ProjectUtils"; // shown by the browser's login prompt
} // namespace

void WebUi::begin(const Config& config, Settings& settings, WifiManager& wifi,
                  GithubUpdater& updater, RamLog& log, Console& console, Clock& clock) {
    config_ = &config;
    settings_ = &settings;
    wifi_ = &wifi;
    updater_ = &updater;
    log_ = &log;
    console_ = &console;
    clock_ = &clock;
    sketchSize_ = ESP.getSketchSize(); // reads the firmware image, too slow for a request handler

    memory_.begin(settings);
    upload_.begin(log);
    registerAssets();
    registerDeviceRoutes();
    registerNetworkRoutes();
    registerUpdateRoutes();
    registerPageApi();
    registerMemoryApi();
    if (config_->enableConsole) {
        const auto hasCredentials = [this](AsyncWebServerRequest* request) {
            return this->hasCredentials(request);
        };
        const auto authorize = [this](AsyncWebServerRequest* request) {
            return this->authorize(request);
        };
        webConsole_.begin(server_, console, hasCredentials, authorize);
        serveAsset("/console", http::kHtml, kWebConsoleHtml, sizeof(kWebConsoleHtml) - 1, true);
        server_.on("/webserial", HTTP_GET, // address of the console in older versions
                   [](AsyncWebServerRequest* request) { request->redirect("/console"); });
    }
    server_.begin();
}

void WebUi::defineSettings(Settings& settings) {
    settings.define(keys::kAdminPassword, "");
    settings.markSecret(keys::kAdminPassword);
}

void WebUi::loop() {
    if (config_->enableConsole) {
        webConsole_.loop();
    }
    for (Page& target : pages_) {
        target.loop();
    }
    // Slow work requested by the request handlers, which must not block
    if (checkRequested_.exchange(false)) {
        updater_->check();
    }
    if (installRequested_.exchange(false)) {
        String tag;
        {
            std::lock_guard<std::mutex> lock(installMutex_);
            tag = installTag_;
        }
        if (updater_->install(tag)) {
            requestRestart(kRestartDelayMs); // lets the page fetch the "installed" state first
        }
    }
    if (restartRequested_.load() && static_cast<int32_t>(millis() - restartAtMs_.load()) >= 0) {
        if (factoryResetRequested_.load()) {
            factoryReset(); // does not return
        }
        ESP.restart();
    }
}

// ---------- login ----------

String WebUi::adminPassword() const {
    const String stored = settings_->getString(keys::kAdminPassword);
    return stored.isEmpty() ? config_->adminPassword : stored;
}

bool WebUi::hasCredentials(AsyncWebServerRequest* request) const {
    if (config_ == nullptr) {
        return true;
    }
    const String password = adminPassword();
    // Digest only: a basic login would carry the password readable over plain HTTP.
    return password.isEmpty() ||
           (request->authType() == AsyncAuthType::AUTH_DIGEST &&
            request->authenticate(config_->adminUser.c_str(), password.c_str(), kRealm));
}

bool WebUi::authorize(AsyncWebServerRequest* request) const {
    if (hasCredentials(request)) {
        return true;
    }
    request->requestAuthentication(AsyncAuthType::AUTH_DIGEST, kRealm);
    return false;
}

// ---------- restart and factory reset ----------

void WebUi::requestRestart(uint32_t delayMs) {
    restartAtMs_.store(millis() + delayMs);
    restartRequested_.store(true);
}

void WebUi::factoryReset() {
    log_->warn("Factory reset: erasing all stored values and restarting");
    console_->flush();
    delay(100);                                // let the log line reach the console
    const esp_err_t error = nvs_flash_erase(); // de-initialises NVS first; nothing is written after
    if (error != ESP_OK) {
        log_->error("Factory reset failed: %s", esp_err_to_name(error));
    }
    ESP.restart();
}

// ---------- project pages ----------

Page& WebUi::page(const char* path, const char* title) {
    for (Page& existing : pages_) {
        if (existing.path() == path) {
            return existing;
        }
    }
    pages_.emplace_back(path, title);
    menu_.push_back({path, title});
    serveAsset(path, http::kHtml, kWebPageHtml, sizeof(kWebPageHtml) - 1, true);
    return pages_.back();
}

void WebUi::addPage(const char* path, const char* title, const char* html) {
    menu_.push_back({path, title});
    serveAsset(path, http::kHtml, html, strlen(html), true);
}

void WebUi::addMenuLink(const char* title, const char* path) {
    menu_.push_back({path, title});
}

Page* WebUi::findPage(AsyncWebServerRequest* request, bool post) {
    const AsyncWebParameter* path = request->getParam("path", post);
    if (path != nullptr) {
        for (Page& candidate : pages_) {
            if (candidate.path() == path->value()) {
                return &candidate;
            }
        }
    }
    http::sendResult(request, 404, "no such page");
    return nullptr;
}

void WebUi::registerPageApi() {
    // The longer paths first: a route also matches everything below it.
    server_.on("/api/pu/page/values", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        Page* target = findPage(request, false);
        if (target != nullptr) {
            request->send(200, http::kJson, target->valuesJson());
        }
    });
    server_.on("/api/pu/page/widget", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        Page* target = findPage(request, true);
        if (target == nullptr) {
            return;
        }
        double index = -1.0;
        if (!parseNumber(http::postValue(request, "widget").c_str(), index) || index < 0.0 ||
            !isWholeNumber(index)) {
            http::sendResult(request, 400, "missing or invalid parameter 'widget'");
            return;
        }
        const AsyncWebParameter* valueParam = request->getParam("value", true);
        const String* value = valueParam != nullptr ? &valueParam->value() : nullptr;
        String message = "ok";
        const int code = target->handleAction(static_cast<size_t>(index),
                                              http::postValue(request, "action"), value, message);
        http::sendResult(request, code, message.c_str());
    });
    server_.on("/api/pu/page", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        Page* target = findPage(request, false);
        if (target != nullptr) {
            request->send(200, http::kJson, target->layoutJson());
        }
    });
}

// ---------- memory page ----------

void WebUi::registerMemoryApi() {
    // The longer paths first: a route also matches everything below it.
    server_.on("/api/pu/memory/set", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        String message;
        const int code =
            memory_.set(http::postValue(request, "area"), http::postValue(request, "key"),
                        http::rawPostValue(request, "value"), message);
        http::sendResult(request, code, message.c_str());
    });
    server_.on("/api/pu/memory/reset", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        String message;
        const int code = memory_.reset(http::postValue(request, "area"),
                                       http::postValue(request, "key"), message);
        http::sendResult(request, code, message.c_str());
    });
    server_.on("/api/pu/memory/add", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        String message;
        const int code = memory_.add(
            http::postValue(request, "area"), http::postValue(request, "key"),
            http::postValue(request, "type"), http::rawPostValue(request, "value"), message);
        http::sendResult(request, code, message.c_str());
    });
    server_.on("/api/pu/memory", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (request->url() != "/api/pu/memory") {
            request->send(404, "text/plain", "Not found"); // the route also matches paths below it
        } else if (authorize(request)) {
            JsonDocument doc;
            memory_.describe(doc);
            http::sendJson(request, 200, doc);
        }
    });
}

// ---------- routes ----------

void WebUi::serveAsset(const char* path, const char* contentType, const char* data, size_t length,
                       bool isProtected) {
    server_.on(path, HTTP_GET,
               [this, contentType, data, length, isProtected](AsyncWebServerRequest* request) {
                   if (!isProtected || authorize(request)) {
                       request->send(200, contentType, reinterpret_cast<const uint8_t*>(data),
                                     length);
                   }
               });
}

void WebUi::registerAssets() {
    // Style and script are public so that the login prompt belongs to the page itself.
    serveAsset("/pu/app.css", "text/css", kWebAppCss, sizeof(kWebAppCss) - 1, false);
    serveAsset("/pu/app.js", "text/javascript", kWebAppJs, sizeof(kWebAppJs) - 1, false);
    serveAsset("/settings", http::kHtml, kWebSettingsHtml, sizeof(kWebSettingsHtml) - 1, true);
    serveAsset("/update", http::kHtml, kWebUpdateHtml, sizeof(kWebUpdateHtml) - 1, true);
    serveAsset("/info", http::kHtml, kWebInfoHtml, sizeof(kWebInfoHtml) - 1, true);
    serveAsset("/memory", http::kHtml, kWebMemoryHtml, sizeof(kWebMemoryHtml) - 1, true);
}

void WebUi::registerDeviceRoutes() {
    server_.on("/api/pu/nav", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleNav(request);
        }
    });
    server_.on("/api/pu/status", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleStatus(request);
        }
    });
    server_.on("/api/pu/info", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleInfo(request);
        }
    });
    server_.on("/api/pu/log", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            AsyncResponseStream* response = request->beginResponseStream("text/plain");
            log_->printTo(*response);
            request->send(response);
        }
    });
    server_.on("/api/pu/restart", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            requestRestart(kRestartDelayMs);
            http::sendResult(request, 202, "restarting");
        }
    });
    server_.on("/api/pu/factory-reset", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        // The device name has to be typed to confirm, so a stray request cannot wipe the device.
        if (http::postValue(request, "confirm") != wifi_->deviceName()) {
            http::sendResult(request, 400, "type the device name to confirm");
            return;
        }
        JsonDocument doc;
        doc["ok"] = true;
        doc["message"] =
            "Erasing all stored values. The device restarts and opens its access point.";
        doc["accessPoint"] = wifi_->defaultName();
        http::sendJson(request, 202, doc);
        factoryResetRequested_.store(true);
        requestRestart(kRestartDelayMs);
    });

    server_.onNotFound([this](AsyncWebServerRequest* request) {
        if (arrivedViaAp(request)) {
            // On the setup access point every unknown URL leads to the settings page,
            // which makes phones and laptops show the captive portal. Requests arriving
            // over the home network (access point mode "Always") are not redirected there.
            request->redirect("http://" + WiFi.softAPIP().toString() + "/settings");
        } else if (request->url() == "/") {
            request->redirect("/info"); // the project defined no start page
        } else {
            request->send(404, "text/plain", "Not found");
        }
    });
}

void WebUi::registerNetworkRoutes() {
    server_.on("/api/pu/settings", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleSettingsPost(request);
        }
    });
    server_.on("/api/pu/network/confirm", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        if (wifi_->ipTrialRemainingMs() == 0) {
            http::sendResult(request, 409, "no new address settings to confirm");
            return;
        }
        wifi_->confirmIp();
        http::sendResult(request, 200, "The new address settings are kept.");
    });
    server_.on("/api/pu/network/revert", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        if (wifi_->ipTrialRemainingMs() == 0) {
            http::sendResult(request, 409, "no new address settings to revert");
            return;
        }
        wifi_->revertIp();
        http::sendResult(request, 202, "Going back to the previous address settings, restarting.");
    });
    server_.on("/api/pu/wifi/scan", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleScanGet(request);
        }
    });
    server_.on("/api/pu/wifi/scan", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!authorize(request)) {
            return;
        }
        if (!wifi_->startScan()) {
            http::sendResult(request, 503, "the search could not be started, try again");
        } else {
            http::sendResult(request, 202, "searching");
        }
    });
}

void WebUi::registerUpdateRoutes() {
    server_.on("/api/pu/autoupdates", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleAutoUpdatesPost(request);
        }
    });
    server_.on("/api/pu/update/check", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            checkRequested_.store(true);
            http::sendResult(request, 202, "checking");
        }
    });
    server_.on("/api/pu/update/install", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            handleInstallPost(request);
        }
    });
    server_.on(
        "/api/pu/update/upload", HTTP_POST,
        [this](AsyncWebServerRequest* request) { handleUploadDone(request); },
        [this](AsyncWebServerRequest* request, const String& /*filename*/, size_t index,
               uint8_t* data, size_t length, bool final) {
            // The login is checked with the first piece: a refused upload writes nothing
            const bool allowed = index != 0 || hasCredentials(request);
            upload_.receive(request, allowed, index, data, length, final);
        });
}

void WebUi::handleUploadDone(AsyncWebServerRequest* request) {
    if (!authorize(request)) {
        return;
    }
    String error;
    switch (upload_.finish(error)) {
    case FirmwareUpload::Result::NothingReceived:
        http::sendResult(request, 400, "no file received");
        break;
    case FirmwareUpload::Result::Failed:
        http::sendResult(request, 400, error.c_str());
        break;
    case FirmwareUpload::Result::Installed:
        requestRestart(kRestartDelayMs);
        http::sendResult(request, 200, "Installed. The device restarts now.");
        break;
    }
}

} // namespace pu
