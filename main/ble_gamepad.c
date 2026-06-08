/* BLE HID Gamepad — 独立于 TinyUSB 的 Bluetooth 无线方案
 *
 * Mac 蓝牙配对后，macOS 识别为标准蓝牙游戏手柄。
 * HID Report 格式跟 USB 版本一致（gp_hid_report_t, 9 字节）。
 *
 * 临时: #define BLE_SIMPLE_SCAN_TEST 绕过 HID 框架, 纯广播测无线电是否工作
 */
// #define BLE_SIMPLE_SCAN_TEST
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_ble_api.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "esp_hid_gap.h"
#include "ble_gamepad.h"

static const char *TAG = "ble_gp";

/* HID Report 描述符 (Raw bytes) — 标准 gamepad, 16 按钮 + 6 轴 + 1 hat
 *
 * 字段与 hid_gamepad_report_t 一致:
 *   | x | y | z | rz | rx | ry | hat | buttons(2) |
 *   = 1 + 1 + 1 + 1 + 1 + 1 + 1 +   2     = 9 bytes
 *
 * 每个轴 signed 8-bit (-127..127)
 * Hat Switch 8 向 (1..8, 0 = centered)
 * 16 个按钮 (bitmask)
 */
static const uint8_t hid_gamepad_report_map[] = {
    0x05, 0x01,        /* Usage Page (Generic Desktop)    */
    0x09, 0x05,        /* Usage (Game Pad)                */
    0xA1, 0x01,        /* Collection (Application)        */
    0x05, 0x01,        /*   Usage Page (Generic Desktop)  */
    0x09, 0x30,        /*   Usage (X)                     */
    0x09, 0x31,        /*   Usage (Y)                     */
    0x09, 0x32,        /*   Usage (Z)                     */
    0x09, 0x33,        /*   Usage (Rx)                    */
    0x09, 0x34,        /*   Usage (Ry)                    */
    0x09, 0x35,        /*   Usage (Rz)                    */
    0x15, 0x81,        /*   Logical Minimum (-127)        */
    0x25, 0x7F,        /*   Logical Maximum ( 127)        */
    0x75, 0x08,        /*   Report Size (8)               */
    0x95, 0x06,        /*   Report Count (6)              */
    0x81, 0x02,        /*   Input (Data,Var,Abs)          */
    0x05, 0x01,        /*   Usage Page (Generic Desktop)  */
    0x09, 0x39,        /*   Usage (Hat Switch)            */
    0x15, 0x01,        /*   Logical Minimum (1)           */
    0x25, 0x08,        /*   Logical Maximum (8)           */
    0x75, 0x08,        /*   Report Size (8)               */
    0x95, 0x01,        /*   Report Count (1)              */
    0x81, 0x02,        /*   Input (Data,Var,Abs)          */
    0x05, 0x09,        /*   Usage Page (Button)           */
    0x19, 0x01,        /*   Usage Minimum (Button 1)      */
    0x29, 0x10,        /*   Usage Maximum (Button 16)     */
    0x15, 0x00,        /*   Logical Minimum (0)           */
    0x25, 0x01,        /*   Logical Maximum (1)           */
    0x75, 0x01,        /*   Report Size (1)               */
    0x95, 0x10,        /*   Report Count (16)             */
    0x81, 0x02,        /*   Input (Data,Var,Abs)          */
    0xC0               /* End Collection                  */
};

/* ================================================================ */

static esp_hidd_dev_t *s_hid_dev = NULL;
static bool s_connected = false;
static esp_hid_raw_report_map_t s_report_map = {
    .data = hid_gamepad_report_map,
    .len  = sizeof(hid_gamepad_report_map),
};

static void ble_hid_event_handler(void *arg, esp_event_base_t event_base,
                                  int32_t event_id, void *event_data)
{
    esp_hidd_event_t event = (esp_hidd_event_t) event_id;
    esp_hidd_event_data_t *param = (esp_hidd_event_data_t *) event_data;

    switch (event) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "BLE HID START — starting advertising");
        ESP_ERROR_CHECK(esp_hid_ble_gap_adv_start());
        ESP_LOGI(TAG, "BLE advertising started (from START event)");
        break;
    case ESP_HIDD_CONNECT_EVENT:
        s_hid_dev = param->connect.dev;
        s_connected = true;
        ESP_LOGI(TAG, "BLE HID connected");
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        s_connected = false;
        s_hid_dev = param->disconnect.dev;
        ESP_LOGI(TAG, "BLE HID disconnected (restarting adv...)");
        esp_hid_ble_gap_adv_start();
        break;
    case ESP_HIDD_STOP_EVENT:
        s_connected = false;
        ESP_LOGI(TAG, "BLE HID stopped");
        break;
    default:
        break;
    }
}

