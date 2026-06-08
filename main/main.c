/* ESP32-S3 Gamepad Physical Relay
 *
 * 流程: WiFi UDP 接收 -> 解析 BT(0x42) / Xbox(>=20) 包 -> 写入 HID gamepad 报告 ->
 *       通过 BLE HID Gamepad 呈现给 Mac (无线, macOS 蓝牙配对)
 *
 * 可选: #define USE_USB_HID 启用 TinyUSB USB HID 作为后备
 *
 * 临时: 关 WiFi 验证 BLE 广播本身 (见下方 #define)
 */

// #define SKIP_WIFI_FOR_BLE_TEST
#define USE_USB_HID

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_system.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "esp_wifi.h"

#include "lwip/sockets.h"

#ifdef USE_USB_HID
#include "tinyusb.h"
#include "class/hid/hid_device.h"
#include "usb_descriptors.h"

/* 直接引用 usb_descriptors.c 里的描述符 (在 .c 里是非 static 全局)
 * 仅 USB 模式需要; BLE 不需要 */
extern const tusb_desc_device_t desc_device;
extern const char *gp_string_desc_arr[];
#endif

/* BLE HID gamepad (替代 USB) */
#include "ble_gamepad.h"

/* Configure these in code for quick tests, or override them with compiler definitions. */
#ifndef WIFI_SSID
#define WIFI_SSID       "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS       "YOUR_WIFI_PASSWORD"
#endif
#define WIFI_MAX_RETRY  5

#define UDP_PORT        9999
#define UDP_RX_BUF_SZ   64
#define UDP_RCVBUF_SZ   2048
#define HID_REPORT_INTERVAL_MS 4

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char *TAG = "gp_relay";
static EventGroupHandle_t s_wifi_event_group = NULL;
static int s_retry_num = 0;

/* 全局 HID 报告: UDP 任务写入, HID 任务按固定频率发送 */
static gp_hid_report_t g_report;
static portMUX_TYPE g_report_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_udp_pkt_count = 0;
static volatile uint32_t s_hid_report_count = 0;

/* ------- WiFi 事件 ------- */
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num < WIFI_MAX_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGW(TAG, "retry to connect to AP (%d/%d)", s_retry_num, WIFI_MAX_RETRY);
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGW(TAG, "WiFi disconnected");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *) event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void) {
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t inst_any;
    esp_event_handler_instance_t inst_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler, NULL, &inst_any));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler, NULL, &inst_got_ip));

    wifi_config_t wifi_config = { 0 };
    strncpy((char *) wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *) wifi_config.sta.password, WIFI_PASS, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "WiFi init done, waiting for connection...");

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, portMAX_DELAY);
    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi connected to %s", WIFI_SSID);
        esp_err_t ps_err = esp_wifi_set_ps(WIFI_PS_NONE);
        if (ps_err == ESP_OK) {
            ESP_LOGI(TAG, "WiFi power save disabled");
        } else {
            ESP_LOGW(TAG, "esp_wifi_set_ps(WIFI_PS_NONE) failed: %s", esp_err_to_name(ps_err));
        }
    } else if (bits & WIFI_FAIL_BIT) {
        ESP_LOGE(TAG, "WiFi connect failed to %s (max retries).", WIFI_SSID);
    } else {
        ESP_LOGE(TAG, "WiFi unexpected event");
    }
}

/* ------- 协议 -> HID report 转换 ------- */

/* BT 14 字节包 (magic 0x42) */
static inline int8_t sat_s8(int v) {
    if (v >  127) return  127;
    if (v < -127) return -127;
    return (int8_t) v;
}

static void store_report(const gp_hid_report_t *report) {
    portENTER_CRITICAL(&g_report_mux);
    g_report = *report;
    portEXIT_CRITICAL(&g_report_mux);
}

static gp_hid_report_t load_report(void) {
    gp_hid_report_t report;
    portENTER_CRITICAL(&g_report_mux);
    report = g_report;
    portEXIT_CRITICAL(&g_report_mux);
    return report;
}

