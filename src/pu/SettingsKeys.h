#pragma once

namespace pu {

/// Keys of the library's own settings (NVS namespace "project_utils"), in one place. They are
/// stored on every device: renaming one loses the value stored under the old name.
namespace keys {
// WiFi connection
constexpr const char* kSsid = "ssid";
constexpr const char* kPassword = "password"; // secret
constexpr const char* kDeviceName = "deviceName";
// Address configuration
constexpr const char* kIpMode = "ipMode"; // 0 = DHCP, 1 = static, -1 = stored before the switch
constexpr const char* kAddress = "localIP";
constexpr const char* kGateway = "gateway";
constexpr const char* kSubnet = "subnet";
constexpr const char* kDns1 = "primaryDNS";
constexpr const char* kDns2 = "secondaryDNS";
constexpr const char* kIpPending = "ipPending";   // a new static address is being tried out
constexpr const char* kIpBackup = "ipBackup";     // the configuration to go back to
constexpr const char* kIpReverted = "ipReverted"; // the last try-out was not confirmed
// Setup access point, per device: -1 / apPassOwn = false means the firmware default
constexpr const char* kApMode = "apMode";
constexpr const char* kApTimeout = "apTimeout"; // seconds
constexpr const char* kApGrace = "apGrace";     // seconds
constexpr const char* kApPassOwn = "apPassOwn";
constexpr const char* kApPass = "apPass"; // secret
// Web interface
constexpr const char* kAdminPassword = "adminPass"; // secret
constexpr const char* kAutoUpdates = "autoUpdates";
constexpr const char* kMemoryAreas =
    "memAreas"; // areas created on the memory page, comma-separated
} // namespace keys

} // namespace pu
