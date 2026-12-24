/**
 **************************************************************************************************
 *@file               :   uart_bridge.c
 *@brief              :   Bridge UART frames to independent TCP business and log clients.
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
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "ap_config.h"
#include "uart_bridge.h"
#include "uart_frame.h"
/* define ---------------------------------------------------------------------------------------*/

#define BRIDGE_UART_PORT UART_NUM_1
#define BRIDGE_UART_RX_PIN (6)
#define BRIDGE_UART_TX_PIN (7)
#define BRIDGE_UART_BAUD_RATE (1000000U) // 230400
#define BRIDGE_UART_RX_RING_SIZE (4096)
#define BRIDGE_UART_TX_RING_SIZE (1024)
#define BRIDGE_BUFFER_SIZE (256U)
#define BRIDGE_UART_READ_TIMEOUT_MS (10U)
#define BRIDGE_UART_FRAME_IDLE_MS (150U)
#define BRIDGE_TCP_SEND_TIMEOUT_US (200000)
#define BRIDGE_NO_CLIENT (-1)
#define BRIDGE_LOG_QUEUE_SIZE (4096U)
#define BRIDGE_LOG_SEND_CHUNK (1024U)

/* typedef --------------------------------------------------------------------------------------*/

typedef struct BRIDGE_CLIENTS_T {
    int      business_socket;
    int      log_socket;
    uint64_t business_since;
    uint64_t log_since;
    size_t   log_head;
    size_t   log_size;
    uint8_t  log_queue[BRIDGE_LOG_QUEUE_SIZE];
} bridge_clients_t;

/* variables ------------------------------------------------------------------------------------*/

static const char *const p_tag = "uart_bridge";
static uart_frame_rx_t   s_uart_rx;
static TickType_t        s_last_rx;
static bridge_clients_t  s_clients = {.business_socket = BRIDGE_NO_CLIENT,
                                      .log_socket      = BRIDGE_NO_CLIENT};

/* private functions ----------------------------------------------------------------------------*/

static esp_err_t send_uart_frame(uint8_t type, const uint8_t *p_payload, size_t size) {
    /* Only the application task sends frames; keep the large buffer off its stack. */
    static uint8_t s_frame[UART_FRAME_MAX_SIZE];
    size_t         frame_size = uart_frame_encode(type, p_payload, size, s_frame, sizeof(s_frame));
    if (0U == frame_size) {
        return ESP_ERR_INVALID_ARG;
    }

    /* The application task owns UART TX, and each write queues one complete frame. */
    int written = uart_write_bytes(BRIDGE_UART_PORT, s_frame, frame_size);
    return written >= 0 && (size_t)written == frame_size ? ESP_OK : ESP_FAIL;
}

static esp_err_t reply_to_mcu(const char *p_message) {
    ESP_RETURN_ON_ERROR(uart_bridge_notify(p_message), p_tag, "UART1 configuration response");
    return uart_wait_tx_done(BRIDGE_UART_PORT, pdMS_TO_TICKS(100U));
}

static void handle_control(const uint8_t *p_payload, size_t size) {
    while (0U != size && ('\r' == p_payload[size - 1U] || '\n' == p_payload[size - 1U])) {
        --size;
    }

    char command[AP_CONFIG_COMMAND_SIZE] = {0};
    if (0U != size && size < sizeof(command) && NULL == memchr(p_payload, '\0', size) &&
        NULL == memchr(p_payload, '\r', size) && NULL == memchr(p_payload, '\n', size)) {
        memcpy(command, p_payload, size);
        if (0 == strcmp(command, "AT+VER?")) {
            char response[sizeof("+VER:\r\nOK\r\n") + sizeof(esp_app_get_description()->version)] =
                {0};
            int length = snprintf(response, sizeof(response), "+VER:%s\r\nOK\r\n",
                                  esp_app_get_description()->version);
            if (length > 0 && (size_t)length < sizeof(response)) {
                ESP_ERROR_CHECK_WITHOUT_ABORT(reply_to_mcu(response));
                return;
            }
        }
        if (ap_config_handle_command(command, reply_to_mcu)) {
            return;
        }
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(reply_to_mcu("ERROR:BAD_COMMAND_OR_ARGUMENT\r\n"));
}

static bool would_block(void) {
    return EAGAIN == errno || EWOULDBLOCK == errno;
}

static void close_business(bridge_clients_t *p_clients) {
    if (p_clients->business_socket < 0) {
        return;
    }
    close(p_clients->business_socket);
    p_clients->business_socket = BRIDGE_NO_CLIENT;
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_bridge_notify("+ESP:DISCONNECTED\r\n"));
    ESP_LOGI(p_tag, "TCP business client disconnected");
}

