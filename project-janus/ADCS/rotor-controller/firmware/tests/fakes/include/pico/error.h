// Host fake of pico/error.h. Values match Pico SDK 2.x.
#ifndef FAKE_PICO_ERROR_H
#define FAKE_PICO_ERROR_H

enum pico_error_codes {
    PICO_OK = 0,
    PICO_ERROR_NONE = 0,
    PICO_ERROR_GENERIC = -1,
    PICO_ERROR_TIMEOUT = -2,
};

#endif
