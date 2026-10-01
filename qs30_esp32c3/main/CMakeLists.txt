idf_component_register(
    SRCS
        "app_main.c"
        "app_clock.c"
        "button.c"
        "csi_presence.c"
        "display.c"
        "dns_server.c"
        "network_portal.c"
        "pcf8563.c"
        "settings.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        esp_driver_gpio
        esp_driver_i2c
        esp_event
        esp_http_server
        esp_netif
        esp_wifi
        json
        lwip
        nvs_flash
    EMBED_FILES "root.html.gz"
)