static void close_log(bridge_clients_t *p_clients) {
    close(p_clients->log_socket);
    p_clients->log_socket = BRIDGE_NO_CLIENT;
    p_clients->log_head   = 0U;
    p_clients->log_size   = 0U;
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_bridge_notify("+ESP:LOG_DISCONNECTED\r\n"));
    ESP_LOGI(p_tag, "TCP log client disconnected");
}

static void enqueue_log(bridge_clients_t *p_clients, const uint8_t *p_payload, size_t size) {
    if (size > sizeof(p_clients->log_queue) - p_clients->log_size) {
        return;
    }

    /* Keep already queued bytes in order and drop the entire incoming payload on overflow. */
    size_t tail  = (p_clients->log_head + p_clients->log_size) % sizeof(p_clients->log_queue);
    size_t first = sizeof(p_clients->log_queue) - tail;
    if (first > size) {
        first = size;
    }
    memcpy(&p_clients->log_queue[tail], p_payload, first);
    memcpy(p_clients->log_queue, p_payload + first, size - first);
    p_clients->log_size += size;
}

static bool receive_uart_frame(
    uint8_t type, const uint8_t *p_payload, size_t size, uint64_t frame_offset, void *p_context) {
    bridge_clients_t *p_clients = p_context;
    if (NULL == p_clients || NULL == p_payload) {
        return false;
    }
    if (UART_FRAME_TYPE_CONTROL == type) {
        handle_control(p_payload, size);
        return true;
    }
    if (UART_FRAME_TYPE_LOG == type) {
        if (p_clients->log_socket >= 0 && frame_offset >= p_clients->log_since) {
            enqueue_log(p_clients, p_payload, size);
        }
        return true;
    }
    if (UART_FRAME_TYPE_BUSINESS != type || p_clients->business_socket < 0 ||
        frame_offset < p_clients->business_since) {
        return true;
    }

    size_t offset = 0U;
    while (offset < size) {
        ssize_t sent = send(p_clients->business_socket, &p_payload[offset], size - offset, 0);
        if (sent <= 0) {
            ESP_LOGW(p_tag, "TCP business send failed, errno=%d", errno);
            close_business(p_clients);
            break;
        }
        offset += (size_t)sent;
    }
    return true;
}

static int read_uart(bridge_clients_t *p_clients, size_t limit, TickType_t timeout) {
    uint8_t      input[BRIDGE_BUFFER_SIZE] = {0};
    const size_t capacity                  = limit < sizeof(input) ? limit : sizeof(input);

    /* Wait for at most one byte, then drain without delaying a complete short frame. */
    const size_t first_read = (0U == timeout || 0U == capacity) ? capacity : 1U;
    int          read_size  = uart_read_bytes(BRIDGE_UART_PORT, input, first_read, timeout);
    if (0U != timeout && read_size > 0 && (size_t)read_size < capacity) {
        const size_t used = (size_t)read_size;
        const int    more = uart_read_bytes(BRIDGE_UART_PORT, &input[used], capacity - used, 0U);
        read_size         = (more < 0) ? more : read_size + more;
    }
    if (read_size < 0) {
        ESP_LOGE(p_tag, "UART1 read failed");
        return read_size;
    }

    TickType_t now = xTaskGetTickCount();
    if (0 == read_size) {
        if (0U != s_uart_rx.size && now - s_last_rx >= pdMS_TO_TICKS(BRIDGE_UART_FRAME_IDLE_MS) &&
            !uart_frame_expire(&s_uart_rx, receive_uart_frame, p_clients)) {
            return -1;
        }
        return 0;
    }

    s_last_rx = now;
    if (!uart_frame_feed(&s_uart_rx, input, (size_t)read_size, receive_uart_frame, p_clients)) {
        return -1;
    }
    return read_size;
}

