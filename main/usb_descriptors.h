/* USB descriptors for HID Gamepad device */
#ifndef USB_DESCRIPTORS_H
#define USB_DESCRIPTORS_H

#include "tinyusb.h"
#include "class/hid/hid.h"   /* 自带 hid_gamepad_report_t 定义 */

/* 不使用 Report ID (tud_hid_report(0, ...)), 报告固定 9 字节 */
/* hid_gamepad_report_t 直接复用 tinyusb 自带定义 (字段一致)
 *   x/y   - 左摇杆 X/Y
 *   z/rz  - 右摇杆 X/Y
 *   rx/ry - 模拟扳机 (我们映射 LT/RT 0..255 -> signed -127..127)
 *   hat   - 8 向 DPad (0=centered, 1..8 = 8 directions)
 *   buttons - 16-bit 按键位掩码
 */

#endif
