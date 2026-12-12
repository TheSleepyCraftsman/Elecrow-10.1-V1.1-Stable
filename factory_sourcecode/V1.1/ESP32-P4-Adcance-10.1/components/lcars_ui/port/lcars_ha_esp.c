/*
 * lcars_ha_esp.c - lcars_ha.h transport for ESP-IDF.
 *
 * Brings up Wi-Fi (ESP32-C6 over esp_hosted / esp_wifi_remote), then a
 * single task:
 *   - every LCARS_HA_POLL_MS renders all LCARS_HA_EXPR[] in one
 *     POST /api/template and splits the reply into per-key values;
 *   - drains a queue of service calls (POST /api/services/<d>/<s>) and
 *     re-polls shortly after each one so the UI confirms the change.
 */
#include "lcars_ha.h"
#include "lcars_hal_esp.h"

#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if defined(__has_include)
#if __has_include("lcars_secrets.h")
#include "lcars_secrets.h"
#define LCARS_HAVE_SECRETS 1
#endif
#endif
#ifndef LCARS_HAVE_SECRETS
#include "lcars_secrets.example.h"
#endif

static const char *TAG = "lcars_ha";

#define LCARS_HA_POLL_MS   2000
#define LCARS_HA_AFTER_CALL_MS 400
#define VAL_LEN            64
#define RESP_MAX           (12 * 1024)

typedef struct {
    char domain[24];
    char service[24];
    char entities[160];
    char extra[96];
} call_t;

static SemaphoreHandle_t s_lock;
static char (*s_val)[VAL_LEN];      /* [HK_COUNT][VAL_LEN], PSRAM */
static bool s_have[HK_COUNT];
static volatile uint32_t s_gen;
static lcars_ha_stat_t s_stat;
static QueueHandle_t s_calls;
static char *s_body;                /* template request body */
static char *s_resp;                /* response buffer */
static volatile bool s_wifi_up;
static volatile int64_t s_reconnect_at; /* ms, 0 = none pending */

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */
bool lcars_ha_value(lcars_ha_key_t key, char *buf, size_t n)
{
    if (n) buf[0] = 0;
    if (!s_lock || key >= HK_COUNT) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_have[key];
    if (ok && n) {
        strncpy(buf, s_val[key], n - 1);
        buf[n - 1] = 0;
    }
    xSemaphoreGive(s_lock);
    return ok;
}

uint32_t lcars_ha_generation(void)
{
    return s_gen;
}

void lcars_ha_service(const char *domain, const char *service, const char *entity_ids, const char *extra_json)
{
    if (!s_calls) return;
    call_t c = { 0 };
    strncpy(c.domain, domain, sizeof c.domain - 1);
    strncpy(c.service, service, sizeof c.service - 1);
    if (entity_ids) strncpy(c.entities, entity_ids, sizeof c.entities - 1);
    if (extra_json) strncpy(c.extra, extra_json, sizeof c.extra - 1);
    if (xQueueSend(s_calls, &c, 0) != pdTRUE) {
        ESP_LOGW(TAG, "call queue full, dropped %s.%s", domain, service);
    }
}

void lcars_ha_get_stat(lcars_ha_stat_t *out)
{
    if (!s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_stat;
    xSemaphoreGive(s_lock);
}

static void set_link(lcars_ha_link_t l, int http_status)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_stat.link = l;
    s_stat.http_status = http_status;
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ */
/* Wi-Fi                                                               */
/* ------------------------------------------------------------------ */
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        s_wifi_up = false;
        s_reconnect_at = esp_timer_get_time() / 1000 + 3000; /* ha_task retries */
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d), retrying", d ? d->reason : -1);
        if (LCARS_HA_TOKEN[0]) set_link(HA_LINK_WIFI_DOWN, 0);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_stat.ip, sizeof s_stat.ip, IPSTR, IP2STR(&e->ip_info.ip));
        if (s_stat.link < HA_LINK_CONNECTING && s_stat.link != HA_LINK_UNCONFIGURED) s_stat.link = HA_LINK_CONNECTING;
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "Wi-Fi up, IP %s", s_stat.ip);
        s_wifi_up = true;
    }
}

static esp_err_t wifi_start(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "esp_wifi_init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL), TAG, "wifi evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL), TAG, "ip evt");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set_mode");

    wifi_config_t wc = { 0 };
    if (LCARS_WIFI_SSID[0]) {
        strncpy((char *)wc.sta.ssid, LCARS_WIFI_SSID, sizeof wc.sta.ssid);
        strncpy((char *)wc.sta.password, LCARS_WIFI_PASSWORD, sizeof wc.sta.password);
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "set_config");
    } else {
        esp_wifi_get_config(WIFI_IF_STA, &wc); /* network remembered by the C6, if any */
    }
    strncpy(s_stat.ssid, (const char *)wc.sta.ssid, sizeof s_stat.ssid - 1);
    if (!s_stat.ssid[0]) {
        ESP_LOGW(TAG, "No Wi-Fi network configured: set LCARS_WIFI_SSID in lcars_secrets.h");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Joining Wi-Fi \"%s\"", s_stat.ssid);
    return esp_wifi_start();
}

