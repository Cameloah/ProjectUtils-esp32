#pragma once

#include <stdint.h>

namespace pu {

enum class UpdateState : uint8_t {
    Idle,       ///< Nothing checked yet.
    Checking,   ///< Looking up the latest release.
    UpToDate,   ///< Running the latest release (or newer).
    Available,  ///< A newer release exists.
    Installing, ///< Download and flashing in progress.
    Installed,  ///< New firmware flashed; a restart activates it.
    Failed,     ///< Last check or installation failed; see message.
};

} // namespace pu
