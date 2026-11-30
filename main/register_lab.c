// POST /api/lab/run runs a script of ASIC commands, one per line, and answers with a text log.
//
// Numbers are hexadecimal for addresses, registers, values and bytes, decimal for times and counts.
// DEST is "all" (broadcast) or a chip address.
//
//   baud N              host UART rate (the chips' own rate is a register write)
//   reset LOW REL       ASIC reset pin low LOW ms, then high and wait REL ms
//   hold                ASIC reset pin low
//   power V             core voltage in volts, 0 turns the core power off where the board can
//   w DEST REG VALUE    write a register
//   r DEST REG [N]      read a register; returns once N bytes arrived, or once the line is idle
//   cmd TYPE DEST REG   any 5-byte command (53 = chain inactive, 40 = set address...)
//   tx BYTES            raw bytes, sent as given
//   rx MS               keep what arrives during MS ms
//   rt FIRST GAP        read timeouts: wait FIRST ms for the first byte, end after GAP ms idle (30 5)
//   delay MS            wait
//   init                the stock ASIC init, at the frequency and voltage of the settings
//   repeat N ... end    repeat the lines between, nested up to 4 deep
//   mark TEXT           copy TEXT into the log
//
// Every log line starts with the time in microseconds since the run started:
//   T TX hex | T RX hex | T MARK text | T OK text | T ERR text

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "asic_init.h"
#include "asic_reset.h"
#include "crc.h"
#include "global_state.h"
#include "http_server.h"
#include "register_lab.h"
#include "serial.h"
#include "vcore.h"

#define SCRIPT_MAX (32 * 1024)
#define OUT_MAX (2 * 1024 * 1024)
#define RX_MAX 1024
#define LOOP_DEPTH 4
#define RUN_LIMIT_US (300LL * 1000 * 1000)
#define LAB_LINE_MAX 256

static const char * TAG = "register_lab";

typedef struct
{
    char * buf;
    size_t len;
    size_t cap;
    bool full;
    int64_t t0;
} lab_out_t;

static lab_out_t * hook_out;
static int first_ms = 30;
static int gap_ms = 5;

static void out_printf(lab_out_t * out, const char * fmt, ...)
{
    if (out->full) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out->buf + out->len, out->cap - out->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t) n >= out->cap - out->len) {
        out->full = true;
        out->buf[out->len] = '\0';
        return;
    }
    out->len += n;
}

static void out_line(lab_out_t * out, const char * tag, const char * fmt, ...)
{
    char text[LAB_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    out_printf(out, "%lld %s %s\n", (long long) (esp_timer_get_time() - out->t0), tag, text);
}

static void out_hex(lab_out_t * out, const char * tag, const uint8_t * data, int len)
{
    out_printf(out, "%lld %s ", (long long) (esp_timer_get_time() - out->t0), tag);
    for (int i = 0; i < len; i++) {
        out_printf(out, "%02x", data[i]);
    }
    out_printf(out, "\n");
}

// Every frame sent to the chips during a run, the stock driver's included
static void lab_tx_hook(const uint8_t * data, int len)
{
    if (hook_out != NULL && len > 0) {
        out_hex(hook_out, "TX", data, len);
    }
}

static void lab_send(const uint8_t * data, int len)
{
    SERIAL_send((uint8_t *) data, len, false);
    uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(100));
}

// Kept off the HTTP task's stack; one run at a time (see POST_lab_run)
static uint8_t rx_buf[RX_MAX];

// Waits for the first byte, then keeps reading until the line is idle or `expected` bytes arrived
static void collect(lab_out_t * out, int expected)
{
    int limit = expected > 0 && expected < RX_MAX ? expected : RX_MAX;
    int received = 0;

    int n = SERIAL_rx(rx_buf, expected > 0 ? limit : 1, first_ms);
    if (n > 0) {
        received = n;
    }
    while (received > 0 && received < limit) {
        int more = SERIAL_rx(rx_buf + received, limit - received, gap_ms);
        if (more <= 0) {
            break;
        }
        received += more;
    }
    out_hex(out, "RX", rx_buf, received);
}

static bool parse_dest(const char * s, uint8_t * type_bit, uint8_t * addr)
{
    if (strcmp(s, "all") == 0) {
        *type_bit = 0x10;
        *addr = 0;
        return true;
    }
    char * end;
    unsigned long v = strtoul(s, &end, 16);
    if (*end != '\0' || v > 0xFF) {
        return false;
    }
    *type_bit = 0;
    *addr = v;
    return true;
}

static int hexbytes(const char * s, uint8_t * out, int cap)
{
    int n = 0;
    while (*s && n < cap) {
        while (*s == ' ') {
            s++;
        }
        if (!isxdigit((unsigned char) s[0]) || !isxdigit((unsigned char) s[1])) {
            break;
        }
        char pair[3] = {s[0], s[1], 0};
        out[n++] = strtoul(pair, NULL, 16);
        s += 2;
    }
    return n;
}

