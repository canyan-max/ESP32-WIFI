/**
 **************************************************************************************************
 *@file               :   softap_main.c
 *@brief              :   Start a Wi-Fi access point and serve the UART bridge over TCP.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "ap_config.h"
#include "uart_bridge.h"
/* define   -------------------------------------------------------------------------------------*/

#define SOFTAP_CHANNEL (1U)
#define SOFTAP_MAX_CONNECTIONS (4U)
#define SOFTAP_START_POLL_MS (20U)
#define SOFTAP_START_TIMEOUT_MS (2000U)
#define TCP_BRIDGE_PORT (8080U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

static const char *const p_tag = "softap";

/* private  functions  --------------------------------------------------------------------------*/

static void report_error(const char *p_stage, esp_err_t status) {
    if (NULL == p_stage) {
        return;
    }

    const char *p_error = esp_err_to_name(status);
    ESP_LOGE(p_tag, "%s: %s", p_stage, p_error);
    char message[96] = {0};
    int  length      = snprintf(message, sizeof(message), "+ESP:ERROR,%s,%s\r\n", p_stage, p_error);
    if (length > 0 && (size_t)length < sizeof(message)) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(uart_bridge_notify(message));
    }
}

static esp_err_t start_softap(const ap_config_t *p_config, esp_netif_ip_info_t *p_ip_info) {
    if (NULL == p_config || NULL == p_ip_info) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(esp_netif_init(), p_tag, "Network interface init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), p_tag, "Event loop init");

    esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_WIFI_AP();
    esp_netif_t       *p_ap_netif   = esp_netif_new(&netif_config);
    if (NULL == p_ap_netif) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_netif_attach_wifi_ap(p_ap_netif), p_tag, "Attach AP interface");
    ESP_RETURN_ON_ERROR(esp_wifi_set_default_wifi_ap_handlers(), p_tag, "AP event handlers");

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_config), p_tag, "Wi-Fi init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), p_tag, "Wi-Fi storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), p_tag, "Wi-Fi AP mode");

    wifi_config_t config = {
        .ap =
            {
                .channel        = SOFTAP_CHANNEL,
                .authmode       = WIFI_AUTH_WPA2_PSK,
                .max_connection = SOFTAP_MAX_CONNECTIONS,
            },
    };
    size_t ssid_length = strnlen(p_config->ssid, sizeof(p_config->ssid));
    if (0U == ssid_length || ssid_length > sizeof(config.ap.ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(config.ap.ssid, p_config->ssid, ssid_length);
    config.ap.ssid_len = (uint8_t)ssid_length;
    memcpy(config.ap.password, p_config->password, sizeof(p_config->password));
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), p_tag, "Wi-Fi AP configuration");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), p_tag, "Wi-Fi start");

    for (unsigned elapsed_ms = 0U; elapsed_ms < SOFTAP_START_TIMEOUT_MS;
         elapsed_ms += SOFTAP_START_POLL_MS) {
        if (esp_netif_is_netif_up(p_ap_netif)) {
            return esp_netif_get_ip_info(p_ap_netif, p_ip_info);
        }
        vTaskDelay(pdMS_TO_TICKS(SOFTAP_START_POLL_MS));
    }
    return ESP_ERR_TIMEOUT;
}

static void run_tcp_bridge(uint32_t ap_address) {
    struct sockaddr_in server_address = {
        .sin_family      = AF_INET,
        .sin_port        = htons(TCP_BRIDGE_PORT),
        .sin_addr.s_addr = ap_address,
    };
    int server_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_socket < 0) {
        ESP_LOGE(p_tag, "TCP socket creation failed, errno=%d", errno);
        report_error("TCP_SOCKET", ESP_FAIL);
        return;
    }

    if (bind(server_socket, (const struct sockaddr *)&server_address, sizeof(server_address)) < 0 ||
        listen(server_socket, 1) < 0) {
        ESP_LOGE(p_tag, "Could not listen on TCP port %u, errno=%d", TCP_BRIDGE_PORT, errno);
        close(server_socket);
        report_error("TCP_LISTEN", ESP_FAIL);
        return;
    }

    ESP_LOGI(p_tag, "UART bridge listening on TCP port %u", TCP_BRIDGE_PORT);
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_bridge_notify("+ESP:READY\r\n"));
    for (;;) {
        fd_set pending;
        FD_ZERO(&pending);
        FD_SET(server_socket, &pending);
        struct timeval timeout = {0};
        int            ready   = select(server_socket + 1, &pending, NULL, NULL, &timeout);
        if (ready < 0) {
            ESP_LOGE(p_tag, "TCP listener poll failed, errno=%d", errno);
            report_error("TCP_ACCEPT", ESP_FAIL);
            break;
        }
        if (0 == ready) {
            uart_bridge_poll_commands();
            continue;
        }

        int client_socket = accept(server_socket, NULL, NULL);
        if (client_socket < 0) {
            ESP_LOGE(p_tag, "TCP accept failed, errno=%d", errno);
            report_error("TCP_ACCEPT", ESP_FAIL);
            break;
        }

        /* Release the single client slot if a phone leaves Wi-Fi without closing TCP. */
        const int keepalive        = 1;
        const int idle_seconds     = 5;
        const int interval_seconds = 3;
        const int probe_count      = 3;
        if (setsockopt(client_socket, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) <
                0 ||
            setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPIDLE, &idle_seconds,
                       sizeof(idle_seconds)) < 0 ||
            setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPINTVL, &interval_seconds,
                       sizeof(interval_seconds)) < 0 ||
            setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPCNT, &probe_count, sizeof(probe_count)) <
                0) {
            ESP_LOGW(p_tag, "Could not configure TCP keepalive, errno=%d", errno);
        }

        ESP_LOGI(p_tag, "TCP client connected");
        uart_bridge_run(client_socket);
        close(client_socket);
        ESP_LOGI(p_tag, "TCP client disconnected");
    }

    close(server_socket);
}

static void start_network(void) {
    esp_err_t status = nvs_flash_init();
    if (ESP_OK != status) {
        report_error("NVS", status);
        return;
    }

    ap_config_t ap_config = {0};
    status                = ap_config_load(&ap_config);
    if (ESP_OK != status) {
        report_error("AP_CONFIG", status);
        return;
    }

    esp_netif_ip_info_t ip_info = {0};
    status                      = start_softap(&ap_config, &ip_info);
    if (ESP_OK != status) {
        report_error("WIFI", status);
        return;
    }

    ESP_LOGI(p_tag, "Wi-Fi AP '%s' ready at " IPSTR, ap_config.ssid, IP2STR(&ip_info.ip));
    run_tcp_bridge(ip_info.ip.addr);
}

/* exported functions ---------------------------------------------------------------------------*/

void app_main(void) {
    esp_err_t status = uart_bridge_start();
    if (ESP_OK != status) {
        ESP_LOGE(p_tag, "Cannot start UART1: %s", esp_err_to_name(status));
        return;
    }

    start_network();
    /* Keep configuration available on UART1 if the network cannot start. */
    for (;;) {
        uart_bridge_poll_commands();
    }
}

/* end of file ----------------------------------------------------------------------------------*/
