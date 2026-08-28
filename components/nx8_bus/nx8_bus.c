#include "nx8_bus/nx8_bus.h"

#include <inttypes.h>
#include <string.h>

#include "nx8_bus/nx8_crc.h"
#include "nx8_bus/nx8_decode.h"

#include "driver/rmt_encoder.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "soc/soc_caps.h"

static const char *TAG = "nx8_bus";

/* One microsecond per RMT tick keeps the arithmetic trivial: a 250 us bit is
 * 250 ticks, and the 15-bit duration field still spans 32 ms of idle line. */
#define NX8_RMT_RESOLUTION_HZ 1000000

/* Glitch filter. Counted in source-clock ticks by the driver, which caps it at
 * a little over 3 us, so this is about as high as we may ask for. It is three
 * orders of magnitude below a bit period, which is all we need. */
#define NX8_RX_GLITCH_NS 1000

/* Reception ends when one level persists this long. It has to clear the
 * longest run of equal bits inside a message -- ten bit periods, 2.5 ms, for a
 * byte of all ones followed by its stop bit -- while staying well under the
 * gap between messages, which the panel leaves at several milliseconds. */
#define NX8_RX_IDLE_NS 4000000

/* Symbols the driver hands us per callback. Partial reception is enabled, so
 * this only has to outrun the RMT hardware buffer, not hold a whole message. */
#define NX8_RX_SYMBOLS 128

/* A 22-symbol message (20 payload + 2 CRC) is 242 bit periods, and in the
 * worst case every bit alternates, giving 242 runs packed two per symbol. */
#define NX8_TX_SYMBOLS 160

#define NX8_RMT_MEM_BLOCK (SOC_RMT_MEM_WORDS_PER_CHANNEL * 2)

/* Our longest message is ten symbols, ~28 ms at 250 us/bit. */
#define NX8_TX_WAIT_MS 200

static nx8_bus_config_t s_cfg;
static bool s_ready;

static rmt_channel_handle_t s_rx_chan;
static rmt_channel_handle_t s_tx_chan;
static rmt_encoder_handle_t s_tx_encoder;
static rmt_receive_config_t s_rx_cfg;

static QueueHandle_t s_rx_queue;
static SemaphoreHandle_t s_tx_mutex;

static rmt_symbol_word_t s_rx_symbols[NX8_RX_SYMBOLS];
static rmt_symbol_word_t s_tx_symbols[NX8_TX_SYMBOLS];

/* Decoder state, touched only from the RMT ISR (and from nx8_bus_send while
 * the RX channel is disabled, which cannot race with it). */
static nx8_decoder_t s_decoder;
static uint32_t s_bit_ticks;

static nx8_bus_stats_t s_stats;

/* Set by the ISR when it could not re-arm reception; cleared by
 * nx8_bus_service(), which is the only place allowed to recover. */
static volatile bool s_rx_stalled;

/* Symbol-array builder state for the transmit path, guarded by s_tx_mutex. */
static size_t s_tx_nsym;
static bool s_tx_half;
static int s_tx_pending_level = -1;
static uint32_t s_tx_pending_ticks;

/* ---------------------------------------------------------------- receive */

/* Whether the emit callback woke a higher-priority task. A static rather than
 * something threaded through the decoder: this ISR is not reentrant, and
 * handing it a pointer to a stack local would outlive the frame. */
static BaseType_t s_rx_woken;

static void rx_emit(uint16_t symbol, void *user) {
    s_stats.symbols_received++;
    if (xQueueSendFromISR(s_rx_queue, &symbol, &s_rx_woken) != pdTRUE) {
        s_stats.queue_overruns++;
    }
}

