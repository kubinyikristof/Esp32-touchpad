#include <stdint.h>

#include "cJSON.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#define AP_NAME "Touchpad-Probe"
#define AP_PASSWORD "touchpad-s3"
#define READ_PERIOD_MS 5
#define WINDOW_MS 500
#define ADC_ATTENUATION ADC_ATTEN_DB_12

static const char *TAG = "touchpad_probe";

typedef struct {
    int wire;
    int gpio;
    adc_unit_t unit;
    adc_channel_t channel;
    adc_cali_handle_t calibration;
} probe_t;

// These are numbered wire labels, with no assumed electrical functions.
static probe_t probes[] = {
    {.wire = 1,  .gpio = 1},
    {.wire = 2,  .gpio = 2},
    {.wire = 3,  .gpio = 8},
    {.wire = 4,  .gpio = 4},
    {.wire = 5,  .gpio = 5},
    {.wire = 6,  .gpio = 6},
    {.wire = 7,  .gpio = 7},
    {.wire = 9,  .gpio = 9},
    {.wire = 10, .gpio = 10},
    {.wire = 11, .gpio = 11},
    {.wire = 12, .gpio = 12},
};
enum { PROBE_COUNT = sizeof(probes) / sizeof(probes[0]) };

typedef struct {
    int last;
    int low;
    int high;
    unsigned samples;
    unsigned errors;
    unsigned clipped;
} readings_t;

typedef struct {
    uint32_t sequence;
    int64_t time_ms;
    readings_t channels[PROBE_COUNT];
} window_t;

static adc_oneshot_unit_handle_t adc_units[2];
static portMUX_TYPE snapshot_lock = portMUX_INITIALIZER_UNLOCKED;
static window_t latest_window;

static void init_adc(void)
{
    const adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTENUATION,
        .bitwidth = ADC_BITWIDTH_12,
    };
    for (size_t i = 0; i < PROBE_COUNT; ++i) {
        probe_t *probe = &probes[i];
        ESP_ERROR_CHECK(adc_oneshot_io_to_channel(probe->gpio, &probe->unit, &probe->channel));
        if (!adc_units[probe->unit]) {
            adc_oneshot_unit_init_cfg_t unit_config = {.unit_id = probe->unit};
            ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_config, &adc_units[probe->unit]));
        }
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_units[probe->unit], probe->channel, &channel_config));

        const adc_cali_curve_fitting_config_t calibration_config = {
            .unit_id = probe->unit,
            .chan = probe->channel,
            .atten = ADC_ATTENUATION,
            .bitwidth = ADC_BITWIDTH_12,
        };
        esp_err_t err = adc_cali_create_scheme_curve_fitting(&calibration_config, &probe->calibration);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "GPIO%d calibration unavailable (%s). Raw readings are still available.",
                     probe->gpio, esp_err_to_name(err));
        }
    }
}

static void sample_task(void *arg)
{
    window_t current = {0};
    TickType_t next_tick = xTaskGetTickCount();
    int64_t window_started = esp_timer_get_time();

    for (;;) {
        for (size_t i = 0; i < PROBE_COUNT; ++i) {
            const probe_t *probe = &probes[i];
            readings_t *reading = &current.channels[i];
            int raw;
            esp_err_t err = adc_oneshot_read(adc_units[probe->unit], probe->channel, &raw);
            if (err != ESP_OK) {
                ++reading->errors;
                continue;
            }
            if (reading->samples == 0 || raw < reading->low) {
                reading->low = raw;
            }
            if (reading->samples == 0 || raw > reading->high) {
                reading->high = raw;
            }
            reading->last = raw;
            ++reading->samples;
            if (raw >= 4070) {
                ++reading->clipped;
            }
        }

        const int64_t now = esp_timer_get_time();
        if (now - window_started >= WINDOW_MS * 1000) {
            ++current.sequence;
            current.time_ms = now / 1000;
            portENTER_CRITICAL(&snapshot_lock);
            latest_window = current;
            portEXIT_CRITICAL(&snapshot_lock);

            for (size_t i = 0; i < PROBE_COUNT; ++i) {
                current.channels[i] = (readings_t){0};
            }
            window_started = now;
        }
        xTaskDelayUntil(&next_tick, pdMS_TO_TICKS(READ_PERIOD_MS));
    }
}

static void add_millivolts(cJSON *row, const char *name, const probe_t *probe, int raw)
{
    int mv;
    if (probe->calibration && adc_cali_raw_to_voltage(probe->calibration, raw, &mv) == ESP_OK) {
        cJSON_AddNumberToObject(row, name, mv);
    }
}

static esp_err_t readings_handler(httpd_req_t *req)
{
    window_t snapshot;
    portENTER_CRITICAL(&snapshot_lock);
    snapshot = latest_window;
    portEXIT_CRITICAL(&snapshot_lock);

    cJSON *body = cJSON_CreateObject();
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not allocate readings");
    }
    cJSON_AddNumberToObject(body, "sequence", snapshot.sequence);
    cJSON_AddNumberToObject(body, "time_ms", snapshot.time_ms);
    cJSON *channels = cJSON_AddArrayToObject(body, "channels");
    if (!channels) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not allocate channels");
    }

    for (size_t i = 0; i < PROBE_COUNT; ++i) {
        const probe_t *probe = &probes[i];
        const readings_t *reading = &snapshot.channels[i];
        cJSON *row = cJSON_CreateObject();
        if (!row) {
            cJSON_Delete(body);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not allocate a channel");
        }
        cJSON_AddItemToArray(channels, row);
        cJSON_AddNumberToObject(row, "wire", probe->wire);
        cJSON_AddNumberToObject(row, "gpio", probe->gpio);
        cJSON_AddNumberToObject(row, "samples", reading->samples);
        cJSON_AddNumberToObject(row, "errors", reading->errors);
        cJSON_AddNumberToObject(row, "clipped", reading->clipped);
        if (reading->samples > 0) {
            cJSON_AddNumberToObject(row, "raw", reading->last);
            cJSON_AddNumberToObject(row, "raw_low", reading->low);
            cJSON_AddNumberToObject(row, "raw_high", reading->high);
            add_millivolts(row, "mv", probe, reading->last);
            add_millivolts(row, "mv_low", probe, reading->low);
            add_millivolts(row, "mv_high", probe, reading->high);
        }
    }

    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not encode readings");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t result = httpd_resp_sendstr(req, json);
    cJSON_free(json);
    return result;
}

static esp_err_t dashboard_handler(httpd_req_t *req)
{
    extern const char index_html_start[] asm("_binary_index_html_start");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, index_html_start);
}

static void start_access_point(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(ap ? ESP_OK : ESP_FAIL);

    wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    const wifi_config_t wifi_config = {
        .ap = {
            .ssid = AP_NAME,
            .ssid_len = sizeof(AP_NAME) - 1,
            .password = AP_PASSWORD,
            .channel = 1,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .max_connection = 2,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t info;
    ESP_ERROR_CHECK(esp_netif_get_ip_info(ap, &info));
    ESP_LOGI(TAG, "Connect to %s and open http://" IPSTR, AP_NAME, IP2STR(&info.ip));
}

static void start_http_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &config));

    const httpd_uri_t dashboard = {.uri = "/", .method = HTTP_GET, .handler = dashboard_handler};
    const httpd_uri_t readings = {.uri = "/api/readings", .method = HTTP_GET, .handler = readings_handler};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &dashboard));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &readings));
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    init_adc();
    start_access_point();
    ESP_ERROR_CHECK(xTaskCreate(sample_task, "adc_sample", 3072, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_FAIL);
    start_http_server();
}
