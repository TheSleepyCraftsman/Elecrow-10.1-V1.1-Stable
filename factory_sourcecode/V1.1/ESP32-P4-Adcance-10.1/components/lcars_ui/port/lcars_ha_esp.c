/*
 * lcars_ha_esp.c - lcars_ha.h transport for ESP-IDF.
 *
 * Brings up Wi-Fi (ESP32-C6 over esp_hosted / esp_wifi_remote), then keeps
 * one Home Assistant WebSocket connection (/api/websocket):
 *   - after auth it subscribes once to a render_template of all
 *     LCARS_HA_EXPR[] joined by \x1e; HA pushes a new render only when a
 *     referenced entity changes, so an idle panel generates no traffic and
 *     HA does no polling work for it;
 *   - service calls go out on the same socket as call_service messages, so
 *     a tap is on the wire within milliseconds.
 * A ping every 20 s detects a dead link; the connection is rebuilt on error.
 */
#include "lcars_ha.h"
#include "lcars_hal_esp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ws.h"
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

#define WS_PING_MS         10000
#define WS_DEAD_MS         30000   /* nothing received for this long: reconnect */
#define SUB_ID             1
#define VAL_LEN            64
#define RESP_MAX           (12 * 1024)

typedef struct {
    char domain[24];
    char service[24];
    char entities[160];
    char extra[96];
    int64_t queued_us;
} call_t;

static SemaphoreHandle_t s_lock;
static char (*s_val)[VAL_LEN];      /* [HK_COUNT][VAL_LEN], PSRAM */
static bool s_have[HK_COUNT];
static volatile uint32_t s_gen;
static lcars_ha_stat_t s_stat;
static QueueHandle_t s_calls;
static char *s_body;                /* render_template subscription message */
static char *s_resp;                /* websocket receive buffer */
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
    c.queued_us = esp_timer_get_time();
    ESP_LOGI(TAG, "tap: %s.%s %s", domain, service, c.entities);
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
    snprintf(out->transport, sizeof out->transport, "WEBSOCKET");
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
        s_reconnect_at = esp_timer_get_time() / 1000 + 1000; /* ha_task retries */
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
    } else {
        esp_wifi_get_config(WIFI_IF_STA, &wc); /* network remembered by the C6, if any */
    }
    if (wc.sta.ssid[0]) {
        wc.sta.listen_interval = 1;   /* wake on every beacon */
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "set_config");
    }
    strncpy(s_stat.ssid, (const char *)wc.sta.ssid, sizeof s_stat.ssid - 1);
    if (!s_stat.ssid[0]) {
        ESP_LOGW(TAG, "No Wi-Fi network configured: set LCARS_WIFI_SSID in lcars_secrets.h");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Joining Wi-Fi \"%s\"", s_stat.ssid);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi_start");
    /* Radio always awake: with modem sleep the C6 held incoming frames for
     * seconds (button replies 4-16 s late, link going silent). The flicker
     * once blamed on this came from LVGL direct mode, now full refresh. */
    esp_err_t ps = esp_wifi_set_ps(WIFI_PS_NONE);
    if (ps != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_ps: %s", esp_err_to_name(ps));
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Messages                                                            */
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

static bool build_subscription(void)
{
    const int cap = 16 * 1024;
    s_body = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_body) return false;
    int len = snprintf(s_body, cap, "{\"id\":%d,\"type\":\"render_template\",\"template\":\"", SUB_ID);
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
    ESP_LOGI(TAG, "Template subscription: %d keys, %d bytes", HK_COUNT, len + 2);
    return true;
}

/* Split a render ("v0\x1ev1\x1e...") into s_val[]. Mutates text. */
static void apply_render(char *text)
{
    int k = 0;
    char *p = text;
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
    s_stat.link = k == HK_COUNT ? HA_LINK_OK : HA_LINK_ERROR;
    xSemaphoreGive(s_lock);
    if (k != HK_COUNT) ESP_LOGW(TAG, "Render had %d of %d values", k, HK_COUNT);
    s_gen++;
}

