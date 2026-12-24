idf_component_register(SRCS "softap_main.c" "uart_bridge.c" "uart_frame.c" "ap_config.c" "ota_web.c"
                       PRIV_REQUIRES app_update esp_app_format esp_driver_uart esp_event esp_http_server
                                     esp_hw_support esp_netif esp_wifi lwip nvs_flash
                       INCLUDE_DIRS "")
