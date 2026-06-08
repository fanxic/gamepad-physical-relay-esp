/* BLE HID Gamepad header
 *
 * 替代 TinyUSB HID 的无线方案:
 *   1. app_main 里 ble_gamepad_init()
 *   2. UDP 收到包后 ble_gamepad_send_report()
 *   3. Mac 蓝牙配对完成
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* 游戏手柄 HID 报告 (9 字节) — 与 TinyUSB 自带的 hid_gamepad_report_t 字段一致
 *   x/y   - 左摇杆 X/Y (signed -127..127)
 *   z/rz  - 右摇杆 X/Y
 *   rx/ry - 模拟扳机 LT/RT (signed -127..127)
 *   hat   - 8 向 DPad (0=centered, 1..8 = 8 directions)
 *   buttons - 16-bit 按键位掩码
 */
typedef struct __attribute__((packed)) {
    int8_t  x;
    int8_t  y;
    int8_t  z;
    int8_t  rz;
    int8_t  rx;
    int8_t  ry;
    uint8_t hat;
    uint16_t buttons;
} gp_hid_report_t;

esp_err_t ble_gamepad_init(void);
bool ble_gamepad_connected(void);
esp_err_t ble_gamepad_send_report(const gp_hid_report_t *report);
