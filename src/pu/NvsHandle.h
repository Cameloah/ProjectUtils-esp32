#pragma once

#include <nvs.h>

namespace pu {

/// An open NVS namespace, closed again when it goes out of scope.
///
///   NvsHandle nvs("area", NVS_READWRITE);
///   esp_err_t error = nvs.error();
///   if (error == ESP_OK) { error = nvs_set_i32(nvs.get(), "key", 1); }
///   if (error == ESP_OK) { error = nvs.commit(); }
class NvsHandle {
  public:
    NvsHandle(const char* nvsNamespace, nvs_open_mode_t mode)
        : error_(nvs_open(nvsNamespace, mode, &handle_)) {}
    ~NvsHandle() {
        if (error_ == ESP_OK) {
            nvs_close(handle_);
        }
    }
    NvsHandle(const NvsHandle&) = delete;
    NvsHandle& operator=(const NvsHandle&) = delete;

    /// ESP_OK if the namespace is open; otherwise why not (then get() must not be used).
    esp_err_t error() const { return error_; }
    nvs_handle_t get() const { return handle_; }
    esp_err_t commit() const { return nvs_commit(handle_); }

  private:
    nvs_handle_t handle_ = 0;
    esp_err_t error_;
};

} // namespace pu
