#pragma once

#define LCD_H_RES          240
#define LCD_V_RES          320
#define LCD_BITS_PIXEL     16
#define LCD_BUF_LINES      30
#define LCD_DOUBLE_BUFFER  1
#define LCD_DRAWBUF_SIZE   (LCD_H_RES * LCD_BUF_LINES)

#define LCD_MIRROR_X       (true)
#define LCD_MIRROR_Y       (false)
#define LCD_INVERT_COLORS  (true)

#define LCD_PIXEL_CLOCK_HZ (40 * 1000 * 1000)
#define LCD_CMD_BITS       (8)
#define LCD_PARAM_BITS     (8)
#define LCD_SPI_HOST       SPI3_HOST
#define LCD_SPI_CLK        (gpio_num_t) GPIO_NUM_12 // LCD SPI bus clock signal
#define LCD_SPI_MOSI       (gpio_num_t) GPIO_NUM_11 // LCD SPI bus write data signal
#define LCD_SPI_MISO       (gpio_num_t) GPIO_NUM_13 // LCD SPI bus read data signal
#define LCD_DC             (gpio_num_t) GPIO_NUM_46 // LCD command/data selection control signal
#define LCD_CS             (gpio_num_t) GPIO_NUM_10 // LCD screen selection control signal, low level effective
#define LCD_RESET          (gpio_num_t) GPIO_NUM_NC
#define LCD_BUSY           (gpio_num_t) GPIO_NUM_NC

#define LCD_BACKLIGHT      (gpio_num_t) GPIO_NUM_45 // LCD backlight control signal (high-level backlight on, low-level backlight off)

#define LCD_BACKLIGHT_LEDC_CH  (1)

#define TOUCH_X_RES_MIN 25
#define TOUCH_X_RES_MAX 237
#define TOUCH_Y_RES_MIN 5
#define TOUCH_Y_RES_MAX 308

#define TOUCH_CLOCK_HZ 100000
#define TOUCH_I2C_ADDR 0x38
#define TOUCH_I2C_PORT    I2C_NUM_0
#define TOUCH_SDA      (gpio_num_t) GPIO_NUM_16 // Capacitive touch screen I2C bus data signal
#define TOUCH_SCL      (gpio_num_t) GPIO_NUM_15 // Capacitive touch screen I2C bus clock signal
#define TOUCH_IRQ      (gpio_num_t) GPIO_NUM_17 // GPIO_NUM_17
#define TOUCH_RST      (gpio_num_t) GPIO_NUM_18 // GPIO_NUM_18
#define TOUCH_I2C_ADDR    0x38

#define TOUCH_SWAP_XY  (false)
#define TOUCH_MIRROR_X (false)
#define TOUCH_MIRROR_Y (false)

/* --- NetworX keypad bus ---------------------------------------------------
 * Both pins land on the same level-shifter node, so which one is RX and which
 * is TX only matters to the firmware. GPIO3 is an ESP32-S3 strapping pin
 * (JTAG source select, ignored unless STRAP_JTAG_SEL is burned) so it takes
 * the input role; GPIO2 has no strapping duty and does the driving. Both are
 * clear of the LCD (10-13, 45, 46) and the touch controller (15-18).
 *
 * The bus data line is open collector, idling at the bus rail (~13.6 V) and
 * pulled low by whichever device is talking.
 *
 * Default wiring, one channel of a BSS138 bidirectional level shifter:
 *     shifter LV  -> 3.3 V          shifter HV -> panel POS
 *     LV1         -> NX8_BUS_RX and NX8_BUS_TX (both, same node)
 *     HV GND      -> panel COM        HV1 -> panel DATA
 * The shifter is already open drain in both directions, which is exactly what
 * the bus wants: releasing LV lets the panel's pull-up take the line high, and
 * pulling LV low sinks it. The TX pin is configured open drain to match --
 * driving it high would forward-bias the MOSFET's body diode into the bus.
 * A pin low therefore means a bus low, hence NX8_BUS_TX_INVERTED = false.
 *
 * For HomeAccessoryKid's original 4512 + NPN interface instead
 * (docs/reference/NX8-to-ESP8266-schema.png), wire RX through the 33k/10k divider
 * and set:
 *     #define NX8_BUS_TX_OPEN_DRAIN (false)
 *     #define NX8_BUS_TX_INVERTED   (true)
 */
#define NX8_BUS_RX          (gpio_num_t) GPIO_NUM_3
#define NX8_BUS_TX          (gpio_num_t) GPIO_NUM_2

#define NX8_BUS_RX_INVERTED   (false)
#define NX8_BUS_TX_INVERTED   (false)
#define NX8_BUS_TX_OPEN_DRAIN (true)

/* Address this device enrols under. 0xd8 is free on most panels; check the
 * bus log for existing keypads before changing it. */
#define NX8_KEYPAD_ADDR     (0xd8)

/* On-board zones of an NX-8. Raise this if you have zone expanders, but note
 * that only the first byte of the zone bitmap is confirmed against hardware. */
#define NX8_ZONE_COUNT      (8)