static bool rx_done_cb(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *edata, void *ctx) {
    s_rx_woken = pdFALSE;

    for (size_t i = 0; i < edata->num_symbols; i++) {
        rmt_symbol_word_t sym = edata->received_symbols[i];

        /*
         * A zero duration is padding, not a run. Its level field is whatever
         * happened to be left in the word, so feeding it to the decoder flushed
         * the symbol in flight against a bit the line never carried -- and with
         * partial reception on, that padding can land at a chunk boundary in
         * the middle of a message rather than only at the end of one.
         */
        if (sym.duration0) nx8_decode_run(&s_decoder, sym.level0, sym.duration0);
        if (sym.duration1) nx8_decode_run(&s_decoder, sym.level1, sym.duration1);
    }

    /* Reception genuinely ended: the line is back at bus idle, whatever the
     * last symbol word happened to contain. */
    if (edata->flags.is_last) nx8_decode_idle(&s_decoder);
    s_stats.framing_errors = s_decoder.framing_errors;

    /* With partial reception the driver reuses our buffer as soon as we
     * return, so the decoding above has to happen here rather than in a task.
     * Only a finished transaction needs re-arming. */
    if (edata->flags.is_last) {
        if (rmt_receive(chan, s_rx_symbols, sizeof(s_rx_symbols), &s_rx_cfg) != ESP_OK) {
            /* Nothing else re-arms reception, so a failure here means the bus
             * goes silent permanently. Flag it for nx8_bus_service() to pick
             * up -- we cannot log or take a lock from an ISR. */
            s_rx_stalled = true;
            s_stats.rx_restart_needed++;
        }
    }
    return s_rx_woken == pdTRUE;
}

/* --------------------------------------------------------------- transmit */

static void tx_emit(int level, uint32_t ticks) {
    while (ticks) {
        uint32_t chunk = ticks > 32767 ? 32767 : ticks;
        if (!s_tx_half) {
            if (s_tx_nsym >= NX8_TX_SYMBOLS) {
                /* Cannot happen for a legal message -- 22 symbols is 242 bit
                 * periods, or 121 RMT symbols -- but never run off the end. */
                s_stats.tx_overflows++;
                return;
            }
            s_tx_symbols[s_tx_nsym].duration0 = chunk;
            s_tx_symbols[s_tx_nsym].level0 = level;
            s_tx_half = true;
        } else {
            s_tx_symbols[s_tx_nsym].duration1 = chunk;
            s_tx_symbols[s_tx_nsym].level1 = level;
            s_tx_nsym++;
            s_tx_half = false;
        }
        ticks -= chunk;
    }
}

/**
 * Push one bus-level run, merging it with the previous one where possible so a
 * byte of identical bits costs a single RMT symbol half instead of nine.
 *
 * Symbols always store the inverted bus level, and the GPIO matrix inverts it
 * back for a driver that needs it (see NX8_TX_MATRIX_INVERT). That is not
 * cosmetic: the RMT driver pins the output at internal level 0 the moment the
 * channel is created, long before the first transmission sets it from
 * eot_level. Encoding bus-idle as internal 0 is what keeps the pin at the
 * released state from power-on instead of holding the bus low until we first
 * transmit.
 */
static void tx_push(int bus_level, uint32_t ticks) {
    int internal = !bus_level;
    if (s_tx_pending_level == internal) {
        s_tx_pending_ticks += ticks;
        return;
    }
    if (s_tx_pending_level >= 0) tx_emit(s_tx_pending_level, s_tx_pending_ticks);
    s_tx_pending_level = internal;
    s_tx_pending_ticks = ticks;
}

static void tx_begin(void) {
    s_tx_nsym = 0;
    s_tx_half = false;
    s_tx_pending_level = -1;
    s_tx_pending_ticks = 0;
}

static void tx_end(void) {
    if (s_tx_pending_level >= 0) {
        tx_emit(s_tx_pending_level, s_tx_pending_ticks);
        s_tx_pending_level = -1;
    }
    if (s_tx_half && s_tx_nsym < NX8_TX_SYMBOLS) {
        /* Pad the unused half of the last symbol. A zero duration would be read
         * as an end marker by the hardware, so spend one tick at idle instead. */
        s_tx_symbols[s_tx_nsym].duration1 = 1;
        s_tx_symbols[s_tx_nsym].level1 = 0; /* internal 0 == bus idle */
        s_tx_nsym++;
    }
    s_tx_half = false;
}

/** Encode one 9-bit symbol: start bit, nine data bits LSB first, stop bit. */
static void tx_put_symbol(uint16_t value) {
    tx_push(0, s_bit_ticks);
    for (int i = 0; i < 9; i++) {
        tx_push((value >> i) & 1, s_bit_ticks);
    }
    tx_push(1, s_bit_ticks);
}

