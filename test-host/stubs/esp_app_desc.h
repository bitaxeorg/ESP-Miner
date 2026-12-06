#ifndef ESP_APP_DESC_H_STUB
#define ESP_APP_DESC_H_STUB

typedef struct {
    const char *version;
} esp_app_desc_t;

static inline const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t desc = { .version = "v0.0.0-fuzz" };
    return &desc;
}

#endif