/* ------------------------------------------------------------------ */
/* HTTP                                                                */
/* ------------------------------------------------------------------ */
/* Append s to dst as JSON string content. Returns new length or -1. */
static int json_append(char *dst, int len, int cap, const char *s)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        char esc[8];
        const char *add = esc;
        if (c == '"') add = "\\\"";
        else if (c == '\\') add = "\\\\";
        else if (c < 0x20) snprintf(esc, sizeof esc, "\\u%04x", c);
        else { esc[0] = (char)c; esc[1] = 0; }
        int l = (int)strlen(add);
        if (len + l >= cap) return -1;
        memcpy(dst + len, add, l);
        len += l;
    }
    dst[len] = 0;
    return len;
}

static bool build_template_body(void)
{
    const int cap = 16 * 1024;
    s_body = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_body) return false;
    int len = snprintf(s_body, cap, "{\"template\":\"");
    for (int k = 0; k < HK_COUNT && len > 0; k++) {
        const char *e = LCARS_HA_EXPR[k] ? LCARS_HA_EXPR[k] : "''";
        bool block = strstr(e, "{%") != NULL;
        if (!block) len = json_append(s_body, len, cap, "{{ ");
        if (len > 0) len = json_append(s_body, len, cap, e);
        if (len > 0 && !block) len = json_append(s_body, len, cap, " }}");
        if (len > 0) len = json_append(s_body, len, cap, "\x1e"); /* record separator */
    }
    if (len < 0 || len + 3 >= cap) return false;
    strcpy(s_body + len, "\"}");
    ESP_LOGI(TAG, "Template request: %d keys, %d bytes", HK_COUNT, len + 2);
    return true;
}

typedef struct {
    char *buf;
    int len, cap;
} resp_t;

static esp_err_t http_evt(esp_http_client_event_t *e)
{
    resp_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && r) {
        int n = e->data_len;
        if (r->len + n >= r->cap) n = r->cap - r->len - 1;
        if (n > 0) {
            memcpy(r->buf + r->len, e->data, n);
            r->len += n;
            r->buf[r->len] = 0;
        }
    }
    return ESP_OK;
}

/* POST json to path. Returns HTTP status, or 0 on transport error.
 * One keep-alive connection is reused for every request (polls every 2 s
 * would otherwise open a fresh socket each time); if it has gone stale the
 * request is retried once on a new connection. Only ha_task calls this. */
static esp_http_client_handle_t s_http_poll, s_http_call;
static volatile bool s_poll_soon;

static int ha_post_on(esp_http_client_handle_t *hp, const char *path, const char *json, resp_t *resp)
{
#define s_http (*hp)
    char url[160];
    snprintf(url, sizeof url, "%s%s", LCARS_HA_URL, path);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!s_http) {
            esp_http_client_config_t cfg = {
                .url = url,
                .method = HTTP_METHOD_POST,
                .timeout_ms = 5000,
                .event_handler = http_evt,
                .buffer_size = 2048,
                .buffer_size_tx = 1024,
                .keep_alive_enable = true,
            };
            s_http = esp_http_client_init(&cfg);
            if (!s_http) return 0;
            char auth[320];
            snprintf(auth, sizeof auth, "Bearer %s", LCARS_HA_TOKEN);
            esp_http_client_set_header(s_http, "Authorization", auth);
            esp_http_client_set_header(s_http, "Content-Type", "application/json");
        } else {
            esp_http_client_set_url(s_http, url);
        }
        esp_http_client_set_user_data(s_http, resp);
        esp_http_client_set_post_field(s_http, json, (int)strlen(json));
        if (resp) { resp->len = 0; resp->buf[0] = 0; }
        esp_err_t err = esp_http_client_perform(s_http);
        if (err == ESP_OK) return esp_http_client_get_status_code(s_http);
        esp_http_client_cleanup(s_http);
        s_http = NULL;
        if (attempt == 1) ESP_LOGW(TAG, "POST %s failed: %s", path, esp_err_to_name(err));
    }
    return 0;
#undef s_http
}

static void poll_once(void)
{
    resp_t r = { s_resp, 0, RESP_MAX };
    s_resp[0] = 0;
    int64_t t0 = esp_timer_get_time();
    int status = ha_post_on(&s_http_poll, "/api/template", s_body, &r);
    uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);

    if (status == 200) {
        int k = 0;
        char *p = s_resp;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        while (k < HK_COUNT) {
            /* HA strips trailing whitespace from the render, and Python counts
             * \x1e as whitespace, so the last value arrives unterminated. */
            char *sep = strchr(p, '\x1e');
            if (!sep) {
                if (k != HK_COUNT - 1) break;
                sep = p + strlen(p);
            }
            bool last = *sep == 0;
            *sep = 0;
            while (*p == ' ' || *p == '\n') p++;   /* trim template whitespace */
            char *end = sep;
            while (end > p && (end[-1] == ' ' || end[-1] == '\n')) *--end = 0;
            strncpy(s_val[k], p, VAL_LEN - 1);
            s_val[k][VAL_LEN - 1] = 0;
            s_have[k] = true;
            k++;
            if (last) break;
            p = sep + 1;
        }
        s_stat.polls_ok++;
        s_stat.last_ms = ms;
        s_stat.link = k == HK_COUNT ? HA_LINK_OK : HA_LINK_ERROR;
        s_stat.http_status = status;
        xSemaphoreGive(s_lock);
        if (k != HK_COUNT) ESP_LOGW(TAG, "Template reply had %d of %d values", k, HK_COUNT);
        s_gen++;
        if (s_stat.polls_ok == 1) ESP_LOGI(TAG, "Home Assistant link OK (%u ms)", (unsigned)ms);
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_stat.polls_err++;
        s_stat.link = (status == 401 || status == 403) ? HA_LINK_AUTH_FAILED : HA_LINK_ERROR;
        s_stat.http_status = status;
        uint32_t n = s_stat.polls_err;
        xSemaphoreGive(s_lock);
        if (n <= 3 || n % 30 == 0) {
            ESP_LOGW(TAG, "Template poll failed: HTTP %d %.120s", status, s_resp);
        }
        s_gen++;
    }
}