esp_err_t nx8_bus_send(const uint8_t *data, size_t len) {
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "bus not initialised");
    ESP_RETURN_ON_FALSE(data && len && len <= NX8_BUS_MAX_TX_LEN, ESP_ERR_INVALID_ARG, TAG, "bad message");

    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);

    tx_begin();
    tx_push(1, s_bit_ticks); /* settle the line before the first start bit */
    for (size_t i = 0; i < len; i++) {
        /* The ninth bit marks the first symbol of the message. */
        tx_put_symbol(i == 0 ? (uint16_t)(data[i] | 0x100) : data[i]);
    }
    uint16_t crc = nx8_bus_crc(data, len);
    tx_put_symbol(crc & 0xff);
    tx_put_symbol(crc >> 8);
    tx_push(1, s_bit_ticks * 2);
    tx_end();

    /* Half duplex: our own transmission is visible on the RX pin. */
    esp_err_t err = rmt_disable(s_rx_chan);
    if (err == ESP_OK) {
        rmt_transmit_config_t tx_cfg = {
            .loop_count = 0,
            .flags.eot_level = 0, /* internal 0 == bus idle, in either wiring */
        };
        err = rmt_transmit(s_tx_chan, s_tx_encoder, s_tx_symbols,
                           s_tx_nsym * sizeof(rmt_symbol_word_t), &tx_cfg);
        if (err == ESP_OK) {
            err = rmt_tx_wait_all_done(s_tx_chan, NX8_TX_WAIT_MS);
            if (err == ESP_OK) {
                s_stats.messages_sent++;
            } else {
                /* The line may still be shifting out, so re-arming RX below
                 * will decode our own tail. Better than staying deaf. */
                s_stats.tx_timeouts++;
                ESP_LOGW(TAG, "transmit did not finish in %d ms", NX8_TX_WAIT_MS);
            }
        }

        /* Restore reception whatever happened above. This used to be two
         * ESP_ERROR_CHECKs, which aborted the whole device on any transient
         * failure -- on a path that runs for every single message we send. */
        nx8_decode_reset(&s_decoder);
        esp_err_t rx_err = rmt_enable(s_rx_chan);
        if (rx_err == ESP_OK) {
            rx_err = rmt_receive(s_rx_chan, s_rx_symbols, sizeof(s_rx_symbols), &s_rx_cfg);
        }
        if (rx_err != ESP_OK) {
            ESP_LOGE(TAG, "could not restore reception: %s", esp_err_to_name(rx_err));
            s_rx_stalled = true;
            s_stats.rx_restart_needed++;
            if (err == ESP_OK) err = rx_err;
        }
    }

    xSemaphoreGive(s_tx_mutex);
    return err;
}

/* -------------------------------------------------------------- lifecycle */

esp_err_t nx8_bus_read(uint16_t *out_symbol, TickType_t timeout) {
    ESP_RETURN_ON_FALSE(s_ready && out_symbol, ESP_ERR_INVALID_STATE, TAG, "bus not initialised");
    return xQueueReceive(s_rx_queue, out_symbol, timeout) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void nx8_bus_flush_rx(void) {
    if (s_rx_queue) xQueueReset(s_rx_queue);
}

void nx8_bus_get_stats(nx8_bus_stats_t *out_stats) {
    if (out_stats) *out_stats = s_stats;
}

bool nx8_bus_needs_restart(void) { return s_rx_stalled; }

esp_err_t nx8_bus_restart_rx(void) {
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "bus not initialised");

    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);

    /* Ignore the disable result: the channel may already be stopped, which is
     * exactly the state we are recovering from. */
    rmt_disable(s_rx_chan);
    nx8_decode_reset(&s_decoder);

    esp_err_t err = rmt_enable(s_rx_chan);
    if (err == ESP_OK) {
        err = rmt_receive(s_rx_chan, s_rx_symbols, sizeof(s_rx_symbols), &s_rx_cfg);
    }
    if (err == ESP_OK) {
        s_rx_stalled = false;
        s_stats.rx_restarts++;
        ESP_LOGW(TAG, "reception restarted");
    } else {
        ESP_LOGE(TAG, "reception restart failed: %s", esp_err_to_name(err));
    }

    xSemaphoreGive(s_tx_mutex);
    return err;
}