typedef struct
{
    const char * body; // first line inside the loop
    int left;          // runs still to do after the current one
} loop_t;

static void run_script(GlobalState * GLOBAL_STATE, const char * script, lab_out_t * out)
{
    loop_t loops[LOOP_DEPTH];
    int depth = 0;
    const char * p = script;

    while (*p && !out->full) {
        if (esp_timer_get_time() - out->t0 > RUN_LIMIT_US) {
            out_line(out, "ERR", "run longer than %lld s, stopped", RUN_LIMIT_US / 1000000);
            return;
        }

        const char * eol = strchr(p, '\n');
        size_t len = eol ? (size_t) (eol - p) : strlen(p);
        const char * next = eol ? eol + 1 : p + len;
        char line[LAB_LINE_MAX];
        if (len >= sizeof(line)) {
            out_line(out, "ERR", "line too long");
            return;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        char * cr = strchr(line, '\r');
        if (cr) {
            *cr = '\0';
        }
        char * hash = strchr(line, '#');
        if (hash) {
            *hash = '\0';
        }

        char op[16] = "";
        char a1[64] = "", a2[64] = "", a3[64] = "";
        int args = sscanf(line, "%15s %63s %63s %63s", op, a1, a2, a3);
        p = next;
        if (args <= 0) {
            continue;
        }

        if (strcmp(op, "repeat") == 0) {
            int count = atoi(a1);
            if (depth >= LOOP_DEPTH || count < 1) {
                out_line(out, "ERR", "bad repeat: %s", line);
                return;
            }
            loops[depth].body = p;
            loops[depth].left = count - 1;
            depth++;
        } else if (strcmp(op, "end") == 0) {
            if (depth == 0) {
                out_line(out, "ERR", "end without repeat");
                return;
            }
            if (loops[depth - 1].left > 0) {
                loops[depth - 1].left--;
                p = loops[depth - 1].body;
            } else {
                depth--;
            }
        } else if (strcmp(op, "mark") == 0) {
            const char * text = line + strlen("mark");
            while (*text == ' ') {
                text++;
            }
            out_line(out, "MARK", "%s", text);
        } else if (strcmp(op, "delay") == 0) {
            vTaskDelay(pdMS_TO_TICKS(atoi(a1)));
        } else if (strcmp(op, "baud") == 0) {
            int baud = atoi(a1);
            SERIAL_set_baud(baud);
            out_line(out, "OK", "baud %d", baud);
        } else if (strcmp(op, "rt") == 0) {
            first_ms = atoi(a1);
            gap_ms = atoi(a2);
        } else if (strcmp(op, "reset") == 0) {
            // A reset chip no longer routes its temperature diode: no reading until the next init
            GLOBAL_STATE->ASIC_initalized = false;
            asic_reset(atoi(a1), atoi(a2));
            out_line(out, "OK", "reset %s %s", a1, a2);
        } else if (strcmp(op, "hold") == 0) {
            GLOBAL_STATE->ASIC_initalized = false;
            asic_hold_reset_low();
            out_line(out, "OK", "hold");
        } else if (strcmp(op, "power") == 0) {
            float volts = strtof(a1, NULL);
            bool can_cut = GLOBAL_STATE->DEVICE_CONFIG.asic_enable || GLOBAL_STATE->DEVICE_CONFIG.TPS546;
            esp_err_t err = (volts == 0.0f && !can_cut) ? ESP_ERR_NOT_SUPPORTED : VCORE_set_voltage(GLOBAL_STATE, volts);
            if (volts == 0.0f && err == ESP_OK) {
                GLOBAL_STATE->ASIC_initalized = false;
            }
            out_line(out, err == ESP_OK ? "OK" : "ERR", "power %.3f: %s", volts, esp_err_to_name(err));
        } else if (strcmp(op, "w") == 0 || strcmp(op, "r") == 0 || strcmp(op, "cmd") == 0) {
            uint8_t frame[11] = {0x55, 0xAA};
            uint8_t bit = 0, addr = 0;
            if (strcmp(op, "w") == 0) {
                if (args < 4 || !parse_dest(a1, &bit, &addr)) {
                    out_line(out, "ERR", "bad line: %s", line);
                    return;
                }
                uint32_t value = strtoul(a3, NULL, 16);
                frame[2] = 0x41 | bit;
                frame[3] = 9;
                frame[4] = addr;
                frame[5] = strtoul(a2, NULL, 16);
                frame[6] = value >> 24;
                frame[7] = value >> 16;
                frame[8] = value >> 8;
                frame[9] = value;
                frame[10] = crc5(frame + 2, 8);
                lab_send(frame, 11);
            } else if (strcmp(op, "r") == 0) {
                if (args < 3 || !parse_dest(a1, &bit, &addr)) {
                    out_line(out, "ERR", "bad line: %s", line);
                    return;
                }
                frame[2] = 0x42 | bit;
                frame[3] = 5;
                frame[4] = addr;
                frame[5] = strtoul(a2, NULL, 16);
                frame[6] = crc5(frame + 2, 4);
                SERIAL_clear_buffer();
                lab_send(frame, 7);
                collect(out, args >= 4 ? atoi(a3) : 0);
            } else {
                if (args < 4 || !parse_dest(a2, &bit, &addr)) {
                    out_line(out, "ERR", "bad line: %s", line);
                    return;
                }
                frame[2] = strtoul(a1, NULL, 16) | bit;
                frame[3] = 5;
                frame[4] = addr;
                frame[5] = strtoul(a3, NULL, 16);
                frame[6] = crc5(frame + 2, 4);
                lab_send(frame, 7);
            }
        } else if (strcmp(op, "tx") == 0) {
            uint8_t bytes[128];
            int n = hexbytes(line + strlen("tx"), bytes, sizeof(bytes));
            lab_send(bytes, n);
        } else if (strcmp(op, "rx") == 0) {
            int64_t until = esp_timer_get_time() + (int64_t) atoi(a1) * 1000;
            while (esp_timer_get_time() < until) {
                int n = SERIAL_rx(rx_buf, sizeof(rx_buf), 1);
                if (n > 0) {
                    out_hex(out, "RX", rx_buf, n);
                }
            }
        } else if (strcmp(op, "init") == 0) {
            uint8_t chips = asic_initialize(GLOBAL_STATE, ASIC_INIT_RECOVERY, 0);
            uint32_t baud = 0;
            uart_get_baudrate(UART_NUM_1, &baud);
            out_line(out, chips > 0 ? "OK" : "ERR", "init: %u chip(s), host at %lu baud", (unsigned) chips, (unsigned long) baud);
        } else {
            out_line(out, "ERR", "unknown command: %s", line);
            return;
        }
    }
    if (depth != 0) {
        out_line(out, "ERR", "repeat without end");
    }
}

esp_err_t POST_lab_run(httpd_req_t * req)
{
    static SemaphoreHandle_t busy;
    if (busy == NULL) {
        busy = xSemaphoreCreateMutex();
    }
    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (req->content_len == 0 || req->content_len > SCRIPT_MAX) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "script empty or too long");
    }
    if (xSemaphoreTake(busy, 0) != pdTRUE) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "a run is already going");
    }

    GlobalState * GLOBAL_STATE = (GlobalState *) httpd_get_global_user_ctx(req->handle);
    char * script = heap_caps_malloc(req->content_len + 1, MALLOC_CAP_SPIRAM);
    lab_out_t out = {.buf = heap_caps_malloc(OUT_MAX, MALLOC_CAP_SPIRAM), .cap = OUT_MAX};
    esp_err_t res = ESP_OK;

    if (script == NULL || out.buf == NULL) {
        res = httpd_resp_send_500(req);
        goto done;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, script + got, req->content_len - got);
        if (n <= 0) {
            res = httpd_resp_send_500(req);
            goto done;
        }
        got += n;
    }
    script[got] = '\0';
    out.buf[0] = '\0';

    if (!SERIAL_is_initialized()) {
        SERIAL_init();
    }
    ESP_LOGI(TAG, "Running a script of %u bytes", (unsigned) got);
    out.t0 = esp_timer_get_time();
    hook_out = &out;
    SERIAL_set_tx_hook(lab_tx_hook);
    run_script(GLOBAL_STATE, script, &out);
    SERIAL_set_tx_hook(NULL);
    hook_out = NULL;
    if (out.full) {
        size_t keep = out.cap > 64 ? out.cap - 64 : 0;
        out.len = out.len < keep ? out.len : keep;
        out.full = false;
        out_line(&out, "ERR", "log full, the rest was dropped");
    }
    ESP_LOGI(TAG, "Script done, %u bytes of log", (unsigned) out.len);

    httpd_resp_set_type(req, "text/plain");
    for (size_t sent = 0; sent < out.len && res == ESP_OK; sent += 4096) {
        size_t n = out.len - sent < 4096 ? out.len - sent : 4096;
        res = httpd_resp_send_chunk(req, out.buf + sent, n);
    }
    if (res == ESP_OK) {
        res = httpd_resp_send_chunk(req, NULL, 0);
    }

done:
    free(script);
    free(out.buf);
    xSemaphoreGive(busy);
    return res;
}