static esp_err_t drain_uart_before_connect(bridge_clients_t *p_clients) {
    size_t pending = 0U;
    ESP_RETURN_ON_ERROR(uart_get_buffered_data_len(BRIDGE_UART_PORT, &pending), p_tag,
                        "Read UART1 backlog size");
    while (0U != pending) {
        int read_size = read_uart(p_clients, pending, 0U);
        if (read_size < 0) {
            return ESP_FAIL;
        }
        if (0 == read_size) {
            break;
        }
        pending -= (size_t)read_size;
    }
    return ESP_OK;
}

static void configure_keepalive(int client_socket) {
    const int keepalive        = 1;
    const int idle_seconds     = 5;
    const int interval_seconds = 3;
    const int probe_count      = 3;
    if (setsockopt(client_socket, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) < 0 ||
        setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPIDLE, &idle_seconds, sizeof(idle_seconds)) <
            0 ||
        setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPINTVL, &interval_seconds,
                   sizeof(interval_seconds)) < 0 ||
        setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPCNT, &probe_count, sizeof(probe_count)) <
            0) {
        ESP_LOGW(p_tag, "Could not configure TCP keepalive, errno=%d", errno);
    }
}

static void accept_client(int listener, bool is_log, bridge_clients_t *p_clients) {
    if (listener < 0 || (is_log ? p_clients->log_socket : p_clients->business_socket) >= 0) {
        return;
    }

    int client_socket = accept(listener, NULL, NULL);
    if (client_socket < 0) {
        if (!would_block()) {
            ESP_LOGW(p_tag, "TCP accept failed, errno=%d", errno);
        }
        return;
    }

    if (is_log) {
        /* Drop unsent logs on close instead of waiting on a slow peer or a FIN allocation. */
        const struct linger linger = {.l_onoff = 1, .l_linger = 0};
        if (setsockopt(client_socket, SOL_SOCKET, SO_LINGER, &linger, sizeof(linger)) < 0) {
            ESP_LOGW(p_tag, "Could not set log socket linger, errno=%d", errno);
            close(client_socket);
            return;
        }
    } else {
        const struct timeval timeout = {.tv_sec = 0, .tv_usec = BRIDGE_TCP_SEND_TIMEOUT_US};
        if (setsockopt(client_socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
            ESP_LOGW(p_tag, "Could not set business send timeout, errno=%d", errno);
            close(client_socket);
            return;
        }
    }
    configure_keepalive(client_socket);

    if (ESP_OK != drain_uart_before_connect(p_clients)) {
        close(client_socket);
        return;
    }

    esp_err_t status = uart_bridge_notify(is_log ? "+ESP:LOG_CONNECTED\r\n" : "+ESP:CONNECTED\r\n");
    if (ESP_OK != status) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(status);
        close(client_socket);
        return;
    }

    /* An in-flight frame is still usable by the other port, but belongs to the old session here. */
    if (is_log) {
        p_clients->log_since  = s_uart_rx.next_offset;
        p_clients->log_socket = client_socket;
        ESP_LOGI(p_tag, "TCP log client connected");
    } else {
        p_clients->business_since  = s_uart_rx.next_offset;
        p_clients->business_socket = client_socket;
        ESP_LOGI(p_tag, "TCP business client connected");
    }
}

