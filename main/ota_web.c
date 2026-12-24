/**
 **************************************************************************************************
 *@file               :   ota_web.c
 *@brief              :   Receive ESP32 firmware over HTTP and update the inactive OTA slot.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_web.h"
/* define   -------------------------------------------------------------------------------------*/

#define OTA_HTTP_PORT (8082U)
#define OTA_HTTP_MAX_CLIENTS (2U)
#define OTA_RESTART_DELAY_MS (1000U)
#define OTA_RECEIVE_BUFFER_SIZE (2048U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

static const char *const p_tag = "ota_web";
static uint8_t           s_upload_buffer[OTA_RECEIVE_BUFFER_SIZE];

static const char
    s_page_header[] = "<!doctype html><html lang='zh-CN'><meta charset='utf-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<link rel='icon' href='data:,'>"
                      "<title>ESP32-C3 固件升级</title><h1>ESP32-C3 固件升级</h1><p>当前版本 ";

static const char s_page_body[] =
    "</p>"
    "<p>请选择编译生成的 esp_test.bin。</p>"
    "<form id='form'><input id='file' type='file' required>"
    "<button id='upload'>上传并升级</button></form><p id='status' role='status'></p>"
    "<script>"
    "const form=document.getElementById('form'),file=document.getElementById('file'),"
    "button=document.getElementById('upload'),status=document.getElementById('status');"
    "form.onsubmit=(event)=>{event.preventDefault();if(button.disabled||!file.files.length)return;"
    "const req=new XMLHttpRequest();button.disabled=true;status.textContent='正在上传…';"
    "req.open('POST','/update');req.setRequestHeader('Content-Type','application/octet-stream');"
    "req.upload.onprogress=(e)=>{if(e.lengthComputable)"
    "status.textContent='上传 '+Math.floor(e.loaded*100/e.total)+'%，等待设备校验。';};"
    "req.onload=()=>{if(req.status===200){"
    "status.textContent='固件已写入，设备即将重启。请稍后重新连接热点。';"
    "}else{status.textContent=req.responseText||'升级失败。';button.disabled=false;}};"
    "req.onerror=()=>{status.textContent='连接中断。请重新连接热点，确认版本后再试。';"
    "button.disabled=false;};req.send(file.files[0]);};"
    "</script></html>";

/* private  functions  --------------------------------------------------------------------------*/

static esp_err_t show_upload_page(httpd_req_t *p_request) {
    ESP_RETURN_ON_ERROR(httpd_resp_set_type(p_request, "text/html; charset=utf-8"), p_tag,
                        "Set page content type");
    ESP_RETURN_ON_ERROR(httpd_resp_set_hdr(p_request, "Cache-Control", "no-store"), p_tag,
                        "Disable page caching");
    ESP_RETURN_ON_ERROR(httpd_resp_sendstr_chunk(p_request, s_page_header), p_tag,
                        "Send page header");
    ESP_RETURN_ON_ERROR(httpd_resp_sendstr_chunk(p_request, esp_app_get_description()->version),
                        p_tag, "Send running version");
    ESP_RETURN_ON_ERROR(httpd_resp_sendstr_chunk(p_request, s_page_body), p_tag, "Send page body");
    return httpd_resp_send_chunk(p_request, NULL, 0U);
}

static esp_err_t
reject_upload(httpd_req_t *p_request, httpd_err_code_t http_error, const char *p_message) {
    ESP_ERROR_CHECK_WITHOUT_ABORT(httpd_resp_send_err(p_request, http_error, p_message));
    /* Close the request socket when an upload may have unread bytes. */
    return ESP_FAIL;
}

