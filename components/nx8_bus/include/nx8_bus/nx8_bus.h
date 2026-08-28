#pragma once
/**
 * NetworX (Caddx/Interlogix NX-4/NX-6/NX-8) keypad bus driver for ESP32.
 *
 * The bus is a single-wire, half-duplex, 9-bit serial link at 4000 baud
 * (250 us per bit).  Framing is one start bit (line low), nine data bits
 * least-significant first, and one stop bit (line high).  The ninth bit marks
 * the first symbol of a message; that symbol's low eight bits carry the
 * destination address (0x00-0x07 = the panel broadcasting status, 0xd8 =
 * a keypad).  Every message ends with a two-byte Fletcher-16 checksum, low
 * byte first.
 *
 * The data line is open collector: devices pull it low and a pull-up in the
 * panel returns it to the bus rail.  Any interface that can sink the line and
 * otherwise leave it alone will work.  Two are supported directly:
 *
 *   BSS138 level shifter (tx_open_drain = true, tx_inverted = false)
 *       One channel of the usual bidirectional MOSFET shifter, LV to 3.3 V and
 *       HV to the bus rail.  Both ESP pins go to that channel's LV node.  The
 *       TX pin MUST be open drain: driving it high would push current through
 *       the MOSFET's body diode into the bus.
 *
 *   4512 bus driver (tx_open_drain = false, tx_inverted = true)
 *       HomeAccessoryKid's original schematic: a 4512 at a fixed address whose
 *       inhibit pin is driven through an NPN, so a high on the TX pin pulls
 *       the bus low, plus a 33k/10k divider into the RX pin.
 *
 * Timing is handled by the RMT peripheral rather than by bit-banging, so
 * Wi-Fi and LVGL interrupt activity cannot skew the waveform.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

/** Longest message this driver will transmit, excluding the CRC. */
#define NX8_BUS_MAX_TX_LEN 20

typedef struct {
    gpio_num_t rx_gpio;     /*!< Pin fed by the bus divider */
    gpio_num_t tx_gpio;     /*!< Pin driving the bus driver */
    uint32_t bit_time_us;   /*!< Bit period in microseconds; 250 == 4000 baud */
    bool rx_inverted;       /*!< true if the RX pin is low while the bus is idle */
    bool tx_inverted;       /*!< true if driving the TX pin high pulls the bus low */
    bool tx_open_drain;     /*!< true if the TX pin may only sink, never source */
    size_t rx_queue_len;    /*!< Depth of the decoded-symbol queue */
} nx8_bus_config_t;

#define NX8_BUS_DEFAULT_CONFIG()      \
    {                                 \
        .rx_gpio = GPIO_NUM_NC,       \
        .tx_gpio = GPIO_NUM_NC,       \
        .bit_time_us = 250,           \
        .rx_inverted = false,         \
        .tx_inverted = false,         \
        .tx_open_drain = true,        \
        .rx_queue_len = 256,          \
    }

/** Counters exposed for diagnostics / the on-screen status page. */
typedef struct {
    uint32_t symbols_received;
    uint32_t framing_errors;
    uint32_t queue_overruns;
    uint32_t messages_sent;
    uint32_t tx_overflows;
    uint32_t tx_timeouts;        /*!< transmissions that did not finish in time */
    uint32_t rx_restart_needed;  /*!< times reception could not be re-armed */
    uint32_t rx_restarts;        /*!< successful recoveries */
} nx8_bus_stats_t;

/**
 * @brief Bring up the RMT channels and start receiving.
 */
esp_err_t nx8_bus_init(const nx8_bus_config_t *config);

/**
 * @brief Pop one decoded 9-bit symbol from the receive queue.
 *
 * @param out_symbol Receives the symbol; bit 8 is set on the first symbol of
 *                   a message.
 * @param timeout    FreeRTOS ticks to wait.
 * @return ESP_OK, or ESP_ERR_TIMEOUT if nothing arrived in time.
 */
esp_err_t nx8_bus_read(uint16_t *out_symbol, TickType_t timeout);

/**
 * @brief Send a message: sets the ninth bit on data[0], appends the CRC.
 *
 * Reception is suspended for the duration so we do not decode our own echo.
 * The call blocks until the last stop bit has been clocked out.
 */
esp_err_t nx8_bus_send(const uint8_t *data, size_t len);

/** @brief Fletcher-16 checksum, as used by the NetworX bus. */
uint16_t nx8_bus_crc(const uint8_t *data, size_t len);

/** @brief Drop anything already decoded but not yet read. */
void nx8_bus_flush_rx(void);

void nx8_bus_get_stats(nx8_bus_stats_t *out_stats);

/** @brief True if reception died and nx8_bus_restart_rx() should be called. */
bool nx8_bus_needs_restart(void);

/**
 * @brief Tear down and re-arm the receive channel.
 *
 * Nothing else recovers reception: if the ISR cannot re-arm it, the driver goes
 * silent for good. The protocol layer calls this when the bus has been quiet
 * for longer than it should be.
 */
esp_err_t nx8_bus_restart_rx(void);
