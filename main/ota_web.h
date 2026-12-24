/**
 **************************************************************************************************
 *@file               :   ota_web.h
 *@brief              :   Start the ESP32 firmware upload server and confirm OTA boots.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef OTA_WEB_H
#define OTA_WEB_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

esp_err_t ota_web_start(void);
void      ota_web_finish_startup(bool services_ready);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* OTA_WEB_H */
/* end of file ----------------------------------------------------------------------------------*/
