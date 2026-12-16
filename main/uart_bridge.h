/**
 **************************************************************************************************
 *@file               :   uart_bridge.h
 *@brief              :   Set up UART1 and forward raw data between UART1 and TCP.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef UART_BRIDGE_H
#define UART_BRIDGE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/

esp_err_t uart_bridge_start(void);
esp_err_t uart_bridge_notify(const char *p_message);
void      uart_bridge_poll_commands(void);

/* Run until the TCP client disconnects or forwarding fails. The caller owns the socket. */
void uart_bridge_run(int client_socket);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* UART_BRIDGE_H */
/* end of file ----------------------------------------------------------------------------------*/
