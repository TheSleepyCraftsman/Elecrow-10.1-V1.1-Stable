/*
 * Zigbee Gateway Component
 *
 * Zigbee Coordinator running on ESP32-P4, using the ESP32-H2 as
 * a Radio Co-Processor (RCP) via UART2.
 *
 * Hardware (Elecrow CrowPanel Advanced 10.1" V1.1 schematic):
 *   P4 GPIO 53 (TXD2) -> H2 GPIO 24 (U1RXD)   [UART TX to H2]
 *   P4 GPIO 54 (RXD2) -> H2 GPIO 23 (U1TXD)   [UART RX from H2]
 *   P4 GPIO  9        -> H2 GPIO  9 (IO9/BOOT) [H2 boot strapping]
 *   H2 EN             -> not wired (pulled to 3.3V)
 */

#include "zigbee_gateway.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "string.h"

#if CONFIG_ZIGBEE_GATEWAY_ENABLED

#include "esp_zigbee_core.h"
#include "ezbee/zcl/zcl_core.h"
#include "ezbee/zcl/zcl_common.h"

static const char *TAG = "ZB_GW";

/* ------------------------------------------------------------------ */
/*  Internal state                                                       */
/* ------------------------------------------------------------------ */

static bool s_running = false;
static uint8_t  s_channel = 0;
static uint16_t s_pan_id  = 0;

static zb_gw_device_t  s_devices[ZB_GW_MAX_DEVICES];
static uint8_t         s_device_count = 0;
static SemaphoreHandle_t s_device_mutex = NULL;

static zb_gw_device_joined_cb_t s_join_cb  = NULL;
#define ZB_GW_NVS_NAMESPACE "zb_gw_devs"
#define ZB_GW_NVS_KEY_COUNT "count"
#define ZB_GW_NVS_KEY_DEVS  "devices"

static void save_devices_to_nvs(void)
{
    nvs_handle_t handle;
    if (nvs_open(ZB_GW_NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, ZB_GW_NVS_KEY_COUNT, s_device_count);
        if (s_device_count > 0) {
            nvs_set_blob(handle, ZB_GW_NVS_KEY_DEVS, s_devices, sizeof(zb_gw_device_t) * s_device_count);
        } else {
            nvs_erase_key(handle, ZB_GW_NVS_KEY_DEVS);
        }
        nvs_commit(handle);
        nvs_close(handle);
        ESP_LOGI(TAG, "Saved %d paired devices to NVS", s_device_count);
    }
}

