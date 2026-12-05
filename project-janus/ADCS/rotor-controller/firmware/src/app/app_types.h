#pragma once

// Application-level fault, latched by Application::trip(). Values go out on
// CAN (status reply byte 4) and must stay equal to main.c:39-46.

#include <cstdint>

namespace finertia {

enum class AppFault : std::uint8_t {
    none = 0,
    init = 1,          // Drive::init() failed
    temp_io = 2,       // TMP100 I2C failure or reading outside -40..125 C
    temp_high = 3,     // board temperature at or above 65 C
    can_overflow = 4,  // CAN receive overflow or reply queue full
    lease = 5,         // armed with no accepted command for the lease time
};

}  // namespace finertia