/* Build {"entity_id":["a","b"],extra} and POST it. */
static void do_call(const call_t *c)
{
    char body[400];
    int len = snprintf(body, sizeof body, "{\"entity_id\":[");
    const char *p = c->entities;
    bool first = true;
    while (*p && len < (int)sizeof body - 8) {
        const char *comma = strchr(p, ',');
        int n = comma ? (int)(comma - p) : (int)strlen(p);
        len += snprintf(body + len, sizeof body - len, "%s\"%.*s\"", first ? "" : ",", n, p);
        first = false;
        p += n + (comma ? 1 : 0);
    }
    len += snprintf(body + len, sizeof body - len, "]%s%s}", c->extra[0] ? "," : "", c->extra);

    char path[64];
    snprintf(path, sizeof path, "/api/services/%s/%s", c->domain, c->service);
    static char call_resp[512];   /* reply body is not needed; keep it small */
    resp_t r = { call_resp, 0, sizeof call_resp };
    int64_t t0 = esp_timer_get_time();
    int status = ha_post_on(&s_http_call, path, body, &r);
    s_poll_soon = true;   /* confirm the new state promptly */
    bool ok = status == 200;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (ok) s_stat.calls_ok++;
    else s_stat.calls_err++;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s.%s %s -> HTTP %d (%d ms)", c->domain, c->service, c->entities, status,
             (int)((esp_timer_get_time() - t0) / 1000));
}

static void ha_task(void *arg)
{
    (void)arg;
    bool configured = LCARS_HA_TOKEN[0] != 0;
    if (!configured) ESP_LOGW(TAG, "No Home Assistant token: set LCARS_HA_TOKEN in lcars_secrets.h");
    int64_t next_poll = 0, next_rssi = 0;
    for (;;) {
        int64_t now = esp_timer_get_time() / 1000;
        if (!s_wifi_up && s_reconnect_at && now >= s_reconnect_at) {
            s_reconnect_at = now + 10000; /* retry until GOT_IP */
            esp_wifi_connect();
        }
        if (s_wifi_up) s_reconnect_at = 0;
        if (s_wifi_up && now >= next_rssi) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_stat.rssi = ap.rssi;
                xSemaphoreGive(s_lock);
            }
            next_rssi = now + 10000;
        }
        if (s_wifi_up && configured && now >= next_poll) {
            poll_once();
            next_poll = esp_timer_get_time() / 1000 + LCARS_HA_POLL_MS;
        }
        if (s_poll_soon) {
            s_poll_soon = false;
            int64_t soon = esp_timer_get_time() / 1000 + LCARS_HA_AFTER_CALL_MS;
            if (soon < next_poll) next_poll = soon;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/* Service calls run on their own task and connection so a tap never waits
 * behind a template poll that is in flight. */
static void call_task(void *arg)
{
    (void)arg;
    bool configured = LCARS_HA_TOKEN[0] != 0;
    for (;;) {
        call_t c;
        if (xQueueReceive(s_calls, &c, portMAX_DELAY) != pdTRUE) continue;
        if (s_wifi_up && configured) do_call(&c);
        else ESP_LOGW(TAG, "Dropped %s.%s: link not ready", c.domain, c.service);
    }
}

esp_err_t lcars_ha_esp_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_calls = xQueueCreate(12, sizeof(call_t));
    s_val = heap_caps_calloc(HK_COUNT, VAL_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_resp = heap_caps_malloc(RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_lock || !s_calls || !s_val || !s_resp || !build_template_body()) {
        ESP_LOGE(TAG, "out of memory");
        return ESP_ERR_NO_MEM;
    }
    s_stat.link = LCARS_HA_TOKEN[0] ? HA_LINK_WIFI_DOWN : HA_LINK_UNCONFIGURED;

    esp_err_t err = wifi_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi not started: %s", esp_err_to_name(err));
        set_link(HA_LINK_UNCONFIGURED, 0);
        return err;
    }
    if (xTaskCreate(ha_task, "lcars_ha", 8192, NULL, 4, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    if (xTaskCreate(call_task, "lcars_ha_call", 6144, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}