static esp_err_t receive_firmware(httpd_req_t *p_request) {
    char content_type[32] = {0};
    if (ESP_OK != httpd_req_get_hdr_value_str(p_request, "Content-Type", content_type,
                                              sizeof(content_type)) ||
        0 != strcmp(content_type, "application/octet-stream")) {
        return reject_upload(p_request, HTTPD_400_BAD_REQUEST, "Expected a raw firmware .bin.");
    }

    const esp_partition_t *p_slot    = esp_ota_get_next_update_partition(NULL);
    size_t                 remaining = p_request->content_len;
    if (NULL == p_slot || 0U == remaining || remaining > p_slot->size) {
        return reject_upload(p_request, HTTPD_400_BAD_REQUEST,
                             "Firmware does not fit the OTA slot.");
    }

    esp_ota_handle_t handle = 0U;
    esp_err_t        status = esp_ota_begin(p_slot, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (ESP_OK != status) {
        ESP_LOGE(p_tag, "Begin OTA: %s", esp_err_to_name(status));
        return reject_upload(p_request, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not start OTA.");
    }

    while (remaining > 0U) {
        size_t chunk = remaining;
        if (chunk > sizeof(s_upload_buffer)) {
            chunk = sizeof(s_upload_buffer);
        }
        int received = httpd_req_recv(p_request, (char *)s_upload_buffer, chunk);
        if (received <= 0) {
            ESP_LOGW(p_tag, "Firmware upload interrupted with %zu bytes remaining", remaining);
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_abort(handle));
            return reject_upload(p_request, HTTPD_400_BAD_REQUEST, "Firmware upload interrupted.");
        }
        status = esp_ota_write(handle, s_upload_buffer, (size_t)received);
        if (ESP_OK != status) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_abort(handle));
            ESP_LOGE(p_tag, "Write firmware: %s", esp_err_to_name(status));
            return reject_upload(p_request, HTTPD_400_BAD_REQUEST, "Could not write firmware.");
        }
        remaining -= (size_t)received;
    }

    status = esp_ota_end(handle);
    if (ESP_OK != status) {
        ESP_LOGW(p_tag, "Verify firmware: %s", esp_err_to_name(status));
        return reject_upload(p_request, HTTPD_400_BAD_REQUEST, "Firmware validation failed.");
    }
    status = esp_ota_set_boot_partition(p_slot);
    if (ESP_OK != status) {
        ESP_LOGE(p_tag, "Select boot slot: %s", esp_err_to_name(status));
        return reject_upload(p_request, HTTPD_500_INTERNAL_SERVER_ERROR,
                             "Could not select boot slot.");
    }

    ESP_LOGI(p_tag, "Firmware written to %s, restarting", p_slot->label);
    ESP_ERROR_CHECK_WITHOUT_ABORT(httpd_resp_sendstr(p_request, "Firmware written. Restarting."));
    vTaskDelay(pdMS_TO_TICKS(OTA_RESTART_DELAY_MS));
    esp_restart();
}

/* exported functions ---------------------------------------------------------------------------*/

esp_err_t ota_web_start(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port    = OTA_HTTP_PORT;
    /* Leave sockets available for both UART bridge listeners and their clients. */
    config.max_open_sockets = OTA_HTTP_MAX_CLIENTS;
    config.lru_purge_enable = true;
    httpd_handle_t server   = NULL;
    esp_err_t      status   = httpd_start(&server, &config);
    if (ESP_OK != status) {
        return status;
    }

    const httpd_uri_t page   = {.uri = "/", .method = HTTP_GET, .handler = show_upload_page};
    const httpd_uri_t update = {.uri = "/update", .method = HTTP_POST, .handler = receive_firmware};
    status                   = httpd_register_uri_handler(server, &page);
    if (ESP_OK == status) {
        status = httpd_register_uri_handler(server, &update);
    }
    if (ESP_OK != status) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(httpd_stop(server));
        return status;
    }
    ESP_LOGI(p_tag, "HTTP firmware upload listening on port %u", OTA_HTTP_PORT);
    return ESP_OK;
}

void ota_web_finish_startup(bool services_ready) {
    esp_ota_img_states_t image_state = ESP_OTA_IMG_UNDEFINED;
    esp_err_t status = esp_ota_get_state_partition(esp_ota_get_running_partition(), &image_state);
    if (ESP_ERR_NOT_FOUND == status) {
        /* Initial serial flash has no pending OTA entry. */
        return;
    }
    if (ESP_OK != status) {
        ESP_LOGE(p_tag, "Read OTA state: %s", esp_err_to_name(status));
        return;
    }
    if (ESP_OTA_IMG_PENDING_VERIFY != image_state) {
        return;
    }
    if (services_ready) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_mark_app_valid_cancel_rollback());
        return;
    }
    ESP_LOGE(p_tag, "Startup failed, rolling back OTA");
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_mark_app_invalid_rollback_and_reboot());
}

/* end of file ----------------------------------------------------------------------------------*/
