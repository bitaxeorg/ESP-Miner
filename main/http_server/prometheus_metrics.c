#include "prometheus_metrics.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include "connect.h"
#include "global_state.h"
#include "nvs_config.h"
#include "pool.h"
#include "prometheus_format.h"
#include "tasks/stratum_task.h"

typedef struct {
    httpd_req_t *req;
    esp_err_t error;
} MetricsWriter;

static void write_chunk(MetricsWriter *writer, const char *format, ...)
{
    if (writer->error != ESP_OK) {
        return;
    }

    char buf[640];
    va_list args;
    va_start(args, format);
    int len = vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    if (len < 0 || (size_t)len >= sizeof(buf)) {
        writer->error = ESP_FAIL;
        return;
    }
    writer->error = httpd_resp_send_chunk(writer->req, buf, len);
}

static void write_metadata(MetricsWriter *writer, const char *name, const char *help, const char *type)
{
    write_chunk(writer, "# HELP %s %s\n# TYPE %s %s\n", name, help, name, type);
}

static void write_sample(MetricsWriter *writer, const char *name, const char *labels, double value)
{
    if (!isfinite(value)) {
        write_chunk(writer, "%s%s %s\n", name, labels ? labels : "",
                    isnan(value) ? "NaN" : (value < 0 ? "-Inf" : "+Inf"));
        return;
    }
    write_chunk(writer, "%s%s %.17g\n", name, labels ? labels : "", value);
}

static void write_metric(MetricsWriter *writer, const char *name, const char *help,
                         const char *type, const char *labels, double value)
{
    write_metadata(writer, name, help, type);
    write_sample(writer, name, labels, value);
}

static const char *prometheus_reset_reason_string(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_UNKNOWN:    return "unknown";
        case ESP_RST_POWERON:    return "power_on";
        case ESP_RST_EXT:        return "external";
        case ESP_RST_SW:         return "software";
        case ESP_RST_PANIC:      return "panic";
        case ESP_RST_INT_WDT:    return "interrupt_watchdog";
        case ESP_RST_TASK_WDT:   return "task_watchdog";
        case ESP_RST_WDT:        return "watchdog";
        case ESP_RST_DEEPSLEEP:  return "deep_sleep";
        case ESP_RST_BROWNOUT:   return "brownout";
        case ESP_RST_SDIO:       return "sdio";
        case ESP_RST_USB:        return "usb";
        case ESP_RST_JTAG:       return "jtag";
        case ESP_RST_EFUSE:      return "efuse";
        case ESP_RST_PWR_GLITCH: return "power_glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
        default:                 return "other";
    }
}

