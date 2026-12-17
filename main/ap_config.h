/**
 **************************************************************************************************
 *@file               :   ap_config.h
 *@brief              :   Load saved hotspot settings and handle the configuration commands.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef AP_CONFIG_H
#define AP_CONFIG_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define AP_CONFIG_SSID_MAX_BYTES (32U)
#define AP_CONFIG_PASSWORD_MAX_BYTES (63U)
#define AP_CONFIG_COMMAND_PREFIX "AT+APCFG"
#define AP_CONFIG_RESET_COMMAND "AT+RESET"
#define AP_CONFIG_COMMAND_SIZE (128U)

/* typedef --------------------------------------------------------------------------------------*/

typedef struct {
    char ssid[AP_CONFIG_SSID_MAX_BYTES + 1U];
    char password[AP_CONFIG_PASSWORD_MAX_BYTES + 1U];
} ap_config_t;

typedef esp_err_t (*ap_config_reply_fn)(const char *p_message);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/

esp_err_t ap_config_load(ap_config_t *p_config);
bool      ap_config_handle_command(const char *p_line, ap_config_reply_fn pf_reply);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* AP_CONFIG_H */
/* end of file ----------------------------------------------------------------------------------*/
