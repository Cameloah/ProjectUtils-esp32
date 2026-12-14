#include "FirmwareUpload.h"

#include <Update.h>

#include "Numbers.h"
#include "RamLog.h"

namespace pu {

String FirmwareUpload::start(AsyncWebServerRequest* request, bool allowed) {
    if (!allowed) {
        return "login required";
    }
    const AsyncWebParameter* type = request->getParam("type");
    const AsyncWebParameter* size = request->getParam("size");
    const AsyncWebParameter* md5 = request->getParam("md5");
    const bool filesystem = type != nullptr && type->value() == "filesystem";
    double bytes = 0.0;
    const bool sizeKnown = size != nullptr && parseNumber(size->value().c_str(), bytes) &&
                           bytes > 0.0 && isWholeNumber(bytes);
    if (sizeKnown && !filesystem && bytes > ESP.getFreeSketchSpace()) {
        return "the file is larger than the space for firmware on this device";
    }
    log_->info("Upload of %s started", filesystem ? "filesystem image" : "firmware");
    if (!Update.begin(sizeKnown ? static_cast<size_t>(bytes) : UPDATE_SIZE_UNKNOWN,
                      filesystem ? U_SPIFFS : U_FLASH)) {
        return Update.errorString();
    }
    if (md5 != nullptr && !Update.setMD5(md5->value().c_str())) {
        Update.abort();
        return "invalid MD5 checksum";
    }
    // A browser that goes away half-way must not leave the update open forever.
    request->onDisconnect([]() {
        if (Update.isRunning()) {
            Update.abort();
        }
    });
    return String();
}

void FirmwareUpload::receive(AsyncWebServerRequest* request, bool allowed, size_t index,
                             const uint8_t* data, size_t length, bool final) {
    if (index == 0) {
        started_ = true;
        error_ = start(request, allowed);
    }
    if (!error_.isEmpty()) {
        return; // the rest of a refused or failed upload is ignored
    }
    if (length > 0 && Update.write(const_cast<uint8_t*>(data), length) != length) {
        error_ = Update.errorString();
        Update.abort();
        return;
    }
    if (final && !Update.end(true)) {
        error_ = Update.errorString();
    }
}

FirmwareUpload::Result FirmwareUpload::finish(String& error) {
    if (!started_) {
        return Result::NothingReceived;
    }
    started_ = false;
    if (!error_.isEmpty()) {
        error = error_;
        log_->error("Upload failed: %s", error_.c_str());
        return Result::Failed;
    }
    log_->info("Upload installed, restarting");
    return Result::Installed;
}

} // namespace pu
