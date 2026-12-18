// SPDX-License-Identifier: Apache-2.0
// MDZ WiFi Bridge: USB-only setup page for Espressif's IoT Bridge.
#include <stdint.h>
#include <stdbool.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_bridge.h"

static const char *TAG = "mdz_bridge";

static bool socket_ipv4(int fd, bool peer, uint32_t *out)
{
    struct sockaddr_storage addr = {0};
    socklen_t len = sizeof(addr);
    int result = peer ? getpeername(fd, (struct sockaddr *)&addr, &len)
                      : getsockname(fd, (struct sockaddr *)&addr, &len);
    if (result != 0) return false;
    if (addr.ss_family == AF_INET) {
        *out = ((struct sockaddr_in *)&addr)->sin_addr.s_addr;
        return true;
    }
#if CONFIG_LWIP_IPV6
    if (addr.ss_family == AF_INET6) {
        struct in6_addr *ip = &((struct sockaddr_in6 *)&addr)->sin6_addr;
        if (IN6_IS_ADDR_V4MAPPED(ip)) {
            memcpy(out, &ip->s6_addr[12], sizeof(*out));
            return true;
        }
    }
#endif
    return false;
}

static bool usb_request(httpd_req_t *req)
{
    esp_netif_t *usb = esp_netif_get_handle_from_ifkey("USB_DEF");
    esp_netif_ip_info_t info = {0};
    uint32_t local, peer;
    int fd = httpd_req_to_sockfd(req);
    return usb && esp_netif_get_ip_info(usb, &info) == ESP_OK &&
        info.ip.addr && info.netmask.addr &&
        socket_ipv4(fd, false, &local) && socket_ipv4(fd, true, &peer) &&
        local == info.ip.addr && peer != local &&
        (peer & info.netmask.addr) == (local & info.netmask.addr);
}

static esp_err_t denied(httpd_req_t *req)
{
    httpd_resp_set_status(req, "403 Forbidden");
    return httpd_resp_sendstr(req, "Setup is only available via the USB network.");
}

static const char form[] =
    "<!doctype html><html><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>MDZ WiFi Bridge</title><style>body{font:16px system-ui;background:#16191e;color:#eaf0f5;"
    "max-width:420px;margin:64px auto;padding:20px}label{display:block;margin:20px 0}"
    "input{display:block;box-sizing:border-box;width:100%;padding:12px;margin-top:6px}"
    "button{padding:12px 20px;font-weight:bold}</style><h1>MDZ WiFi Bridge</h1>"
    "<p>Connect your Raspberry Pi to a 2.4 GHz Wi-Fi network.</p>"
    "<form method=post action=/setup autocomplete=off>"
    "<label>Wi-Fi name (SSID)<input name=s required maxlength=32></label>"
    "<label>Wi-Fi password<input name=p type=password maxlength=64></label>"
    "<button>Connect and restart</button></form>"
    "<p>Settings stay on this ESP32. Leave the password empty only for an open network.</p></html>";

static esp_err_t index_get(httpd_req_t *req)
{
    if (!usb_request(req)) return denied(req);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, form);
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool decode(const char *src, size_t len, char *dst, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = src[i];
        if (c == '+') c = ' ';
        else if (c == '%') {
            if (i + 2 >= len) return false;
            int a = hexval(src[i+1]), b = hexval(src[i+2]);
            if (a < 0 || b < 0) return false;
            c = (a << 4) | b;
            i += 2;
        }
        if (!c || j + 1 >= cap) return false;
        dst[j++] = c;
    }
    dst[j] = 0;
    return true;
}

static bool field(const char *body, char key, char *dst, size_t cap)
{
    for (const char *p = body; *p;) {
        const char *end = strchr(p, '&');
        if (!end) end = p + strlen(p);
        if (end - p >= 2 && p[0] == key && p[1] == '=')
            return decode(p + 2, end - p - 2, dst, cap);
        p = *end ? end + 1 : end;
    }
    return false;
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t setup_post(httpd_req_t *req)
{
    if (!usb_request(req)) return denied(req);
    // Reject cross-origin form submissions; the local setup page uses the USB gateway.
    char origin[128] = {0}, host[80] = {0}, expected[128] = {0};
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return denied(req);
    uint32_t local_ip = 0;
    char local_host[INET_ADDRSTRLEN] = {0};
    if (!socket_ipv4(httpd_req_to_sockfd(req), false, &local_ip) ||
        !inet_ntop(AF_INET, &local_ip, local_host, sizeof(local_host)) || strcmp(host, local_host) != 0)
        return denied(req);
    snprintf(expected, sizeof(expected), "http://%s", local_host);
    if (strcmp(origin, expected) != 0) return denied(req);
    char body[400];
    if (req->content_len == 0 || req->content_len >= sizeof(body))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form");
    size_t n = 0;
    while (n < req->content_len) {
        int r = httpd_req_recv(req, body + n, req->content_len - n);
        if (r <= 0) return ESP_FAIL;
        n += (size_t)r;
    }
    body[n] = 0;
    char ssid[33] = {0}, pass[65] = {0};
    if (!field(body, 's', ssid, sizeof(ssid)) || !field(body, 'p', pass, sizeof(pass)) ||
        !ssid[0] || (strlen(pass) > 0 && strlen(pass) < 8))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid SSID or password length");
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, ssid, strlen(ssid));
    memcpy(cfg.sta.password, pass, strlen(pass));
    cfg.sta.pmf_cfg.capable = true;
    esp_err_t ret = esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    if (ret == ESP_OK) ret = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    memset(pass, 0, sizeof(pass));
    memset(body, 0, sizeof(body));
    memset(&cfg, 0, sizeof(cfg));
    if (ret != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save settings");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, "Settings saved. Restarting bridge. Wait 30 seconds, then test your internet connection.");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    // Upstream bridge can print saved credentials at INFO level; suppress that tag.
    esp_log_level_set("bridge_wifi", ESP_LOG_WARN);
    esp_bridge_create_all_netif();
    wifi_config_t cfg = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0]) {
        esp_wifi_connect();
    }
    memset(&cfg, 0, sizeof(cfg));
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.max_open_sockets = 3;
    http.lru_purge_enable = true;
    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &http));
    httpd_uri_t root = {.uri="/", .method=HTTP_GET, .handler=index_get};
    httpd_uri_t setup = {.uri="/setup", .method=HTTP_POST, .handler=setup_post};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &root));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &setup));
    ESP_LOGI(TAG, "MDZ WiFi Bridge ready. Open the USB default gateway in your browser.");
}