esp_err_t GET_system_metrics(httpd_req_t *req)
{
    GlobalState *state = httpd_get_global_user_ctx(req->handle);
    if (!state) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "System state unavailable");
    }

    MetricsWriter writer = {
        .req = req,
        .error = httpd_resp_set_type(req, "text/plain; version=0.0.4; charset=utf-8"),
    };
    char label_buf[512];

    const SystemModule *sys = &state->SYSTEM_MODULE;
    const PowerManagementModule *pm = &state->POWER_MANAGEMENT_MODULE;
    const HashrateMonitorModule *hm = &state->HASHRATE_MONITOR_MODULE;
    const DeviceConfig *cfg = &state->DEVICE_CONFIG;

    char safe_hostname[64];
    char *hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    prometheus_copy_sanitized_ascii(safe_hostname, sizeof(safe_hostname), hostname);
    free(hostname);

    // Format label list with escaping
    const char *keys[] = {"hostname", "firmware", "axeos", "idf", "device_model", "asic_model", "board"};
    const char *values[] = {
        safe_hostname,
        sys->version ? sys->version : "",
        sys->axeOSVersion ? sys->axeOSVersion : "",
        esp_get_idf_version(),
        cfg->family.name ? cfg->family.name : "",
        cfg->family.asic.name ? cfg->family.asic.name : "",
        cfg->board_version ? cfg->board_version : ""
    };
    prometheus_format_labels(label_buf, sizeof(label_buf), keys, values, 7);
    write_metric(&writer, "espminer_build_info", "Build and device info", "gauge", label_buf, 1);
    double uptime = esp_timer_get_time() / 1000000.0;
    write_metric(&writer, "espminer_uptime_seconds", "Device uptime in seconds", "gauge", NULL, uptime);

    write_metric(&writer, "espminer_heap_free_bytes", "Free heap in bytes", "gauge", NULL, esp_get_free_heap_size());
    write_metric(&writer, "espminer_heap_min_free_bytes", "Minimum free heap in bytes", "gauge", NULL, esp_get_minimum_free_heap_size());
    write_metric(&writer, "espminer_heap_free_internal_bytes", "Free internal heap in bytes", "gauge", NULL, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    write_metric(&writer, "espminer_heap_free_spiram_bytes", "Free SPIRAM heap in bytes", "gauge", NULL, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    int8_t wifi_rssi = -90;
    get_wifi_current_rssi(&wifi_rssi);
    write_metric(&writer, "espminer_wifi_rssi_dbm", "WiFi RSSI in dBm", "gauge", NULL, wifi_rssi);
    write_metric(&writer, "espminer_wifi_connected", "WiFi connected state (1=connected)", "gauge", NULL, sys->is_connected ? 1 : 0);
    write_metric(&writer, "espminer_is_using_fallback_stratum", "Using fallback stratum (1=yes)", "gauge", NULL, sys->is_using_fallback ? 1 : 0);
    write_metric(&writer, "espminer_psram_available", "PSRAM available (1=yes)", "gauge", NULL, state->psram_is_available ? 1 : 0);

    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    char formatted_mac[18];
    snprintf(formatted_mac, sizeof(formatted_mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    const char *wifi_keys[] = {"ssid", "status", "mac", "ipv4", "ipv6"};
    const char *wifi_values[] = {
        sys->ssid ? sys->ssid : "",
        sys->wifi_status,
        formatted_mac,
        sys->ip_addr_str,
        sys->ipv6_addr_str
    };
    prometheus_format_labels(label_buf, sizeof(label_buf), wifi_keys, wifi_values, 5);
    write_metric(&writer, "espminer_wifi_info", "WiFi info labels", "gauge", label_buf, 1);

    // Mining and pool statistics follow the same active session as /api/system/info.
    const PoolSession *session = POOL_get_active_session(state);
    const bool pool_connected = sys->is_connected && !sys->mining_paused &&
                                !sys->hardware_fault && stratum_active_pool_has_work(state);
    write_metric(&writer, "espminer_hashrate_hashes_per_second", "Current hashrate (H/s)", "gauge", NULL, sys->current_hashrate * 1e9);
    write_metric(&writer, "espminer_hashrate_1m_hashes_per_second", "Hashrate 1m avg (H/s)", "gauge", NULL, sys->hashrate_1m * 1e9);
    write_metric(&writer, "espminer_hashrate_10m_hashes_per_second", "Hashrate 10m avg (H/s)", "gauge", NULL, sys->hashrate_10m * 1e9);
    write_metric(&writer, "espminer_hashrate_1h_hashes_per_second", "Hashrate 1h avg (H/s)", "gauge", NULL, sys->hashrate_1h * 1e9);
    write_metric(&writer, "espminer_error_percentage", "Hash error percentage", "gauge", NULL, sys->error_percentage);
    write_metric(&writer, "espminer_shares_accepted_total", "Accepted shares", "counter", NULL, session->shares_accepted);
    write_metric(&writer, "espminer_shares_rejected_total", "Rejected shares", "counter", NULL, session->shares_rejected);
    write_metric(&writer, "espminer_jobs_received_total", "Jobs received", "counter", NULL, session->work_received);
    write_metric(&writer, "espminer_best_share", "Best share difficulty", "gauge", NULL, sys->best_nonce_diff);
    write_metric(&writer, "espminer_best_session_share", "Best session share difficulty", "gauge", NULL, sys->best_session_nonce_diff);
    write_metric(&writer, "espminer_block_found_total", "Blocks found", "counter", NULL, sys->block_found);
    if (pool_connected && state->block_height > 0) {
        write_metric(&writer, "espminer_block_height", "Current block height", "gauge", NULL, state->block_height);
    }
    if (pool_connected && state->network_nonce_diff > 0) {
        write_metric(&writer, "espminer_network_difficulty", "Network difficulty", "gauge", NULL, state->network_nonce_diff);
    }
    if (pool_connected && session->pool_difficulty > 0) {
        write_metric(&writer, "espminer_pool_difficulty", "Pool difficulty", "gauge", NULL, session->pool_difficulty);
    }
    write_metric(&writer, "espminer_pool_connected", "Active pool has live work (1=yes)", "gauge", NULL, pool_connected);

    write_metric(&writer, "espminer_mining_paused", "Mining paused (1=paused)", "gauge", NULL, sys->mining_paused ? 1 : 0);

    const int rejected_reason_count = session->rejected_reason_stats_count;
    if (rejected_reason_count > 0) {
        const char *name = "espminer_shares_rejected_by_reason_total";
        write_metadata(&writer, name, "Rejected shares by reason", "counter");
        const char *reason_keys[] = {"reason"};
        for (int i = 0; i < rejected_reason_count; i++) {
            const RejectedReasonStat *stat = &session->rejected_reason_stats[i];
            const char *reason_values[] = {stat->message};
            prometheus_format_labels(label_buf, sizeof(label_buf), reason_keys, reason_values, 1);
            write_sample(&writer, name, label_buf, stat->count);
        }
    }

    // Power, fan and temperature metrics.
    const char *fan_rpm = "espminer_fan_rpm";
    write_metadata(&writer, fan_rpm, "Fan RPM", "gauge");
    write_sample(&writer, fan_rpm, "{fan=\"1\"}", pm->fan_rpm);
    if (cfg->EMC2302) {
        write_sample(&writer, fan_rpm, "{fan=\"2\"}", pm->fan2_rpm);
    }
    write_metric(&writer, "espminer_fan_speed_percent", "Fan speed percent", "gauge", NULL, pm->fan_perc);
    write_metric(&writer, "espminer_manual_fan_speed_percent", "Manual fan speed percent", "gauge", NULL,
                 nvs_config_get_u16(NVS_CONFIG_MANUAL_FAN_SPEED));

    const char *chip_temp = "espminer_chip_temp_celsius";
    write_metadata(&writer, chip_temp, "Chip temperature (C)", "gauge");
    write_sample(&writer, chip_temp, "{chip=\"1\"}", pm->chip_temp_avg);
    if (cfg->EMC2103 || cfg->TMP1075) {
        write_sample(&writer, chip_temp, "{chip=\"2\"}", pm->chip_temp2_avg);
    }
    write_metric(&writer, "espminer_vr_temp_celsius", "VRM temperature (C)", "gauge", NULL, pm->vr_temp);
    write_metric(&writer, "espminer_voltage_volts", "Voltage (V)", "gauge", NULL, pm->voltage / 1000.0);
    write_metric(&writer, "espminer_core_voltage_mv", "ASIC core voltage (configured, mV)", "gauge", NULL, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
    write_metric(&writer, "espminer_core_voltage_actual_mv", "ASIC core voltage (measured, mV)", "gauge", NULL, pm->core_voltage);
    write_metric(&writer, "espminer_frequency_hz", "Frequency (Hz)", "gauge", NULL, pm->actual_frequency * 1e6);
    write_metric(&writer, "espminer_expected_hashrate_hashes_per_second", "Expected hashrate (H/s)", "gauge", NULL, pm->expected_hashrate * 1e9);
    write_metric(&writer, "espminer_power_watts", "Power (W)", "gauge", NULL, pm->power);
    write_metric(&writer, "espminer_current_amps", "Current (A)", "gauge", NULL, pm->current / 1000.0);

    write_metric(&writer, "espminer_cpu_usage_percent", "CPU usage percent", "gauge", NULL, sys->cpu_usage);
    write_metric(&writer, "espminer_display_timeout_seconds", "Display timeout (s)", "gauge", NULL, nvs_config_get_i32(NVS_CONFIG_DISPLAY_TIMEOUT));
    write_metric(&writer, "espminer_stats_frequency_seconds", "Stats frequency (s)", "gauge", NULL, nvs_config_get_u16(NVS_CONFIG_STATISTICS_FREQUENCY));

    const char *reset_keys[] = {"reason"};
    const char *reset_values[] = {prometheus_reset_reason_string(esp_reset_reason())};
    prometheus_format_labels(label_buf, sizeof(label_buf), reset_keys, reset_values, 1);
    write_metric(&writer, "espminer_reset_reason_info", "Reset reason info", "gauge", label_buf, 1);
    const char *part_keys[] = {"partition"};
    const char *part_values[] = {esp_ota_get_running_partition()->label};
    prometheus_format_labels(label_buf, sizeof(label_buf), part_keys, part_values, 1);
    write_metric(&writer, "espminer_running_partition_info", "Running partition info", "gauge", label_buf, 1);

    // Coinbase data is optional, including for SV2 Standard jobs.
    if (pool_connected && state->coinbase.total_value_satoshis > 0) {
        write_metric(&writer, "espminer_coinbase_value_total_satoshis", "Coinbase value total (satoshis)",
                     "gauge", NULL, state->coinbase.total_value_satoshis);
        write_metric(&writer, "espminer_coinbase_value_user_satoshis", "Coinbase value user (satoshis)",
                     "gauge", NULL, state->coinbase.user_value_satoshis);

        const char *outputs = "espminer_coinbase_outputs";
        const char *output_keys[] = {"address", "output"};
        const int output_count = state->coinbase.output_count;
        if (output_count > 0) {
            write_metadata(&writer, outputs, "Coinbase output value (satoshis)", "gauge");
        }
        for (int i = 0; i < output_count && i < MAX_COINBASE_TX_OUTPUTS; i++) {
            char index[12];
            snprintf(index, sizeof(index), "%d", i);
            const char *output_values[] = {state->coinbase.outputs[i].address, index};
            prometheus_format_labels(label_buf, sizeof(label_buf), output_keys, output_values, 2);
            write_sample(&writer, outputs, label_buf, state->coinbase.outputs[i].value_satoshis);
        }
    }

    if (hm->is_initialized) {
        const char *hashrate = "espminer_asic_hashrate_hashes_per_second";
        const char *errors = "espminer_asic_errors";
        const char *domain_hashrate = "espminer_asic_domain_hashrate_hashes_per_second";
        const int asic_count = cfg->family.asic_count;
        const int hash_domains = cfg->family.asic.hash_domains;

        write_metadata(&writer, hashrate, "ASIC hashrate (H/s)", "gauge");
        for (int asic = 0; asic < asic_count; asic++) {
            snprintf(label_buf, sizeof(label_buf), "{asic=\"%d\"}", asic);
            write_sample(&writer, hashrate, label_buf, hm->total_measurement[asic].hashrate * 1e9);
        }

        write_metadata(&writer, errors, "ASIC error count", "gauge");
        for (int asic = 0; asic < asic_count; asic++) {
            snprintf(label_buf, sizeof(label_buf), "{asic=\"%d\"}", asic);
            write_sample(&writer, errors, label_buf, hm->error_measurement[asic].value);
        }

        write_metadata(&writer, domain_hashrate, "ASIC domain hashrate (H/s)", "gauge");
        for (int asic = 0; asic < asic_count; asic++) {
            for (int domain = 0; domain < hash_domains; domain++) {
                snprintf(label_buf, sizeof(label_buf), "{asic=\"%d\",domain=\"%d\"}", asic, domain);
                write_sample(&writer, domain_hashrate, label_buf, hm->domain_measurements[asic][domain].hashrate * 1e9);
            }
        }
    }

    if (writer.error != ESP_OK) {
        return writer.error;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}