static void load_devices_from_nvs(void)
{
    nvs_handle_t handle;
    if (nvs_open(ZB_GW_NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        uint8_t count = 0;
        if (nvs_get_u8(handle, ZB_GW_NVS_KEY_COUNT, &count) == ESP_OK && count > 0 && count <= ZB_GW_MAX_DEVICES) {
            size_t size = sizeof(zb_gw_device_t) * count;
            if (nvs_get_blob(handle, ZB_GW_NVS_KEY_DEVS, s_devices, &size) == ESP_OK) {
                s_device_count = count;
                ESP_LOGI(TAG, "Loaded %d paired devices from NVS", s_device_count);
            }
        }
        nvs_close(handle);
    }
}

static zb_gw_device_left_cb_t   s_leave_cb = NULL;

static void start_commissioning_wrapper(uint8_t mode_mask)
{
    esp_zb_bdb_start_top_level_commissioning(mode_mask);
}

static void bind_device_clusters(uint16_t short_addr, esp_zb_ieee_addr_t ieee_addr)
{
    esp_zb_ieee_addr_t coord_ieee = { 0 };
    esp_zb_get_long_address(coord_ieee);

    uint16_t clusters[] = {
        ESP_ZB_ZCL_CLUSTER_ID_ON_OFF,
        ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
        0x0012,
        ESP_ZB_ZCL_CLUSTER_ID_IAS_ZONE,
        0xEF00,
        0xE001
    };

    for (uint8_t ep = 1; ep <= 4; ep++) {
        for (int c = 0; c < sizeof(clusters) / sizeof(clusters[0]); c++) {
            esp_zb_zdo_bind_req_param_t bind_req = { 0 };
            memcpy(bind_req.src_address, ieee_addr, sizeof(esp_zb_ieee_addr_t));
            bind_req.src_endp = ep;
            bind_req.cluster_id = clusters[c];
            bind_req.dst_addr_mode = ESP_ZB_ZDO_BIND_DST_ADDR_MODE_64_BIT_EXTENDED;
            memcpy(bind_req.dst_address_u.addr_long, coord_ieee, sizeof(esp_zb_ieee_addr_t));
            bind_req.dst_endp = 1;
            bind_req.req_dst_addr = short_addr;

            esp_zb_zdo_device_bind_req(&bind_req, NULL, NULL);
        }
    }
    ESP_LOGI(TAG, "Sent cluster binding requests to device 0x%04X (EP 1-4)", short_addr);
}

static void register_coordinator_endpoints(void)
{
    esp_zb_ep_list_t *ep_list = esp_zb_ep_list_create();

    /* Create cluster list for Endpoint 1 */
    esp_zb_cluster_list_t *cluster_list = esp_zb_zcl_cluster_list_create();

    /* Basic Server */
    esp_zb_basic_cluster_cfg_t basic_cfg = {
        .power_source = ESP_ZB_ZCL_BASIC_POWER_SOURCE_MAINS_SINGLE_PHASE,
    };
    esp_zb_cluster_list_add_basic_cluster(cluster_list, esp_zb_basic_cluster_create(&basic_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    /* Identify Server */
    esp_zb_identify_cluster_cfg_t identify_cfg = {
        .identify_time = 0,
    };
    esp_zb_cluster_list_add_identify_cluster(cluster_list, esp_zb_identify_cluster_create(&identify_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    /* On/Off Server & Client */
    esp_zb_on_off_cluster_cfg_t on_off_cfg = { .on_off = false };
    esp_zb_cluster_list_add_on_off_cluster(cluster_list, esp_zb_on_off_cluster_create(&on_off_cfg), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_cluster_list_add_on_off_cluster(cluster_list, esp_zb_on_off_cluster_create(NULL), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);

    esp_zb_endpoint_config_t ep_config = {
        .endpoint = 1,
        .app_profile_id = ESP_ZB_AF_HA_PROFILE_ID,
        .app_device_id = ESP_ZB_HA_REMOTE_CONTROL_DEVICE_ID,
        .app_device_version = 0,
    };

    esp_zb_ep_list_add_ep(ep_list, cluster_list, ep_config);
    esp_zb_device_register(ep_list);
    ESP_LOGI(TAG, "Registered Coordinator Gateway endpoint 1 with standard cluster support");
}

/* ------------------------------------------------------------------ */
/*  Zigbee stack signal handler                                          */
/* ------------------------------------------------------------------ */

void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal_message)
{
    uint32_t *p_sg_p = signal_message->p_app_signal;
    esp_err_t err_status = signal_message->esp_err_status;
    esp_zb_app_signal_type_t sig_type = *p_sg_p;

    switch (sig_type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        ESP_LOGI(TAG, "Zigbee stack initialised, forming network...");
        esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
        break;

    case ESP_ZB_BDB_SIGNAL_FORMATION:
        if (err_status == ESP_OK) {
            s_channel = esp_zb_get_current_channel();
            s_pan_id  = esp_zb_get_pan_id();
            s_running = true;
            ESP_LOGI(TAG, "Network formed: PAN ID 0x%04x, channel %d",
                     s_pan_id, s_channel);
            /* Open network for 3 minutes on first start */
            esp_zb_bdb_open_network(180);
        } else {
            ESP_LOGE(TAG, "Network formation failed (0x%02x), retrying...", err_status);
            esp_zb_scheduler_alarm(
                start_commissioning_wrapper,
                ESP_ZB_BDB_MODE_NETWORK_FORMATION, 1000);
        }
        break;

    case ESP_ZB_BDB_SIGNAL_STEERING:
        if (err_status == ESP_OK) {
            ESP_LOGI(TAG, "Network steering started — ready for device joins");
        }
        break;

    case ESP_ZB_NWK_SIGNAL_PERMIT_JOIN_STATUS:
        if (err_status == ESP_OK) {
            uint8_t open = *(uint8_t *)esp_zb_app_signal_get_params(p_sg_p);
            ESP_LOGI(TAG, "Network %s", open ? "OPEN for joins" : "CLOSED");
        }
        break;

    case ESP_ZB_ZDO_SIGNAL_DEVICE_ANNCE: {
        esp_zb_zdo_signal_device_annce_params_t *dev =
            (esp_zb_zdo_signal_device_annce_params_t *)
            esp_zb_app_signal_get_params(p_sg_p);

        ESP_LOGI(TAG, "Device joined: short=0x%04x, IEEE: %02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x",
                 dev->device_short_addr,
                 dev->ieee_addr[7], dev->ieee_addr[6], dev->ieee_addr[5], dev->ieee_addr[4],
                 dev->ieee_addr[3], dev->ieee_addr[2], dev->ieee_addr[1], dev->ieee_addr[0]);

        /* Register or update existing device */
        if (xSemaphoreTake(s_device_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            bool found = false;
            for (int i = 0; i < s_device_count; i++) {
                if (s_devices[i].short_addr == dev->device_short_addr ||
                    memcmp(s_devices[i].ieee_addr, dev->ieee_addr, 8) == 0) {
                    s_devices[i].short_addr = dev->device_short_addr;
                    memcpy(s_devices[i].ieee_addr, dev->ieee_addr, 8);
                    s_devices[i].online = true;
                    s_devices[i].endpoint = 1;
                    found = true;
                    if (s_join_cb) s_join_cb(&s_devices[i]);
                    break;
                }
            }
            if (!found && s_device_count < ZB_GW_MAX_DEVICES) {
                zb_gw_device_t *d = &s_devices[s_device_count++];
                memset(d, 0, sizeof(*d));
                d->short_addr = dev->device_short_addr;
                memcpy(d->ieee_addr, dev->ieee_addr, 8);
                d->endpoint = 1;
                d->online = true;
                snprintf(d->name, sizeof(d->name), "Device 0x%04x",
                         dev->device_short_addr);
                if (s_join_cb) s_join_cb(d);
            }
            save_devices_to_nvs();
            xSemaphoreGive(s_device_mutex);
        }
        break;
    }

    default:
        ESP_LOGD(TAG, "Signal: %s (0x%x), status: %s",
                 esp_zb_zdo_signal_to_string(sig_type), sig_type,
                 esp_err_to_name(err_status));
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  Raw ZCL Packet Sniffer Handler                                   */
/* ------------------------------------------------------------------ */

static bool zb_raw_frame_handler(const ezb_zcl_raw_frame_t *raw_frame)
{
    if (!raw_frame || !raw_frame->header) {
        return false;
    }

    const ezb_zcl_cmd_hdr_t *hdr = raw_frame->header;
    uint16_t short_addr = hdr->src_addr.u.short_addr;
    uint8_t ep = hdr->src_ep;
    uint16_t cluster = hdr->cluster_id;
    uint8_t cmd = hdr->cmd_id;

    ESP_LOGI("ZB_BTN", "==================================================");
    ESP_LOGI("ZB_BTN", "🟢 [BUTTON / PACKET EVENT] Dev: 0x%04X, EP: %d, Cluster: 0x%04X, Cmd: 0x%02X, RSSI: %d dBm",
             short_addr, ep, cluster, cmd, hdr->rssi);
    if (raw_frame->payload_length > 0 && raw_frame->payload) {
        ESP_LOG_BUFFER_HEX_LEVEL("   Raw Payload", raw_frame->payload, raw_frame->payload_length, ESP_LOG_INFO);
    }
    ESP_LOGI("ZB_BTN", "==================================================");

    return false;
}

/* ------------------------------------------------------------------ */
/*  ZCL Action / Button Event Handler                                */
/* ------------------------------------------------------------------ */

static esp_err_t zb_action_handler(esp_zb_core_action_callback_id_t callback_id, const void *message)
{
    switch (callback_id) {
    case ESP_ZB_CORE_REPORT_ATTR_CB_ID: {
        esp_zb_zcl_report_attr_message_t *msg = (esp_zb_zcl_report_attr_message_t *)message;
        if (msg) {
            uint32_t val = 0;
            if (msg->attribute.data.size > 0 && msg->attribute.data.size <= 4 && msg->attribute.data.value) {
                memcpy(&val, msg->attribute.data.value, msg->attribute.data.size);
            }
            ESP_LOGI("ZB_BTN", "==================================================");
            ESP_LOGI("ZB_BTN", "🟢 [ZIGBEE EVENT] Device: 0x%04X, Endpoint: %d",
                     msg->src_address.u.short_addr, msg->src_endpoint);
            ESP_LOGI("ZB_BTN", "   Cluster: 0x%04X, Attribute: 0x%04X, Value: %lu (0x%lX)",
                     msg->cluster, msg->attribute.id, val, val);

            if (msg->cluster == 0x0006) {
                ESP_LOGI("ZB_BTN", "👉 Button %d Pressed! (On/Off Toggle, val=%lu)", msg->src_endpoint, val);
            } else if (msg->cluster == 0x0012) {
                const char *action_str = (val == 1) ? "Single Click" :
                                         (val == 2) ? "Double Click" :
                                         (val == 3) ? "Long Press / Hold" : "Press Event";
                ESP_LOGI("ZB_BTN", "👉 Button %d Event: [%s] (Multistate Input=%lu)",
                         msg->src_endpoint, action_str, val);
            } else if (msg->cluster == 0x0001) {
                ESP_LOGI("ZB_BTN", "🔋 Battery Report from Device 0x%04X (Attr: 0x%04X, Val: %lu)",
                         msg->src_address.u.short_addr, msg->attribute.id, val);
            }
            ESP_LOGI("ZB_BTN", "==================================================");
        }
        break;
    }
    case ESP_ZB_CORE_CMD_CUSTOM_CLUSTER_REQ_CB_ID: {
        esp_zb_zcl_custom_cluster_command_message_t *msg = (esp_zb_zcl_custom_cluster_command_message_t *)message;
        if (msg) {
            ESP_LOGI("ZB_BTN", "==================================================");
            ESP_LOGI("ZB_BTN", "🟢 [SCENE / BUTTON COMMAND] Device: 0x%04X, Endpoint: %d",
                     msg->info.src_address.u.short_addr, msg->info.src_endpoint);
            ESP_LOGI("ZB_BTN", "   Cluster: 0x%04X, Command: 0x%02X, DataLen: %d",
                     msg->info.cluster, msg->info.command.id, msg->data.size);
            if (msg->data.size > 0 && msg->data.value) {
                ESP_LOG_BUFFER_HEX_LEVEL("   Raw Payload", msg->data.value, msg->data.size, ESP_LOG_INFO);
            }
            ESP_LOGI("ZB_BTN", "==================================================");
        }
        break;
    }
    case ESP_ZB_CORE_CMD_IAS_ZONE_ZONE_STATUS_CHANGE_NOT_ID: {
        esp_zb_zcl_ias_zone_status_change_notification_message_t *msg =
            (esp_zb_zcl_ias_zone_status_change_notification_message_t *)message;
        if (msg) {
            ESP_LOGI("ZB_BTN", "🟢 [IAS ZONE TRIGGER] Device: 0x%04X, ZoneStatus: 0x%04X",
                     msg->info.src_address.u.short_addr, msg->zone_status);
        }
        break;
    }
    case ESP_ZB_CORE_CMD_DEFAULT_RESP_CB_ID: {
        esp_zb_zcl_cmd_default_resp_message_t *msg = (esp_zb_zcl_cmd_default_resp_message_t *)message;
        if (msg) {
            ESP_LOGD("ZB_BTN", "ZCL Default Resp: Dev 0x%04X, EP %d, Cluster 0x%04X, Cmd 0x%02X, Status 0x%02X",
                     msg->info.src_address.u.short_addr, msg->info.src_endpoint,
                     msg->info.cluster, msg->resp_to_cmd, msg->status_code);
        }
        break;
    }
    default:
        ESP_LOGD("ZB_BTN", "ZCL Action ID: 0x%04X", callback_id);
        break;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/*  Zigbee task                                                          */
/* ------------------------------------------------------------------ */

static void zigbee_task(void *pvParameters)
{
    /* New 2.x config structure */
    esp_zigbee_config_t config = {
        .device_config = {
            .device_type = EZB_NWK_DEVICE_TYPE_COORDINATOR,
            .install_code_policy = false,
            .zczr_config = {
                .max_children = 32,
            },
        },
        .platform_config = {
            .storage_partition_name = "nvs",
            .radio_config = {
                .radio_mode = ESP_ZIGBEE_RADIO_MODE_UART_RCP,
                .radio_uart_config = {
                    .port   = UART_NUM_2,
                    .rx_pin = 54,           /* P4 RXD2 <- H2 GPIO 23 (U1TXD) */
                    .tx_pin = 53,           /* P4 TXD2 -> H2 GPIO 24 (U1RXD) */
                    .uart_config = {
                        .baud_rate  = 460800,
                        .data_bits  = UART_DATA_8_BITS,
                        .parity     = UART_PARITY_DISABLE,
                        .stop_bits  = UART_STOP_BITS_1,
                        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
                        .source_clk = UART_SCLK_DEFAULT,
                    },
                },
            },
        },
    };

    ESP_ERROR_CHECK(esp_zigbee_init(&config));

    /* Allow standard Zigbee 3.0 battery devices (Tuya, Sonoff, Aqara) */
    esp_zb_secur_link_key_exchange_required_set(false);
    esp_zb_secur_ic_only_enable(false);

    /* Register raw ZCL frame sniffer to capture all button presses */
    ezb_zcl_raw_command_handler_register(zb_raw_frame_handler);

    /* Register core ZCL action handler for button press and sensor events */
    esp_zb_core_action_handler_register(zb_action_handler);

    /* Use all channels (11-26), let stack pick the best */
    esp_zb_set_channel_mask(ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK);

    register_coordinator_endpoints();
    ESP_LOGI(TAG, "Starting Zigbee coordinator on UART2 TX=%d RX=%d", 53, 54);
    ESP_ERROR_CHECK(esp_zb_start(false));
    esp_zb_stack_main_loop();

    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                           */
/* ------------------------------------------------------------------ */

esp_err_t zigbee_gateway_start(void)
{
    s_device_mutex = xSemaphoreCreateMutex();
    if (!s_device_mutex) return ESP_ERR_NO_MEM;

    memset(s_devices, 0, sizeof(s_devices));
    s_device_count = 0;
    load_devices_from_nvs();

    BaseType_t ret = xTaskCreatePinnedToCore(zigbee_task, "zigbee_gw", 8192, NULL,
                                             5, NULL, 1);
    if (ret != pdPASS) return ESP_FAIL;

    ESP_LOGI(TAG, "Zigbee gateway component started");
    return ESP_OK;
}

void zigbee_gateway_set_join_callback(zb_gw_device_joined_cb_t cb)
{
    s_join_cb = cb;
}

void zigbee_gateway_set_leave_callback(zb_gw_device_left_cb_t cb)
{
    s_leave_cb = cb;
}

esp_err_t zigbee_gateway_open_network(uint8_t duration_seconds)
{
    if (!s_running) return ESP_ERR_INVALID_STATE;
    esp_zb_bdb_open_network(duration_seconds);
    return ESP_OK;
}

esp_err_t zigbee_gateway_get_devices(zb_gw_device_t *devices, uint8_t *count)
{
    if (!devices || !count) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_device_mutex, pdMS_TO_TICKS(100)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    memcpy(devices, s_devices, s_device_count * sizeof(zb_gw_device_t));
    *count = s_device_count;
    xSemaphoreGive(s_device_mutex);
    return ESP_OK;
}

uint8_t zigbee_gateway_get_channel(void)   { return s_channel; }
uint16_t zigbee_gateway_get_pan_id(void)   { return s_pan_id;  }
bool zigbee_gateway_is_running(void)       { return s_running;  }

#else /* CONFIG_ZIGBEE_GATEWAY_ENABLED not set */

/* Stub implementations so the rest of the project compiles without Zigbee */
esp_err_t zigbee_gateway_start(void)                                { return ESP_ERR_NOT_SUPPORTED; }
void zigbee_gateway_set_join_callback(zb_gw_device_joined_cb_t cb)  { }
void zigbee_gateway_set_leave_callback(zb_gw_device_left_cb_t cb)   { }
esp_err_t zigbee_gateway_open_network(uint8_t d)                    { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t zigbee_gateway_get_devices(zb_gw_device_t *d, uint8_t *c){ return ESP_ERR_NOT_SUPPORTED; }
uint8_t  zigbee_gateway_get_channel(void)                           { return 0; }
uint16_t zigbee_gateway_get_pan_id(void)                            { return 0; }
bool zigbee_gateway_is_running(void)                                 { return false; }

#endif /* CONFIG_ZIGBEE_GATEWAY_ENABLED */
