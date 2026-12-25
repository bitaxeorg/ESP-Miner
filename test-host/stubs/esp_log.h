#ifndef ESP_LOG_H_STUB
#define ESP_LOG_H_STUB

static inline void fuzz_log_sink(const char *tag, const char *fmt, ...)
{
    (void)tag;
    (void)fmt;
}

#define ESP_LOGE(tag, fmt, ...) fuzz_log_sink((tag), (fmt), ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) fuzz_log_sink((tag), (fmt), ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) fuzz_log_sink((tag), (fmt), ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) fuzz_log_sink((tag), (fmt), ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) fuzz_log_sink((tag), (fmt), ##__VA_ARGS__)
#define ESP_LOG_BUFFER_HEX(tag, buf, len) ((void)(tag), (void)(buf), (void)(len))
#define ESP_LOG_BUFFER_HEXDUMP(tag, buf, len, level) ((void)(tag), (void)(buf), (void)(len), (void)(level))

#endif
