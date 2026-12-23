/**
 **************************************************************************************************
 *@file               :   uart_frame.h
 *@brief              :   Encode and receive MCU UART frames.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef UART_FRAME_H
#define UART_FRAME_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define UART_FRAME_MAX_PAYLOAD (528U) /* Fits one complete AT32 file DATA frame. */
#define UART_FRAME_HEADER_SIZE (5U)
#define UART_FRAME_CRC_SIZE (2U)
#define UART_FRAME_MAX_SIZE (UART_FRAME_HEADER_SIZE + UART_FRAME_MAX_PAYLOAD + UART_FRAME_CRC_SIZE)

/* typedef --------------------------------------------------------------------------------------*/

typedef enum UART_FRAME_TYPE_T {
    UART_FRAME_TYPE_BUSINESS = 0x01U,
    UART_FRAME_TYPE_LOG      = 0x02U,
    UART_FRAME_TYPE_CONTROL  = 0x03U,
} uart_frame_type_t;

typedef struct UART_FRAME_RX_T {
    uint8_t  bytes[UART_FRAME_MAX_SIZE];
    size_t   size;
    uint64_t next_offset;
} uart_frame_rx_t;

typedef bool (*uart_frame_receive_fn)(
    uint8_t type, const uint8_t *p_payload, size_t size, uint64_t frame_offset, void *p_context);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/

size_t uart_frame_encode(
    uint8_t type, const uint8_t *p_payload, size_t size, uint8_t *p_frame, size_t capacity);
bool uart_frame_feed(uart_frame_rx_t      *p_rx,
                     const uint8_t        *p_bytes,
                     size_t                size,
                     uart_frame_receive_fn pf_receive,
                     void                 *p_context);
bool uart_frame_expire(uart_frame_rx_t *p_rx, uart_frame_receive_fn pf_receive, void *p_context);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* UART_FRAME_H */
/* end of file ----------------------------------------------------------------------------------*/