static void apply_bt_packet(const uint8_t *d) {
    gp_hid_report_t report = { 0 };
    int16_t lx = (int16_t) (d[1]  | (d[2]  << 8));
    int16_t ly = (int16_t) (d[3]  | (d[4]  << 8));
    int16_t rx = (int16_t) (d[5]  | (d[6]  << 8));
    int16_t ry = (int16_t) (d[7]  | (d[8]  << 8));
    uint8_t lt = d[9];
    uint8_t rt = d[10];
    uint16_t btn = (uint16_t) (d[11] | (d[12] << 8));
    uint8_t dpad = d[13];

    report.x  = (int8_t) (lx >> 8);
    report.y  = (int8_t) (ly >> 8);
    report.z  = (int8_t) (rx >> 8);
    report.rz = (int8_t) (ry >> 8);
    /* 0..255 扳机 -> signed -127..127 (HID LOGICAL_MIN=-127, 所以不用 -128) */
    report.rx = sat_s8((int) lt - 128);
    report.ry = sat_s8((int) rt - 128);
    report.hat     = dpad;
    report.buttons = btn;
    store_report(&report);
}

/* Xbox One 20 字节原始 HID 包 */
static const uint8_t xbox_dpad_to_hat[16] = {
    0,  /* 0 center */
    1,  /* 1 N  */
    3,  /* 2 E  */
    4,  /* 3 SE */
    5,  /* 4 S  */
    6,  /* 5 SW */
    7,  /* 6 W  */
    8,  /* 7 NW */
    2,  /* 8 NE */
    0, 0, 0, 0, 0, 0, 0
};

static void apply_xbox_packet(const uint8_t *d) {
    gp_hid_report_t report = { 0 };
    uint8_t btn_1 = d[2];
    uint8_t btn_2 = d[3];
    int lx = (int16_t) (d[8]  | (d[9]  << 8));
    int ly = (int16_t) (d[10] | (d[11] << 8));
    int rx = (int16_t) (d[12] | (d[13] << 8));
    int ry = (int16_t) (d[14] | (d[15] << 8));
    int lt_raw = (uint16_t) (d[4] | (d[5] << 8));   /* 0..1023 */
    int rt_raw = (uint16_t) (d[6] | (d[7] << 8));

    report.x  = (int8_t) (lx >> 8);
    report.y  = (int8_t) (ly >> 8);
    report.z  = (int8_t) (rx >> 8);
    report.rz = (int8_t) (ry >> 8);
    report.rx = sat_s8((lt_raw >> 2) - 128);  /* 0..1023 -> -128..127 (clamp 到 -127) */
    report.ry = sat_s8((rt_raw >> 2) - 128);

    report.hat = xbox_dpad_to_hat[btn_1 & 0x0F];

    uint16_t buttons = 0;
    if (btn_2 & 0x10) buttons |= (1 << 0);   /* A     */
    if (btn_2 & 0x20) buttons |= (1 << 1);   /* B     */
    if (btn_2 & 0x08) buttons |= (1 << 2);   /* X     */
    if (btn_2 & 0x04) buttons |= (1 << 3);   /* Y     */
    if (btn_2 & 0x40) buttons |= (1 << 4);   /* L1    */
    if (btn_2 & 0x80) buttons |= (1 << 5);   /* R1    */
    if (btn_1 & 0x10) buttons |= (1 << 10);  /* L3    */
    if (btn_1 & 0x20) buttons |= (1 << 11);  /* R3    */
    if (btn_1 & 0x40) buttons |= (1 << 8);   /* SELECT*/
    if (btn_1 & 0x80) buttons |= (1 << 9);   /* START */
    if (btn_2 & 0x01) buttons |= (1 << 12);  /* GUIDE */
    report.buttons = buttons;
    store_report(&report);
}

/* ------- UDP server ------- */
static void udp_server_task(void *pvParameters) {
    uint8_t rx_buffer[UDP_RX_BUF_SZ];
    struct sockaddr_in dest_addr = { 0 };
    dest_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(UDP_PORT);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "socket() failed: %d", errno);
        vTaskDelete(NULL);
        return;
    }
    int rcvbuf = UDP_RCVBUF_SZ;
    if (setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) < 0) {
        ESP_LOGW(TAG, "setsockopt(SO_RCVBUF) failed: %d", errno);
    }
    if (bind(sock, (struct sockaddr *) &dest_addr, sizeof(dest_addr)) < 0) {
        ESP_LOGE(TAG, "bind() failed: %d", errno);
        close(sock);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "UDP server listening on port %d", UDP_PORT);

    uint32_t pkt_count = 0;
    uint32_t last_log = 0;
    while (1) {
        struct sockaddr_in6 source_addr = { 0 };
        socklen_t socklen = sizeof(source_addr);
        int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer), 0,
                           (struct sockaddr *) &source_addr, &socklen);
        if (len < 0) {
            ESP_LOGE(TAG, "recvfrom failed: %d", errno);
            continue;
        }

        pkt_count++;
        const uint8_t *d = rx_buffer;
        if (len >= 14 && d[0] == 0x42) {
            apply_bt_packet(d);
        } else if (len >= 20) {
            apply_xbox_packet(d);
        } else {
            /* 0x50 心跳 / 未知 -> 跳过 */
            continue;
        }
        s_udp_pkt_count = pkt_count;

        uint32_t now = xTaskGetTickCount();
        if (now - last_log > pdMS_TO_TICKS(2000)) {
            last_log = now;
            gp_hid_report_t report = load_report();
            ESP_LOGI(TAG, "UDP #%lu  x=%4d y=%4d z=%4d rz=%4d rx=%4d ry=%4d hat=%2u btn=0x%04x",
                      (unsigned long) pkt_count,
                      report.x, report.y, report.z, report.rz,
                      report.rx, report.ry, report.hat, report.buttons);
        }
    }
    close(sock);
    vTaskDelete(NULL);
}

