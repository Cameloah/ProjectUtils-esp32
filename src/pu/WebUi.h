#pragma once

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

#include "Config.h"
#include "FirmwareUpload.h"
#include "Memory.h"
#include "Page.h"
#include "SettingsKeys.h"
#include "WebConsole.h"

namespace pu {

class Clock;
class Console;
class GithubUpdater;
class RamLog;
class Settings;
class WifiManager;
struct IpConfig;

/// Web server with the built-in pages (settings, update, console, device info), their JSON
/// API, and the project's own pages. All pages share one menu and one stylesheet.
///
/// Request handlers run on the network task and therefore never block: anything slow (update
/// check, flashing, restart) is only requested there and carried out by loop().
class WebUi {
  public:
    /// Settings key of the admin password set on the settings page (secret).
    static constexpr const char* kAdminPasswordKey = keys::kAdminPassword;
    /// Registers the admin password key in the library settings. Before settings.loadAll().
    static void defineSettings(Settings& settings);

    void begin(const Config& config, Settings& settings, WifiManager& wifi, GithubUpdater& updater,
               RamLog& log, Console& console, Clock& clock);

    /// Must be called regularly from loop().
    void loop();

    // --- the project's own pages; call from setup() ---

    /// The project's start page at "/", declared in C++. Without one, "/" shows the device info.
    Page& home(const char* title) { return page("/", title); }
    /// A further page declared in C++, listed in the menu under `title`.
    Page& page(const char* path, const char* title);
    /// A page written by hand. `html` must stay valid forever (a string literal). Include
    /// /pu/app.css and /pu/app.js in it to get the shared style and the menu.
    void addPage(const char* path, const char* title, const char* html);
    /// A menu entry for a route the project serves itself through server().
    void addMenuLink(const char* title, const char* path);

    /// The underlying server, for registering the project's own routes.
    AsyncWebServer& server() { return server_; }

    /// Restarts the device from loop() after the given delay. Safe from any task.
    void requestRestart(uint32_t delayMs);

    /// Erases everything stored in flash (NVS: WiFi, admin password, all settings, also other
    /// libraries' values) and restarts. The firmware and a file system partition stay. Call from
    /// loop(), not from a request handler.
    void factoryReset();

    /// Returns true if the request may proceed; otherwise an authentication challenge was sent.
    /// Use this to protect your own routes with the admin password.
    bool authorize(AsyncWebServerRequest* request) const;

  private:
    struct MenuEntry {
        String path;
        String title;
    };

    static const uint32_t kRestartDelayMs = 1500; // enough for the HTTP reply to reach the browser

    // Routes (WebUi.cpp)
    void serveAsset(const char* path, const char* contentType, const char* data, size_t length,
                    bool isProtected);
    void registerAssets();
    void registerDeviceRoutes();
    void registerNetworkRoutes();
    void registerUpdateRoutes();
    void registerPageApi();
    void registerMemoryApi();
    Page* findPage(AsyncWebServerRequest* request, bool post);
    bool hasCredentials(AsyncWebServerRequest* request) const;
    String adminPassword() const;
    void handleUploadDone(AsyncWebServerRequest* request);

    // Answers describing the device (WebUiStatus.cpp)
    void handleNav(AsyncWebServerRequest* request) const;
    void handleStatus(AsyncWebServerRequest* request) const;
    void handleInfo(AsyncWebServerRequest* request) const;
    void handleScanGet(AsyncWebServerRequest* request) const;

    // Forms of the settings and update pages (WebUiForms.cpp)
    void handleSettingsPost(AsyncWebServerRequest* request);
    bool arrivedViaAp(AsyncWebServerRequest* request) const;
    bool readIpConfig(AsyncWebServerRequest* request, IpConfig& out, String& error) const;
    bool saveApSettings(AsyncWebServerRequest* request, String& error);
    bool saveAdminPassword(AsyncWebServerRequest* request, bool write, String& error);
    void handleAutoUpdatesPost(AsyncWebServerRequest* request);
    void handleInstallPost(AsyncWebServerRequest* request);

    AsyncWebServer server_{80};
    const Config* config_ = nullptr;
    Settings* settings_ = nullptr;
    WifiManager* wifi_ = nullptr;
    GithubUpdater* updater_ = nullptr;
    RamLog* log_ = nullptr;
    Console* console_ = nullptr;
    Clock* clock_ = nullptr;

    Memory memory_;
    FirmwareUpload upload_;
    WebConsole webConsole_;
    std::deque<Page> pages_; // deque: references handed out by page() stay valid
    std::vector<MenuEntry> menu_;
    uint32_t sketchSize_ = 0;

    // Requested by request handlers, carried out by loop()
    std::atomic<bool> checkRequested_{false};
    std::atomic<bool> installRequested_{false};
    std::atomic<bool> restartRequested_{false};
    std::atomic<bool> factoryResetRequested_{false};
    std::atomic<uint32_t> restartAtMs_{0};
    std::mutex installMutex_;
    String installTag_;
};

} // namespace pu