esp_err_t nx8_bus_init(const nx8_bus_config_t *config) {
    ESP_RETURN_ON_FALSE(config, ESP_ERR_INVALID_ARG, TAG, "no config");
    ESP_RETURN_ON_FALSE(!s_ready, ESP_ERR_INVALID_STATE, TAG, "already initialised");
    ESP_RETURN_ON_FALSE(config->rx_gpio != config->tx_gpio, ESP_ERR_INVALID_ARG, TAG, "rx and tx must differ");
    ESP_RETURN_ON_FALSE(config->bit_time_us >= 20, ESP_ERR_INVALID_ARG, TAG, "bit time too short");

    s_cfg = *config;
    s_bit_ticks = s_cfg.bit_time_us; /* one tick per microsecond */
    nx8_decode_init(&s_decoder, s_bit_ticks, s_cfg.rx_inverted, rx_emit, NULL);

    s_rx_queue = xQueueCreate(s_cfg.rx_queue_len ? s_cfg.rx_queue_len : 256, sizeof(uint16_t));
    ESP_RETURN_ON_FALSE(s_rx_queue, ESP_ERR_NO_MEM, TAG, "no memory for rx queue");
    s_tx_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_tx_mutex, ESP_ERR_NO_MEM, TAG, "no memory for tx mutex");

    rmt_tx_channel_config_t tx_chan_cfg = {
        .gpio_num = s_cfg.tx_gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = NX8_RMT_RESOLUTION_HZ,
        .mem_block_symbols = NX8_RMT_MEM_BLOCK,
        .trans_queue_depth = 2,
        /* Symbols hold the inverted bus level, so a driver that pulls the bus
         * low on a pin high needs no matrix inversion, and one that pulls it
         * low on a pin low does. */
        .flags.invert_out = !s_cfg.tx_inverted,
    };
    ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&tx_chan_cfg, &s_tx_chan), TAG, "tx channel");

    /*
     * An open-drain interface must never be driven high: on a MOSFET level
     * shifter that forward-biases the body diode into the bus.
     *
     * ESP-IDF 6 dropped rmt_tx_channel_config_t::io_od_mode, so set it on the
     * pad ourselves. gpio_od_enable() only flips the open-drain bit and leaves
     * the GPIO matrix routing the channel set up, which is what the driver used
     * to do internally.
     */
    if (s_cfg.tx_open_drain) {
        ESP_RETURN_ON_ERROR(gpio_od_enable(s_cfg.tx_gpio), TAG, "tx open drain");
    }

    rmt_copy_encoder_config_t copy_cfg = {};
    ESP_RETURN_ON_ERROR(rmt_new_copy_encoder(&copy_cfg, &s_tx_encoder), TAG, "tx encoder");

    rmt_rx_channel_config_t rx_chan_cfg = {
        .gpio_num = s_cfg.rx_gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = NX8_RMT_RESOLUTION_HZ,
        .mem_block_symbols = NX8_RMT_MEM_BLOCK,
    };
    ESP_RETURN_ON_ERROR(rmt_new_rx_channel(&rx_chan_cfg, &s_rx_chan), TAG, "rx channel");

    rmt_rx_event_callbacks_t cbs = {.on_recv_done = rx_done_cb};
    ESP_RETURN_ON_ERROR(rmt_rx_register_event_callbacks(s_rx_chan, &cbs, NULL), TAG, "rx callbacks");

    s_rx_cfg = (rmt_receive_config_t){
        .signal_range_min_ns = NX8_RX_GLITCH_NS,
        .signal_range_max_ns = NX8_RX_IDLE_NS,
        .flags.en_partial_rx = true,
    };

    ESP_RETURN_ON_ERROR(rmt_enable(s_tx_chan), TAG, "enable tx");
    ESP_RETURN_ON_ERROR(rmt_enable(s_rx_chan), TAG, "enable rx");
    ESP_RETURN_ON_ERROR(rmt_receive(s_rx_chan, s_rx_symbols, sizeof(s_rx_symbols), &s_rx_cfg), TAG, "arm rx");

    s_ready = true;
    ESP_LOGI(TAG, "bus up: rx=%d tx=%d (%s%s), %" PRIu32 " us/bit (%" PRIu32 " baud)",
             (int)s_cfg.rx_gpio, (int)s_cfg.tx_gpio,
             s_cfg.tx_open_drain ? "open drain" : "push pull",
             s_cfg.tx_inverted ? ", inverting" : "",
             s_cfg.bit_time_us, 1000000 / s_cfg.bit_time_us);
    return ESP_OK;
}
