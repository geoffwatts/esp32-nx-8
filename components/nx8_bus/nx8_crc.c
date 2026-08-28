#include "nx8_bus/nx8_crc.h"

uint16_t nx8_bus_crc(const uint8_t *data, size_t len) {
    /* Fletcher-16; see https://en.wikipedia.org/wiki/Fletcher%27s_checksum */
    uint32_t c0 = 0, c1 = 0;

    for (size_t i = 0; i < len; i++) {
        c0 += data[i];
        c1 += c0;
    }
    c0 %= 255;
    c1 %= 255;
    return (uint16_t)((c1 << 8) | c0);
}
