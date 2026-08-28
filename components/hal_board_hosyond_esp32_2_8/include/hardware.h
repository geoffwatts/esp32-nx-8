#pragma once

#define LCD_H_RES          240
#define LCD_V_RES          320
#define LCD_BITS_PIXEL     16
#define LCD_BUF_LINES      30
#define LCD_DOUBLE_BUFFER  1
#define LCD_DRAWBUF_SIZE   (LCD_H_RES * LCD_BUF_LINES)

#define LCD_MIRROR_X       (true)
#define LCD_MIRROR_Y       (false)

#define LCD_PIXEL_CLOCK_HZ (40 * 1000 * 1000)
#define LCD_CMD_BITS       (8)
#define LCD_PARAM_BITS     (8)
#define LCD_SPI_HOST       SPI2_HOST
#define LCD_SPI_CLK        (gpio_num_t) GPIO_NUM_14 // LCD SPI bus clock signal
#define LCD_SPI_MOSI       (gpio_num_t) GPIO_NUM_13 // LCD SPI bus write data signal
#define LCD_SPI_MISO       (gpio_num_t) GPIO_NUM_12 // LCD SPI bus read data signal
#define LCD_DC             (gpio_num_t) GPIO_NUM_2 // LCD command/data selection control signal
#define LCD_CS             (gpio_num_t) GPIO_NUM_15 // LCD screen selection control signal, low level effective
#define LCD_RESET          (gpio_num_t) GPIO_NUM_4 // TODO: Check if this needs to be GPIO_NUM_NC
#define LCD_BUSY           (gpio_num_t) GPIO_NUM_NC

#define LCD_BACKLIGHT      (gpio_num_t) GPIO_NUM_21 // LCD backlight control signal (high-level backlight on, low-level backlight off)

#define LCD_BACKLIGHT_LEDC_CH  (1)

#define TOUCH_X_RES_MIN 15
#define TOUCH_X_RES_MAX 221
#define TOUCH_Y_RES_MIN 15
#define TOUCH_Y_RES_MAX 295

#define TOUCH_CLOCK_HZ ESP_LCD_TOUCH_SPI_CLOCK_HZ
#define TOUCH_SPI      SPI3_HOST
#define TOUCH_SPI_CLK  (gpio_num_t) GPIO_NUM_25 // Resistive touch screen SPI bus clock signal
#define TOUCH_SPI_MOSI (gpio_num_t) GPIO_NUM_32 // Resistive touch screen SPI bus write data signal
#define TOUCH_SPI_MISO (gpio_num_t) GPIO_NUM_39 // Resistive touch screen SPI bus read data signal
#define TOUCH_CS       (gpio_num_t) GPIO_NUM_33 // Resistive touch screen chip selection control signal,low level effective

#define TOUCH_DC       (gpio_num_t) GPIO_NUM_NC
#define TOUCH_RST      (gpio_num_t) GPIO_NUM_NC
#define TOUCH_IRQ      (gpio_num_t) GPIO_NUM_NC // GPIO_NUM_36, XPT driver is working better (for me) without IRQ

#define TOUCH_MIRROR_X (true)
#define TOUCH_MIRROR_Y (false)

/* --- NetworX keypad bus ---------------------------------------------------
 * This board has very little GPIO left over: the LCD takes 2, 4, 12-15 and
 * 21, the touch controller 25, 32, 33 and 39, and the SD slot 5, 18, 19 and
 * 23. GPIO35 (input only, header P3) and GPIO22 (header CN1) are the free
 * pair -- and GPIO35 being input-only is fine, it is the receive side.
 *
 * The bus data line is open collector, idling at the bus rail (~13.6 V) and
 * pulled low by whichever device is talking.
 *
 * Default wiring, one channel of a BSS138 bidirectional level shifter:
 *     shifter LV  -> 3.3 V          shifter HV -> bus + terminal
 *     LV1         -> NX8_BUS_RX and NX8_BUS_TX (both, same node)
 *     HV1         -> bus data line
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
#define NX8_BUS_RX          (gpio_num_t) GPIO_NUM_35
#define NX8_BUS_TX          (gpio_num_t) GPIO_NUM_22

#define NX8_BUS_RX_INVERTED   (false)
#define NX8_BUS_TX_INVERTED   (false)
#define NX8_BUS_TX_OPEN_DRAIN (true)

/* Address this device enrols under. 0xd8 is free on most panels; check the
 * bus log for existing keypads before changing it. */
#define NX8_KEYPAD_ADDR     (0xd8)

/* On-board zones of an NX-8. Raise this if you have zone expanders, but note
 * that only the first byte of the zone bitmap is confirmed against hardware. */
#define NX8_ZONE_COUNT      (8)
