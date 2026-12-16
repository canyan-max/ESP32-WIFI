/**
 **************************************************************************************************
 *@file               :   uart_bridge.c
 *@brief              :   Forward raw bytes between the business UART and a TCP client.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "ap_config.h"
#include "uart_bridge.h"
/* define ---------------------------------------------------------------------------------------*/

#define BRIDGE_UART_PORT UART_NUM_1
#define BRIDGE_UART_RX_PIN (6)
#define BRIDGE_UART_TX_PIN (7)
#define BRIDGE_UART_BAUD_RATE (115200)
#define BRIDGE_UART_RX_RING_SIZE (4096)
#define BRIDGE_UART_TX_RING_SIZE (1024)
#define BRIDGE_BUFFER_SIZE (256U)
#define BRIDGE_UART_READ_TIMEOUT_MS (10U)
#define BRIDGE_TCP_SEND_TIMEOUT_US (200000)
#define BRIDGE_COMMAND_IDLE_MS (150U)
#define BRIDGE_FORWARD_BUFFER_SIZE (BRIDGE_BUFFER_SIZE + AP_CONFIG_COMMAND_SIZE)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

static const char *const p_tag              = "uart_bridge";
static const char        s_command_prefix[] = AP_CONFIG_COMMAND_PREFIX;
static char              s_command[AP_CONFIG_COMMAND_SIZE];
static size_t            s_command_size;
static TickType_t        s_last_rx;
static bool              s_at_line_start = true;
static bool              s_invalid_command;
static bool              s_skip_lf;

/* private functions ----------------------------------------------------------------------------*/

static esp_err_t reply_to_mcu(const char *p_message) {
    ESP_RETURN_ON_ERROR(uart_bridge_notify(p_message), p_tag, "UART1 configuration response");
    return uart_wait_tx_done(BRIDGE_UART_PORT, pdMS_TO_TICKS(100U));
}

static bool matches_command(uint8_t byte) {
    size_t prefix_size = sizeof(s_command_prefix) - 1U;
    if (s_command_size < prefix_size) {
        return (s_at_line_start || 0U != s_command_size) &&
               byte == (uint8_t)s_command_prefix[s_command_size];
    }
    if (s_command_size == prefix_size) {
        return '?' == byte || '=' == byte;
    }
    return '=' == s_command[prefix_size];
}

static int collect_uart(uint8_t *p_output, size_t capacity) {
    if (NULL == p_output || capacity < BRIDGE_FORWARD_BUFFER_SIZE) {
        return -1;
    }

    uint8_t input[BRIDGE_BUFFER_SIZE] = {0};
    int     read_size                 = uart_read_bytes(BRIDGE_UART_PORT, input, sizeof(input),
                                                        pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS));
    if (read_size < 0) {
        return read_size;
    }

    size_t     output_size = 0U;
    size_t     prefix_size = sizeof(s_command_prefix) - 1U;
    TickType_t now         = xTaskGetTickCount();
    if (now - s_last_rx >= pdMS_TO_TICKS(BRIDGE_COMMAND_IDLE_MS)) {
        if (s_command_size > prefix_size && '=' == s_command[prefix_size]) {
            /* An incomplete setter may already contain the password. */
            ESP_ERROR_CHECK_WITHOUT_ABORT(reply_to_mcu("ERROR:INCOMPLETE_COMMAND\r\n"));
        } else {
            memcpy(p_output, s_command, s_command_size);
            output_size = s_command_size;
        }
        s_command_size    = 0U;
        s_at_line_start   = true;
        s_invalid_command = false;
        s_skip_lf         = false;
    }
    if (read_size > 0) {
        s_last_rx = now;
    }

    for (int i = 0; i < read_size; ++i) {
        uint8_t byte = input[i];
        if (s_skip_lf) {
            s_skip_lf = false;
            if ('\n' == byte) {
                continue;
            }
        }

        bool line_end = ('\r' == byte || '\n' == byte);
        if (line_end && s_command_size > prefix_size) {
            s_command[s_command_size] = '\0';
            if (s_invalid_command || !ap_config_handle_command(s_command, reply_to_mcu)) {
                ESP_ERROR_CHECK_WITHOUT_ABORT(reply_to_mcu("ERROR:BAD_COMMAND_OR_ARGUMENT\r\n"));
            }
            s_command_size    = 0U;
            s_at_line_start   = true;
            s_invalid_command = false;
            s_skip_lf         = ('\r' == byte);
        } else if (matches_command(byte)) {
            if (s_command_size >= sizeof(s_command) - 1U || 0U == byte) {
                s_invalid_command = true;
            } else if (!s_invalid_command) {
                s_command[s_command_size++] = (char)byte;
            }
        } else {
            memcpy(&p_output[output_size], s_command, s_command_size);
            output_size += s_command_size;
            s_command_size          = 0U;
            p_output[output_size++] = byte;
            s_at_line_start         = line_end;
        }
    }

    return (int)output_size;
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

    size_t size    = strlen(p_message);
    int    written = uart_write_bytes(BRIDGE_UART_PORT, p_message, size);
    return written >= 0 && (size_t)written == size ? ESP_OK : ESP_FAIL;
}

void uart_bridge_poll_commands(void) {
    uint8_t buffer[BRIDGE_FORWARD_BUFFER_SIZE] = {0};
    if (collect_uart(buffer, sizeof(buffer)) < 0) {
        ESP_LOGE(p_tag, "UART1 read failed");
        vTaskDelay(pdMS_TO_TICKS(BRIDGE_UART_READ_TIMEOUT_MS));
    }
}

void uart_bridge_run(int client_socket) {
    const struct timeval send_timeout = {.tv_sec = 0, .tv_usec = BRIDGE_TCP_SEND_TIMEOUT_US};
    if (setsockopt(client_socket, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout)) <
        0) {
        ESP_LOGW(p_tag, "Could not set TCP send timeout, errno=%d", errno);
        return;
    }

    ESP_LOGI(p_tag, "UART1 <-> TCP forwarding active");
    /* The MCU can send live logs after this notification. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_bridge_notify("+ESP:CONNECTED\r\n"));
    uint8_t buffer[BRIDGE_FORWARD_BUFFER_SIZE] = {0};
    for (;;) {
        /* Check TCP without blocking, so UART logs keep flowing when the phone only reads. */
        ssize_t tcp_size = recv(client_socket, buffer, BRIDGE_BUFFER_SIZE, MSG_DONTWAIT);
        if (0 == tcp_size) {
            return;
        }
        if (tcp_size < 0 && EAGAIN != errno && EWOULDBLOCK != errno) {
            ESP_LOGW(p_tag, "TCP receive failed, errno=%d", errno);
            return;
        }
        if (tcp_size > 0 &&
            uart_write_bytes(BRIDGE_UART_PORT, buffer, (size_t)tcp_size) != tcp_size) {
            ESP_LOGE(p_tag, "UART1 write failed");
            return;
        }

        int uart_size = collect_uart(buffer, sizeof(buffer));
        if (uart_size < 0) {
            ESP_LOGE(p_tag, "UART1 read failed");
            return;
        }

        int offset = 0;
        while (offset < uart_size) {
            ssize_t sent = send(client_socket, &buffer[offset], (size_t)(uart_size - offset), 0);
            if (sent <= 0) {
                ESP_LOGW(p_tag, "TCP send failed, errno=%d", errno);
                return;
            }
            offset += sent;
        }
    }
}

/* end of file ----------------------------------------------------------------------------------*/