/* ------------------------------------------------------------------ */
/* WebSocket                                                           */
/* ------------------------------------------------------------------ */
static esp_transport_handle_t s_tcp, s_ws;
static SemaphoreHandle_t s_wlock;         /* serialises writes */
static volatile bool s_ws_ready;          /* authenticated + subscribed */
static int s_next_id = 10;
static char s_host[64];
static int s_port = 8123;

typedef struct {
    int id;
    int64_t t0;
    char what[56];
} pending_t;
static pending_t s_pend[8];

static void parse_url(void)
{
    const char *u = LCARS_HA_URL;
    const char *h = strstr(u, "://");
    h = h ? h + 3 : u;
    size_t n = strcspn(h, ":/");
    if (n >= sizeof s_host) n = sizeof s_host - 1;
    memcpy(s_host, h, n);
    s_host[n] = 0;
    s_port = h[n] == ':' ? atoi(h + n + 1) : 80;
}

static bool ws_send(const char *json)
{
    if (!s_ws) return false;
    int len = (int)strlen(json);
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    int n = esp_transport_ws_send_raw(s_ws, (ws_transport_opcodes_t)(WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN),
                                      json, len, 5000);
    xSemaphoreGive(s_wlock);
    return n == len;
}

/* Read one whole text message into s_resp. >0 length, 0 nothing yet, <0 error. */
static int ws_read(int timeout_ms)
{
    int n = esp_transport_read(s_ws, s_resp, RESP_MAX - 1, timeout_ms);
    if (n < 0) return -1;
    if (esp_transport_ws_get_read_opcode(s_ws) == WS_TRANSPORT_OPCODES_CLOSE) return -1;
    if (n == 0) return 0;
    int total = esp_transport_ws_get_read_payload_len(s_ws);
    int got = n;
    while (got < total) {
        char sink[256];
        bool fits = got < RESP_MAX - 1;
        int r = esp_transport_read(s_ws, fits ? s_resp + got : sink,
                                   fits ? RESP_MAX - 1 - got : (int)sizeof sink, 5000);
        if (r <= 0) return -1;
        if (fits) got += r;
        else total -= r;   /* drop what does not fit */
    }
    s_resp[got] = 0;
    return got;
}

static const char *msg_type(cJSON *m)
{
    cJSON *t = cJSON_GetObjectItem(m, "type");
    return cJSON_IsString(t) ? t->valuestring : "";
}

static void ws_close(void)
{
    s_ws_ready = false;
    if (s_ws) esp_transport_close(s_ws);
}

/* Connect, authenticate and subscribe. */
static bool ws_open(void)
{
    if (!s_ws) {
        s_tcp = esp_transport_tcp_init();
        s_ws = esp_transport_ws_init(s_tcp);
        if (!s_ws) return false;
        esp_transport_ws_set_path(s_ws, "/api/websocket");
    }
    int64_t t0 = esp_timer_get_time();
    if (esp_transport_connect(s_ws, s_host, s_port, 5000) < 0) {
        ESP_LOGW(TAG, "WebSocket connect to %s:%d failed", s_host, s_port);
        return false;
    }
    char auth[360];
    snprintf(auth, sizeof auth, "{\"type\":\"auth\",\"access_token\":\"%s\"}", LCARS_HA_TOKEN);
    bool sent_auth = false;
    for (int i = 0; i < 4; i++) {
        int n = ws_read(2500);   /* HA answers in ms; a miss right after
                                  * Wi-Fi comes up is cheaper to retry */
        if (n <= 0) {
            ESP_LOGW(TAG, "handshake read %d (opcode %d)", n, (int)esp_transport_ws_get_read_opcode(s_ws));
            break;
        }
        cJSON *m = cJSON_Parse(s_resp);
        const char *t = m ? msg_type(m) : "";
        if (!strcmp(t, "auth_required") && !sent_auth) {
            sent_auth = ws_send(auth);
        } else if (!strcmp(t, "auth_ok")) {
            cJSON_Delete(m);
            if (!ws_send(s_body)) break;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_stat.http_status = 101;
            s_stat.last_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "Home Assistant WebSocket up (%u ms)", (unsigned)s_stat.last_ms);
            s_ws_ready = true;
            return true;
        } else if (!strcmp(t, "auth_invalid")) {
            cJSON_Delete(m);
            ESP_LOGE(TAG, "Home Assistant rejected the token");
            set_link(HA_LINK_AUTH_FAILED, 401);
            esp_transport_close(s_ws);
            return false;
        }
        cJSON_Delete(m);
    }
    ESP_LOGW(TAG, "WebSocket handshake with Home Assistant failed");
    esp_transport_close(s_ws);
    return false;
}

