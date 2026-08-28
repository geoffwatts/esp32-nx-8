#pragma once
/** Checksum used by every message on the NetworX bus. Free of ESP-IDF so it
 *  can be exercised on a host. */

#include <stddef.h>
#include <stdint.h>

uint16_t nx8_bus_crc(const uint8_t *data, size_t len);
