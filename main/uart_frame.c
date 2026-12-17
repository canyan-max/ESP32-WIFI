/**
 **************************************************************************************************
 *@file               :   uart_frame.c
 *@brief              :   Encode MCU UART frames and recover frame boundaries on receive.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "uart_frame.h"
/* define ---------------------------------------------------------------------------------------*/

#define UART_FRAME_SYNC_FIRST (0x57U)
#define UART_FRAME_SYNC_SECOND (0x46U)
#define UART_FRAME_TYPE_OFFSET (2U)
#define UART_FRAME_LENGTH_OFFSET (3U)
#define UART_FRAME_CRC_PREFIX_SIZE (UART_FRAME_HEADER_SIZE - UART_FRAME_TYPE_OFFSET)
#define UART_FRAME_CRC_INITIAL (0xFFFFU)
#define UART_FRAME_CRC_POLYNOMIAL (0xA001U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/

static uint16_t crc16_modbus(const uint8_t *p_bytes, size_t size) {
    uint16_t crc = UART_FRAME_CRC_INITIAL;
    for (size_t i = 0U; i < size; ++i) {
        crc ^= p_bytes[i];
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) ? (crc >> 1U) ^ UART_FRAME_CRC_POLYNOMIAL : crc >> 1U;
        }
    }
    return crc;
}

static uint16_t read_le16(const uint8_t *p_bytes) {
    return (uint16_t)(p_bytes[0U] | ((uint16_t)p_bytes[1U] << 8U));
}

static void write_le16(uint8_t *p_bytes, uint16_t value) {
    p_bytes[0U] = (uint8_t)value;
    p_bytes[1U] = (uint8_t)(value >> 8U);
}

static bool receive_frames(uart_frame_rx_t      *p_rx,
                           uart_frame_receive_fn pf_receive,
                           void                 *p_context,
                           bool                  expired) {
    size_t consumed = 0U;
    while (consumed < p_rx->size) {
        const uint8_t *p_frame   = &p_rx->bytes[consumed];
        size_t         remaining = p_rx->size - consumed;
        if (UART_FRAME_SYNC_FIRST != p_frame[0U] ||
            (remaining >= 2U && UART_FRAME_SYNC_SECOND != p_frame[1U])) {
            ++consumed;
            continue;
        }
        if (remaining < UART_FRAME_HEADER_SIZE) {
            break;
        }

        size_t payload_size = read_le16(&p_frame[UART_FRAME_LENGTH_OFFSET]);
        if (payload_size > UART_FRAME_MAX_PAYLOAD) {
            ++consumed;
            continue;
        }
        size_t crc_offset = UART_FRAME_HEADER_SIZE + payload_size;
        size_t frame_size = crc_offset + UART_FRAME_CRC_SIZE;
        if (remaining < frame_size) {
            if (!expired) {
                break;
            }
            ++consumed;
            continue;
        }

        uint16_t crc = crc16_modbus(&p_frame[UART_FRAME_TYPE_OFFSET],
                                    UART_FRAME_CRC_PREFIX_SIZE + payload_size);
        if (crc != read_le16(&p_frame[crc_offset])) {
            /* Scan inside the rejected candidate in case its length covered a later frame. */
            ++consumed;
            continue;
        }
        uint64_t frame_offset = p_rx->next_offset - p_rx->size + consumed;
        if (!pf_receive(p_frame[UART_FRAME_TYPE_OFFSET], &p_frame[UART_FRAME_HEADER_SIZE],
                        payload_size, frame_offset, p_context)) {
            p_rx->size = 0U;
            return false;
        }
        consumed += frame_size;
    }

    p_rx->size = expired ? 0U : p_rx->size - consumed;
    if (0U != consumed && 0U != p_rx->size) {
        memmove(p_rx->bytes, &p_rx->bytes[consumed], p_rx->size);
    }
    return true;
}

/* exported functions ---------------------------------------------------------------------------*/

size_t uart_frame_encode(
    uint8_t type, const uint8_t *p_payload, size_t size, uint8_t *p_frame, size_t capacity) {
    if (NULL == p_frame || (NULL == p_payload && 0U != size) || size > UART_FRAME_MAX_PAYLOAD ||
        capacity < UART_FRAME_HEADER_SIZE + size + UART_FRAME_CRC_SIZE) {
        return 0U;
    }

    p_frame[0U]                     = UART_FRAME_SYNC_FIRST;
    p_frame[1U]                     = UART_FRAME_SYNC_SECOND;
    p_frame[UART_FRAME_TYPE_OFFSET] = type;
    write_le16(&p_frame[UART_FRAME_LENGTH_OFFSET], (uint16_t)size);
    if (0U != size) {
        memcpy(&p_frame[UART_FRAME_HEADER_SIZE], p_payload, size);
    }
    uint16_t crc = crc16_modbus(&p_frame[UART_FRAME_TYPE_OFFSET],
                                UART_FRAME_CRC_PREFIX_SIZE + size);
    write_le16(&p_frame[UART_FRAME_HEADER_SIZE + size], crc);
    return UART_FRAME_HEADER_SIZE + size + UART_FRAME_CRC_SIZE;
}

bool uart_frame_feed(uart_frame_rx_t      *p_rx,
                     const uint8_t        *p_bytes,
                     size_t                size,
                     uart_frame_receive_fn pf_receive,
                     void                 *p_context) {
    if (NULL == p_rx || NULL == pf_receive || (NULL == p_bytes && 0U != size) ||
        p_rx->size >= sizeof(p_rx->bytes)) {
        return false;
    }

    for (size_t i = 0U; i < size; ++i) {
        p_rx->bytes[p_rx->size++] = p_bytes[i];
        ++p_rx->next_offset;
        if (!receive_frames(p_rx, pf_receive, p_context, false)) {
            return false;
        }
    }
    return true;
}

bool uart_frame_expire(uart_frame_rx_t *p_rx, uart_frame_receive_fn pf_receive, void *p_context) {
    if (NULL == p_rx || NULL == pf_receive || p_rx->size >= sizeof(p_rx->bytes)) {
        return false;
    }
    return receive_frames(p_rx, pf_receive, p_context, true);
}

/* end of file ----------------------------------------------------------------------------------*/