static void handle_msg(void)
{
    cJSON *m = cJSON_Parse(s_resp);
    if (!m) {
        ESP_LOGW(TAG, "unparsable message (%d bytes): %.80s", (int)strlen(s_resp), s_resp);
        return;
    }
    const char *t = msg_type(m);
    cJSON *jid = cJSON_GetObjectItem(m, "id");
    int id = cJSON_IsNumber(jid) ? jid->valueint : -1;
    if (!strcmp(t, "event") && id == SUB_ID) {
        cJSON *ev = cJSON_GetObjectItem(m, "event");
        cJSON *res = ev ? cJSON_GetObjectItem(ev, "result") : NULL;
        cJSON *err = ev ? cJSON_GetObjectItem(ev, "error") : NULL;
        if (cJSON_IsString(res)) {
            apply_render(res->valuestring);
        }
        else if (cJSON_IsString(err)) ESP_LOGW(TAG, "Template error: %.160s", err->valuestring);
    } else if (!strcmp(t, "pong")) {
        /* keep-alive answer */
    } else if (!strcmp(t, "result")) {
        bool ok = cJSON_IsTrue(cJSON_GetObjectItem(m, "success"));
        if (id == SUB_ID) {
            if (!ok) ESP_LOGE(TAG, "Template subscription rejected: %.200s", s_resp);
        } else {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (ok) s_stat.calls_ok++;
            else s_stat.calls_err++;
            pending_t done = { 0 };
            for (int i = 0; i < 8; i++)
                if (s_pend[i].id == id) { done = s_pend[i]; s_pend[i].id = 0; break; }
            xSemaphoreGive(s_lock);
            if (done.id) {
                ESP_LOGI(TAG, "%s -> %s (%d ms)", done.what, ok ? "ok" : "FAILED",
                         (int)((esp_timer_get_time() - done.t0) / 1000));
            }
            if (!ok) ESP_LOGW(TAG, "Service call failed: %.200s", s_resp);
        }
    }
    cJSON_Delete(m);
}

/* Build and send a call_service message. Runs on the caller's queue task. */
static void do_call(const call_t *c)
{
    char msg[512];
    int id;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    id = s_next_id++;
    xSemaphoreGive(s_lock);
    int len = snprintf(msg, sizeof msg,
                       "{\"id\":%d,\"type\":\"call_service\",\"domain\":\"%s\",\"service\":\"%s\","
                       "\"service_data\":{%s},\"target\":{\"entity_id\":[",
                       id, c->domain, c->service, c->extra);
    const char *p = c->entities;
    bool first = true;
    while (*p && len < (int)sizeof msg - 8) {
        const char *comma = strchr(p, ',');
        int n = comma ? (int)(comma - p) : (int)strlen(p);
        len += snprintf(msg + len, sizeof msg - len, "%s\"%.*s\"", first ? "" : ",", n, p);
        first = false;
        p += n + (comma ? 1 : 0);
    }
    snprintf(msg + len, sizeof msg - len, "]}}");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    pending_t *slot = &s_pend[id % 8];
    slot->id = id;
    slot->t0 = c->queued_us;
    snprintf(slot->what, sizeof slot->what, "%s.%s %.30s", c->domain, c->service, c->entities);
    xSemaphoreGive(s_lock);

    if (!ws_send(msg)) {
        ESP_LOGW(TAG, "Send failed: %s.%s", c->domain, c->service);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_stat.calls_err++;
        xSemaphoreGive(s_lock);
    }
}

