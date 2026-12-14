#pragma once

#include <Arduino.h>
#include <ESPAsyncWebServer.h>

namespace pu {

class RamLog;

/// A firmware or filesystem image uploaded on the update page, written to flash piece by piece
/// as it arrives. One upload at a time.
class FirmwareUpload {
  public:
    enum class Result : uint8_t { NothingReceived, Failed, Installed };

    void begin(RamLog& log) { log_ = &log; }

    /// One piece of the uploaded file, in order. `allowed`: the request has valid credentials
    /// (checked with the first piece; without them nothing is written).
    void receive(AsyncWebServerRequest* request, bool allowed, size_t index, const uint8_t* data,
                 size_t length, bool final);

    /// After the last piece: whether the image was installed; if not, why in `error`.
    Result finish(String& error);

  private:
    /// Checks the request and opens the update. Returns an error text, empty if it started.
    String start(AsyncWebServerRequest* request, bool allowed);

    RamLog* log_ = nullptr;
    bool started_ = false;
    String error_;
};

} // namespace pu
