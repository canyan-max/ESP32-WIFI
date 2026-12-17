/**
 **************************************************************************************************
 *@file               :   uart_bridge.h
 *@brief              :   Set up UART1 and serve TCP business and log clients.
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

/* Service both nonblocking listeners. The log listener may be disabled with -1. */
void uart_bridge_run(int business_listener, int log_listener);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* UART_BRIDGE_H */
/* end of file ----------------------------------------------------------------------------------*/