esp_err_t ble_gamepad_init(void)
{
    ESP_LOGI(TAG, "Initialising BLE");

#ifdef BLE_SIMPLE_SCAN_TEST
    /* ---- 极简测试: 跳过 HID 框架, 纯 BLE 广播 beacon ---- */
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());

    /* 设设备名与 flag (Generic Discoverable, BR/EDR Not Supported = 0x06) */
    esp_bt_dev_set_device_name("Gamepad Relay BLE");
    esp_ble_adv_data_t adv_data = {
        .set_scan_rsp = false,
        .include_name = true,
        .include_txpower = true,
        .flag = (0x01 | 0x04),  /* LE General Discoverable + BR/EDR Not Supported */
    };
    ESP_ERROR_CHECK(esp_ble_gap_config_adv_data(&adv_data));

    esp_ble_adv_params_t adv_params = {
        .adv_int_min = 0x20,
        .adv_int_max = 0x40,
        .adv_type = ADV_TYPE_IND,
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .channel_map = ADV_CHNL_ALL,
        .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    };
    ESP_ERROR_CHECK(esp_ble_gap_start_advertising(&adv_params));
    ESP_LOGI(TAG, "BLE SIMPLE BEACON broadcasting. Device: 'Gamepad Relay BLE'");
    s_connected = false;
    return ESP_OK;
    /* ---- 极简测试结束 ---- */
#endif

    /* 1. BLE GAP + Controller + Bluedroid — esp_hid_gap_init 一条龙处理 */
    ESP_ERROR_CHECK(esp_hid_gap_init(HIDD_BLE_MODE));

    /* 1b. 调试: 提升 BLE TX 功率 (ESP32-S3 最大 +9dBm) */
    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, ESP_PWR_LVL_P9);
    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P9);

    /* 2. 配置广播数据 — 必须在 dev_init 之前 (例程顺序) */
    ESP_ERROR_CHECK(esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_GAMEPAD,
                                             "Gamepad Relay BLE"));

    /* 3. 注册 GATT 服务器回调 (例程里必须做, 否则 START event 不会触发) */
    if ((esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler)) != ESP_OK) {
        ESP_LOGE(TAG, "GATTS register callback failed");
        return ESP_FAIL;
    }

    /* 4. HID Device config & init — 这会触发 ESP_HIDD_START_EVENT */
    esp_hid_device_config_t hid_cfg = {
        .vendor_id          = 0x303A,
        .product_id         = 0x4016,
        .version            = 0x0100,
        .device_name        = "Gamepad Relay BLE",
        .manufacturer_name  = "Espressif",
        .serial_number      = "GP-RELAY-BLE",
        .report_maps        = &s_report_map,
        .report_maps_len    = 1,
    };

    ESP_ERROR_CHECK(esp_hidd_dev_init(&hid_cfg,
                                      ESP_HID_TRANSPORT_BLE,
                                      ble_hid_event_handler,
                                      &s_hid_dev));

    ESP_LOGI(TAG, "BLE HID gamepad init done. Waiting for START event...");
    return ESP_OK;
}

/* esp_hid_gap.c 引用了这个函数 — 供一个空实现 (我们不需要 demo task) */
void ble_hid_task_start_up(void)
{
    /* BLE HID 设备的生命周期已在 ble_hid_event_handler 里管理,
     * 不需要额外的 FreeRTOS 任务。留空即跳过。 */
}

bool ble_gamepad_connected(void)
{
    return s_connected && (s_hid_dev != NULL);
}

esp_err_t ble_gamepad_send_report(const gp_hid_report_t *report)
{
    if (!s_connected || s_hid_dev == NULL) return ESP_FAIL;
    return esp_hidd_dev_input_set(s_hid_dev, 0, 0,
                                  (uint8_t *) report, sizeof(*report));
}
