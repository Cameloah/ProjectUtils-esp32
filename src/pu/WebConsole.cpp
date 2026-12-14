#include "WebConsole.h"

#include <ArduinoJson.h>
#include <esp_system.h>

#include "Console.h"
#include "HttpHelpers.h"

namespace pu {

namespace {
const size_t kLineSize = 256;        // longer lines reach the console page in pieces
const size_t kFrameSize = 1024;      // lines sent to the browser in one message
const size_t kScrollbackSize = 2048; // recent output shown when a console page opens
const uint32_t kCleanupMs = 2000;    // how often closed connections are cleared away

String randomToken() {
    char text[17];
    snprintf(text, sizeof(text), "%08x%08x", static_cast<unsigned>(esp_random()),
             static_cast<unsigned>(esp_random()));
    return String(text);
}
} // namespace

void WebConsole::begin(AsyncWebServer& server, Console& console, const Check& hasCredentials,
                       const Check& authorize) {
    console_ = &console;
    token_ = randomToken();
    // Browsers do not reliably send the login along when opening a websocket, so the console
    // page fetches a token through the protected API and presents that instead.
    socket_.handleHandshake([this, hasCredentials](AsyncWebServerRequest* request) {
        const AsyncWebParameter* token = request->getParam("token");
        return hasCredentials(request) || (token != nullptr && token->value() == token_);
    });
    socket_.onEvent([this](AsyncWebSocket* /*socket*/, AsyncWebSocketClient* client,
                           AwsEventType type, void* arg, uint8_t* data,
                           size_t length) { onEvent(client, type, arg, data, length); });
    server.addHandler(&socket_);
    server.on("/api/pu/console/token", HTTP_GET, [this, authorize](AsyncWebServerRequest* request) {
        if (authorize(request)) {
            JsonDocument doc;
            doc["token"] = token_;
            http::sendJson(request, 200, doc);
        }
    });

    console.setMirror([this](const uint8_t* data, size_t length) {
        std::lock_guard<std::mutex> lock(mutex_);
        out_.push(data, length);
    });
}

void WebConsole::onEvent(AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data,
                         size_t length) {
    if (type == WS_EVT_CONNECT) {
        String scrollback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            scrollback = scrollback_;
        }
        if (!scrollback.isEmpty()) {
            client->text(scrollback);
        }
        return;
    }
    if (type != WS_EVT_DATA) {
        return;
    }
    const AwsFrameInfo* info = static_cast<const AwsFrameInfo*>(arg);
    const bool wholeMessage = info->final != 0 && info->index == 0 && info->len == length;
    if (!wholeMessage || info->opcode != WS_TEXT) {
        return; // commands are short; fragmented or binary messages are not expected
    }
    // One command per message, handed on as one line however it ended
    static const uint8_t kNewline = '\n';
    while (length > 0 &&
           (data[length - 1] == '\0' || data[length - 1] == '\n' || data[length - 1] == '\r')) {
        --length;
    }
    console_->injectInput(data, length);
    console_->injectInput(&kNewline, 1);
}

String WebConsole::takeFrame() {
    std::lock_guard<std::mutex> lock(mutex_);
    String frame;
    char line[kLineSize];
    while (frame.length() < kFrameSize) {
        const int length = out_.pop(line, sizeof(line));
        if (length < 0) {
            break;
        }
        if (!frame.isEmpty()) {
            frame += '\n';
        }
        frame += length > 0 ? line : " "; // keep blank lines visible
    }
    if (frame.isEmpty()) {
        return frame;
    }
    if (!scrollback_.isEmpty()) {
        scrollback_ += '\n';
    }
    scrollback_ += frame;
    if (scrollback_.length() > kScrollbackSize) { // drop the oldest whole lines
        const int excess = static_cast<int>(scrollback_.length() - kScrollbackSize);
        const int lineEnd = scrollback_.indexOf('\n', excess);
        scrollback_.remove(0, lineEnd >= 0 ? lineEnd + 1 : excess);
    }
    return frame;
}

void WebConsole::loop() {
    const uint32_t now = millis();
    if (now - lastCleanupMs_ >= kCleanupMs) {
        lastCleanupMs_ = now;
        socket_.cleanupClients();
    }
    const bool hasClients = socket_.count() > 0;
    if (hasClients && !socket_.availableForWriteAll()) {
        return; // a browser is slow; keep the lines queued instead of losing them
    }
    const String frame = takeFrame();
    if (hasClients && !frame.isEmpty()) {
        socket_.textAll(frame);
    }
}

} // namespace pu