static void hid_report_task(void *pvParameters) {
    (void) pvParameters;
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t last_log = 0;
    while (1) {
        gp_hid_report_t report = load_report();

#ifdef USE_USB_HID
        if (tud_mounted() && tud_hid_ready()) {
            tud_hid_report(0, (const void *) &report, sizeof(report));
            s_hid_report_count++;
        }
#else
        if (ble_gamepad_connected()) {
            ble_gamepad_send_report((const gp_hid_report_t *) &report);
            s_hid_report_count++;
        }
#endif

        uint32_t now = xTaskGetTickCount();
        if (now - last_log > pdMS_TO_TICKS(2000)) {
            last_log = now;
            ESP_LOGI(TAG, "HID reports=%lu udp=%lu",
                     (unsigned long) s_hid_report_count,
                     (unsigned long) s_udp_pkt_count);
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(HID_REPORT_INTERVAL_MS));
    }
}

#ifdef USE_USB_HID
/* ------- TinyUSB 回调 ------- */

/* 主机收到 HID 报告后回调 (本工程不需要, 留空) */
void tud_hid_report_complete_cb(uint8_t itf, uint8_t const *report, uint8_t len) {
    (void) itf; (void) report; (void) len;
}

/* 主机发 GET_REPORT 请求 (极少发生, 返回最近一份) */
uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t report_id,
                                hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen) {
    (void) itf; (void) report_id; (void) report_type; (void) buffer; (void) reqlen;
    return 0;
}

/* 主机 SET_REPORT (本工程不接收主机下行) */
void tud_hid_set_report_cb(uint8_t itf, uint8_t report_id,
                            hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize) {
    (void) itf; (void) report_id; (void) report_type; (void) buffer; (void) bufsize;
}
#endif

/* ------- 启动 ------- */
void app_main(void) {
    ESP_LOGI(TAG, "==== Gamepad Physical Relay (ESP32-S3) ====");

    /* 1. NVS (WiFi + BLE 都需要) */
    ESP_ERROR_CHECK(nvs_flash_init());

#ifdef USE_USB_HID
    /* 2a. TinyUSB HID 设备 (可选, 默认切到 BLE) */
    tinyusb_config_t tusb_cfg = {
        .descriptor = (tusb_desc_device_t *) &desc_device,
        .string_descriptor = (const char **) gp_string_desc_arr,
        .external_phy = false,
    };
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    ESP_LOGI(TAG, "TinyUSB driver installed (HID gamepad)");
#else
    /* 2b. BLE HID Gamepad (新默认) */
    ESP_ERROR_CHECK(ble_gamepad_init());
#endif

    /* 3. 清零初始报告 */
    memset((void *) &g_report, 0, sizeof(g_report));

#ifdef SKIP_WIFI_FOR_BLE_TEST
    ESP_LOGI(TAG, "SKIP_WIFI_FOR_BLE_TEST — BLE only mode, no WiFi");
#else
    /* 4. WiFi STA */
    wifi_init_sta();
#endif

    /* 5. 启动 UDP server + 固定频率 HID report 任务 */
    xTaskCreate(udp_server_task, "udp_server", 4096, NULL, 5, NULL);
    xTaskCreate(hid_report_task, "hid_report", 4096, NULL, 6, NULL);

    ESP_LOGI(TAG, "app_main done; UDP server + HID report tasks running.");
    while (1) { vTaskDelay(pdMS_TO_TICKS(1000)); }
}
