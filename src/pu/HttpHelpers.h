#pragma once

#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>

namespace pu {

/// Small helpers for the request handlers of the web interface.
namespace http {

constexpr const char* kJson = "application/json";
constexpr const char* kHtml = "text/html";

inline void sendJson(AsyncWebServerRequest* request, int code, const JsonDocument& doc) {
    String body;
    serializeJson(doc, body);
    request->send(code, kJson, body);
}

/// {"ok": true/false, "message": ...}: the answer to every action. ok is false from 400 on.
inline void sendResult(AsyncWebServerRequest* request, int code, const char* message) {
    JsonDocument doc;
    doc["ok"] = code < 400;
    doc["message"] = message;
    sendJson(request, code, doc);
}

/// A form field of a POST request with surrounding spaces removed; empty if it is missing.
inline String postValue(AsyncWebServerRequest* request, const char* name) {
    const AsyncWebParameter* param = request->getParam(name, true);
    if (param == nullptr) {
        return String();
    }
    String value = param->value();
    value.trim();
    return value;
}

/// Like postValue(), but as typed: for passwords and stored text, where spaces count.
inline String rawPostValue(AsyncWebServerRequest* request, const char* name) {
    const AsyncWebParameter* param = request->getParam(name, true);
    return param != nullptr ? param->value() : String();
}

} // namespace http

} // namespace pu