static void poll_business(bridge_clients_t *p_clients) {
    if (p_clients->business_socket < 0) {
        return;
    }

    /* One TCP read fits one frame. Repeated reads preserve the original byte stream. */
    static uint8_t s_buffer[UART_FRAME_MAX_PAYLOAD]; /* Owned by the bridge task. */
    ssize_t size = recv(p_clients->business_socket, s_buffer, sizeof(s_buffer), MSG_DONTWAIT);
    if (size < 0 && would_block()) {
        return;
    }
    if (size <= 0) {
        close_business(p_clients);
        return;
    }
    esp_err_t status = send_uart_frame(UART_FRAME_TYPE_BUSINESS, s_buffer, (size_t)size);
    if (ESP_OK != status) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(status);
        close_business(p_clients);
    }
}

static void poll_log(bridge_clients_t *p_clients) {
    if (p_clients->log_socket < 0) {
        return;
    }

    /* Read only to detect a closed connection. Any inbound bytes are discarded. */
    uint8_t ignored[64];
    ssize_t received = recv(p_clients->log_socket, ignored, sizeof(ignored), MSG_DONTWAIT);
    if (0 == received || (received < 0 && !would_block())) {
        close_log(p_clients);
        return;
    }
    if (0U == p_clients->log_size) {
        return;
    }

    size_t size = sizeof(p_clients->log_queue) - p_clients->log_head;
    if (size > p_clients->log_size) {
        size = p_clients->log_size;
    }
    if (size > BRIDGE_LOG_SEND_CHUNK) {
        size = BRIDGE_LOG_SEND_CHUNK;
    }
    ssize_t sent = send(p_clients->log_socket, &p_clients->log_queue[p_clients->log_head], size,
                        MSG_DONTWAIT);
    if (sent < 0 && (would_block() || ENOBUFS == errno || ENOMEM == errno)) {
        return;
    }
    if (sent <= 0) {
        close_log(p_clients);
        return;
    }
    p_clients->log_head = (p_clients->log_head + (size_t)sent) % sizeof(p_clients->log_queue);
    p_clients->log_size -= (size_t)sent;
}

/* exported functions ---------------------------------------------------------------------------*/

esp_err_t uart_bridge_start(void) {
    const uart_config_t config = {
        .baud_rate  = BRIDGE_UART_BAUD_RATE,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(uart_param_config(BRIDGE_UART_PORT, &config), p_tag, "UART1 config");
    ESP_RETURN_ON_ERROR(uart_set_pin(BRIDGE_UART_PORT, BRIDGE_UART_TX_PIN, BRIDGE_UART_RX_PIN,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        p_tag, "UART1 pins");
    ESP_RETURN_ON_ERROR(uart_driver_install(BRIDGE_UART_PORT, BRIDGE_UART_RX_RING_SIZE,
                                            BRIDGE_UART_TX_RING_SIZE, 0, NULL, 0),
                        p_tag, "UART1 driver");
    ESP_LOGI(p_tag, "UART1 ready, RX=GPIO%d TX=GPIO%d %d 8N1", BRIDGE_UART_RX_PIN,
             BRIDGE_UART_TX_PIN, BRIDGE_UART_BAUD_RATE);
    return ESP_OK;
}

esp_err_t uart_bridge_notify(const char *p_message) {
    if (NULL == p_message) {
        return ESP_ERR_INVALID_ARG;
    }

    return send_uart_frame(UART_FRAME_TYPE_CONTROL, (const uint8_t *)p_message, strlen(p_message));
}

void uart_bridge_poll_commands(void) {
    if (read_uart(&s_clients, BRIDGE_BUFFER_SIZE, pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS)) < 0) {
        vTaskDelay(pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS));
    }
}

void uart_bridge_run(int business_listener, int log_listener) {
    for (;;) {
        poll_business(&s_clients);
        poll_log(&s_clients);
        accept_client(business_listener, false, &s_clients);
        accept_client(log_listener, true, &s_clients);
        if (read_uart(&s_clients, BRIDGE_BUFFER_SIZE, pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS)) <
            0) {
            close_business(&s_clients);
            vTaskDelay(pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS));
        }
    }
}

/* end of file ----------------------------------------------------------------------------------*/
