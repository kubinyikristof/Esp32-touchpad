idf_component_register(
    SRCS "main.c"
    EMBED_TXTFILES "index.html"
    PRIV_REQUIRES esp_adc esp_event esp_http_server esp_netif esp_timer esp_wifi json nvs_flash
)
