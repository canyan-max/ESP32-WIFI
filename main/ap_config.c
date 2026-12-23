/**
 **************************************************************************************************
 *@file               :   ap_config.c
 *@brief              :   Persist hotspot settings in NVS and handle the configuration commands.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "nvs.h"
#include "ap_config.h"
/* define ---------------------------------------------------------------------------------------*/

#define AP_DEFAULT_SSID_PREFIX "VoiceBox"
#define AP_DEFAULT_PASSWORD "123456789"
#define AP_USER_SETTINGS_NAMESPACE "hotspot" /* Keep existing NVS data compatible. */
#define AP_NVS_KEY "config_v1"
#define AP_SET_PREFIX AP_CONFIG_COMMAND_PREFIX "=\""
#define AP_QUERY_COMMAND AP_CONFIG_COMMAND_PREFIX "?"
#define AP_QUERY_REPLY_FORMAT "+APCFG:\"%s\",\"%s\"\r\nOK\r\n"
#define AP_QUERY_REPLY_SIZE \
    (AP_CONFIG_SSID_MAX_BYTES + AP_CONFIG_PASSWORD_MAX_BYTES + sizeof(AP_QUERY_REPLY_FORMAT))
#define AP_PASSWORD_MIN_BYTES (8U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/

static bool credentials_valid(const ap_config_t *p_config) {
    if (NULL == p_config) {
        return false;
    }

    size_t ssid_length     = strnlen(p_config->ssid, sizeof(p_config->ssid));
    size_t password_length = strnlen(p_config->password, sizeof(p_config->password));
    if (0U == ssid_length || ssid_length > AP_CONFIG_SSID_MAX_BYTES ||
        password_length < AP_PASSWORD_MIN_BYTES || password_length > AP_CONFIG_PASSWORD_MAX_BYTES) {
        return false;
    }

    for (size_t i = 0U; i < ssid_length; ++i) {
        unsigned char byte = (unsigned char)p_config->ssid[i];
        if (byte < 0x20U || 0x7FU == byte || '"' == byte) {
            return false;
        }
    }
    for (size_t i = 0U; i < password_length; ++i) {
        unsigned char byte = (unsigned char)p_config->password[i];
        if (byte < 0x20U || byte > 0x7EU || '"' == byte) {
            return false;
        }
    }
    return true;
}

static bool parse_set_command(const char *p_line, ap_config_t *p_config) {
    if (NULL == p_line || NULL == p_config ||
        0 != strncmp(p_line, AP_SET_PREFIX, sizeof(AP_SET_PREFIX) - 1U)) {
        return false;
    }

    const char *p_ssid      = p_line + sizeof(AP_SET_PREFIX) - 1U;
    const char *p_separator = strchr(p_ssid, '"');
    if (NULL == p_separator || 0 != strncmp(p_separator, "\",\"", 3U)) {
        return false;
    }

    const char *p_password = p_separator + 3U;
    const char *p_end      = strchr(p_password, '"');
    if (NULL == p_end || '\0' != p_end[1U]) {
        return false;
    }
    size_t ssid_length     = (size_t)(p_separator - p_ssid);
    size_t password_length = (size_t)(p_end - p_password);
    if (ssid_length > AP_CONFIG_SSID_MAX_BYTES || password_length > AP_CONFIG_PASSWORD_MAX_BYTES) {
        return false;
    }

    *p_config = (ap_config_t){0};
    memcpy(p_config->ssid, p_ssid, ssid_length);
    memcpy(p_config->password, p_password, password_length);
    return credentials_valid(p_config);
}

static esp_err_t save_config(const ap_config_t *p_config) {
    if (!credentials_valid(p_config)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle = 0;
    esp_err_t    status = nvs_open(AP_USER_SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (ESP_OK == status) {
        /* Save the credentials together so a boot cannot mix different updates. */
        status = nvs_set_blob(handle, AP_NVS_KEY, p_config, sizeof(*p_config));
        if (ESP_OK == status) {
            status = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return status;
}

static esp_err_t reset_user_settings(void) {
    nvs_handle_t handle = 0;
    esp_err_t    status = nvs_open(AP_USER_SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (ESP_OK == status) {
        status = nvs_erase_all(handle);
        if (ESP_OK == status) {
            status = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return status;
}

/* exported functions ---------------------------------------------------------------------------*/

esp_err_t ap_config_load(ap_config_t *p_config) {
    if (NULL == p_config) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle = 0;
    esp_err_t    status = nvs_open(AP_USER_SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (ESP_OK == status) {
        size_t size = sizeof(*p_config);
        status      = nvs_get_blob(handle, AP_NVS_KEY, p_config, &size);
        nvs_close(handle);
        if (ESP_OK == status && (size != sizeof(*p_config) || !credentials_valid(p_config))) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    if (ESP_ERR_NVS_NOT_FOUND == status) {
        uint8_t mac[6U] = {0};
        status          = esp_efuse_mac_get_default(mac);
        if (ESP_OK != status) {
            return status;
        }

        *p_config  = (ap_config_t){.password = AP_DEFAULT_PASSWORD};
        int length = snprintf(p_config->ssid, sizeof(p_config->ssid),
                              AP_DEFAULT_SSID_PREFIX "-%02X%02X%02X%02X%02X%02X", MAC2STR(mac));
        if (0 > length || (size_t)length >= sizeof(p_config->ssid)) {
            return ESP_ERR_INVALID_SIZE;
        }
        return ESP_OK;
    }
    return status;
}

bool ap_config_handle_command(const char *p_line, ap_config_reply_fn pf_reply) {
    if (NULL == p_line || NULL == pf_reply) {
        return false;
    }

    bool query = (0 == strcmp(p_line, AP_QUERY_COMMAND));
    bool reset = (0 == strcmp(p_line, AP_CONFIG_RESET_COMMAND));
    if (!query && !reset &&
        0 != strncmp(p_line, AP_CONFIG_COMMAND_PREFIX "=", sizeof(AP_CONFIG_COMMAND_PREFIX))) {
        return false;
    }

    ap_config_t config                     = {0};
    char        reply[AP_QUERY_REPLY_SIZE] = {0};
    esp_err_t   status                     = ESP_OK;
    if (query) {
        status = ap_config_load(&config);
        if (ESP_OK == status) {
            int length = snprintf(reply, sizeof(reply), AP_QUERY_REPLY_FORMAT, config.ssid,
                                  config.password);
            if (0 > length || (size_t)length >= sizeof(reply)) {
                status = ESP_ERR_INVALID_SIZE;
            }
        }
    } else if (reset) {
        status = reset_user_settings();
    } else if (parse_set_command(p_line, &config)) {
        status = save_config(&config);
    } else {
        ESP_ERROR_CHECK_WITHOUT_ABORT(pf_reply("ERROR:BAD_COMMAND_OR_ARGUMENT\r\n"));
        return true;
    }

    if (ESP_OK != status) {
        snprintf(reply, sizeof(reply), "ERROR:%s\r\n", esp_err_to_name(status));
    } else if (!query) {
        snprintf(reply, sizeof(reply), "OK\r\n");
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(pf_reply(reply));
    if (ESP_OK == status && !query) {
        esp_restart();
    }
    return true;
}

/* end of file ----------------------------------------------------------------------------------*/
