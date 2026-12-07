#include "bzm/platform_serial.h"
#include "bzm/platform.h"
#include <pthread.h>

bzm_status_t bzm_port_serial_init(void) { return bzm_serial_init(); }
bzm_status_t bzm_port_serial_set_baud(int baud) { return bzm_serial_set_baud(baud); }
bzm_status_t bzm_port_serial_wait_tx_done(uint32_t timeout_ms) { return bzm_serial_wait_tx(timeout_ms); }
bzm_status_t bzm_port_serial_prepare_session(int baud)
{
    if (!bzm_serial_is_initialized()) {
        bzm_status_t status = bzm_port_serial_init();
        if (status != BZM_OK) return status;
    }
    bzm_status_t status = bzm_port_serial_set_baud(baud);
    return status == BZM_OK ? bzm_serial_clear_rx() : status;
}

static pthread_mutex_t transport_lock = PTHREAD_MUTEX_INITIALIZER;
static int16_t transport_read(void *context, uint8_t *data, uint16_t size, uint16_t timeout_ms)
{
    (void)context;
    return bzm_serial_read(data, size, timeout_ms);
}
static int transport_write(void *context, const uint8_t *data, size_t size)
{
    (void)context;
    if (data == NULL) return -1;
    return bzm_serial_write(data, size);
}
static bool transport_wait_tx(void *context, uint32_t timeout_ms)
{
    (void)context;
    return bzm_port_serial_wait_tx_done(timeout_ms) == BZM_OK;
}
static void transport_clear_rx(void *context)
{
    (void)context;
    (void)bzm_serial_clear_rx();
}
static uint64_t transport_now_us(void *context)
{
    (void)context;
    return (uint64_t)bzm_now_us();
}
static void transport_lock_io(void *context)
{
    (void)context;
    pthread_mutex_lock(&transport_lock);
}
static void transport_unlock_io(void *context)
{
    (void)context;
    pthread_mutex_unlock(&transport_lock);
}
const bzm_serial_ops_t bzm_platform_serial_ops = {
    .read = transport_read,
    .write = transport_write,
    .wait_tx = transport_wait_tx,
    .clear_rx = transport_clear_rx,
    .now_us = transport_now_us,
    .lock = transport_lock_io,
    .unlock = transport_unlock_io,
};