static void ha_task(void *arg)
{
    (void)arg;
    bool configured = LCARS_HA_TOKEN[0] != 0;
    if (!configured) ESP_LOGW(TAG, "No Home Assistant token: set LCARS_HA_TOKEN in lcars_secrets.h");
    int64_t next_rssi = 0, next_open = 0, next_ping = 0, last_rx = 0;
    int backoff = 500;   /* first retry fast: boot shows blanks until data */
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
        if (!s_wifi_up || !configured) {
            if (s_ws_ready) ws_close();
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (!s_ws_ready) {
            if (now < next_open) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
            set_link(HA_LINK_CONNECTING, 0);
            if (ws_open()) {
                backoff = 500;
                last_rx = next_ping = esp_timer_get_time() / 1000;
                next_ping += WS_PING_MS;
            } else {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_stat.polls_err++;
                if (s_stat.link != HA_LINK_AUTH_FAILED) s_stat.link = HA_LINK_ERROR;
                xSemaphoreGive(s_lock);
                s_gen++;
                next_open = esp_timer_get_time() / 1000 + backoff;
                if (backoff < 30000) backoff *= 2;
            }
            continue;
        }
        /* wait for data without the lock, so call_task can send meanwhile;
         * read under it, since reading may auto-answer a ping on the socket */
        int n = esp_transport_poll_read(s_ws, 250);
        if (n > 0) {
            xSemaphoreTake(s_wlock, portMAX_DELAY);
            n = ws_read(2000);
            xSemaphoreGive(s_wlock);
        }
        now = esp_timer_get_time() / 1000;
        if (n > 0) {
            last_rx = now;
            handle_msg();
        } else if (n < 0 || now - last_rx > WS_DEAD_MS) {
            ESP_LOGW(TAG, "WebSocket lost (%s, opcode %d), reconnecting", n < 0 ? "read error" : "silent",
                     (int)esp_transport_ws_get_read_opcode(s_ws));
            ws_close();
            set_link(HA_LINK_ERROR, 0);
            s_gen++;
            next_open = now + 1000;
            continue;
        }
        if (now >= next_ping) {
            char ping[48];
            xSemaphoreTake(s_lock, portMAX_DELAY);
            int id = s_next_id++;
            xSemaphoreGive(s_lock);
            snprintf(ping, sizeof ping, "{\"id\":%d,\"type\":\"ping\"}", id);
            ws_send(ping);
            next_ping = now + WS_PING_MS;
        }
    }
}

/* Service calls are taken from the queue on their own task so a tap never
 * waits for ha_task, which is usually blocked reading the socket. */
static void call_task(void *arg)
{
    (void)arg;
    for (;;) {
        call_t c;
        if (xQueueReceive(s_calls, &c, portMAX_DELAY) != pdTRUE) continue;
        if (s_ws_ready) do_call(&c);
        else ESP_LOGW(TAG, "Dropped %s.%s: link not ready", c.domain, c.service);
    }
}

esp_err_t lcars_ha_esp_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_wlock = xSemaphoreCreateMutex();
    s_calls = xQueueCreate(12, sizeof(call_t));
    s_val = heap_caps_calloc(HK_COUNT, VAL_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_resp = heap_caps_malloc(RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_lock || !s_wlock || !s_calls || !s_val || !s_resp || !build_subscription()) {
        ESP_LOGE(TAG, "out of memory");
        return ESP_ERR_NO_MEM;
    }
    parse_url();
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
