// Host fake of pico.h. The real header gathers the SDK's base headers; the
// C++ port includes it only for __not_in_flash_func, which pico/platform.h
// defines. Nothing here has an external effect.
#ifndef FAKE_PICO_H
#define FAKE_PICO_H

#include "pico/types.h"
#include "pico/platform.h"

#endif
