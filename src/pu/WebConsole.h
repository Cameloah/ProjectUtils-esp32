#pragma once

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <functional>
#include <mutex>

#include "LineQueue.h"

namespace pu {

class Console;

/// The console page's live connection: what the program prints goes to every open console page,
/// and commands typed there reach the program as input of the Console.
///
/// Output is queued from any task and sent by loop(), so the socket is only written from one
/// task. A page that opens gets the most recent output first (the scrollback).
class WebConsole {
  public:
    /// Checks a request: true if it may proceed.
    using Check = std::function<bool(AsyncWebServerRequest*)>;

    /// Registers the websocket and its token route. `hasCredentials` checks a login without
    /// answering; `authorize` sends the login prompt when it fails.
    void begin(AsyncWebServer& server, Console& console, const Check& hasCredentials,
               const Check& authorize);

    /// Sends the queued output. Call regularly from loop().
    void loop();

  private:
    void onEvent(AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data,
                 size_t length);
    /// Moves complete lines from the queue into one message and the scrollback. Empty if none.
    String takeFrame();

    static const size_t kQueueSize = 4096;

    AsyncWebSocket socket_{"/api/pu/console/ws"};
    Console* console_ = nullptr;
    String token_;
    std::mutex mutex_; // guards out_ and scrollback_
    LineQueue<kQueueSize> out_;
    String scrollback_;
    uint32_t lastCleanupMs_ = 0;
};

} // namespace pu
