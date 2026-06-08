/* USB HID Gamepad 描述符实现
 *
 * VID/PID: 使用 Espressif 自有 VID 0x303A + 自定义 PID 0x4016
 *          (Espressif 0x4000-0x40FF 范围是设备例程 / demo 用途)
 *
 * HID 报告布局: 直接采用 TinyUSB 自带 TUD_HID_REPORT_DESC_GAMEPAD 模板
 *   - 4 摇杆轴 + 2 扳机轴 (X/Y/Z/Rz 0x81..0x7F signed, Rx/Ry 同)
 *   - 1 个 4-bit hat (0..8) + 16 按钮 (2 字节)
 *
 * 通过 /dev/cu.usbserial-* 烧录后，插入 Mac USB 口即被识别为 HID 游戏手柄。
 * 之后在 Mac 上：
 *   system_profiler SPUSBDataType  | grep -A 5 "Gamepad Physical Relay"
 * 可以确认枚举。
 */

/* ESP-IDF v4.4.8 的 tinyusb Kconfig 缺失 HID 子菜单, 手动定义
 * (必须在 tinyusb.h 之前, 否则 tusb_config.h 拿不到, CFG_TUD_HID 会被设成 0) */
#ifndef CONFIG_TINYUSB_HID_ENABLED
#define CONFIG_TINYUSB_HID_ENABLED 1
#endif
#ifndef CONFIG_TINYUSB_HID_BUFSIZE
#define CONFIG_TINYUSB_HID_BUFSIZE 64
#endif

#include "usb_descriptors.h"  /* 这个 header 链上 tinyusb.h, 必须放下面 */
#include "class/hid/hid_device.h"

/* ---- 设备描述符 ---- */
tusb_desc_device_t const desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,                  // USB 2.0
    .bDeviceClass       = 0x00,                    // 0x00: class defined at interface level
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,                    // 无 boot protocol
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,

    .idVendor           = 0x303A,                  // Espressif
    .idProduct          = 0x4016,                  // 自定义 PID
    .bcdDevice          = 0x0100,

    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,

    .bNumConfigurations = 0x01
};

uint8_t const * tud_descriptor_device_cb(void) {
    return (uint8_t const *) &desc_device;
}

/* ---- HID 报告描述符 ----
 * 使用 TinyUSB 标准 Gamepad 模板: 16 按钮 + 2 摇杆 + 1 hat/DPAD
 * 字段顺序: | X | Y | Z | Rz | Rx | Ry | hat | buttons(2) |
 *
 * 注: 名字加 gp_ 前缀避免跟 tinyusb_additions 默认的 desc_hid_report 撞符号
 */
uint8_t const gp_desc_hid_report[] = {
    TUD_HID_REPORT_DESC_GAMEPAD()
};

uint8_t const * tud_hid_descriptor_report_cb(uint8_t itf) {
    (void) itf;
    return gp_desc_hid_report;
}

/* ---- 配置描述符 ---- */
enum {
    ITF_NUM_HID,
    ITF_NUM_TOTAL
};

#define  CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
#define EPNUM_HID          0x81

uint8_t const gp_desc_configuration[] = {
    // 配置号, 接口数, 字符串索引, 总长, 属性, 电流(mA)
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),

    // 接口号, 字符串索引, 协议, 报告描述符长, EP IN 地址, 大小, 轮询间隔(ms)
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 0, HID_PROTOCOL_NONE,
                       sizeof(gp_desc_hid_report), EPNUM_HID,
                       CFG_TUD_HID_BUFSIZE, 1)  // 1ms 轮询 ≈ 1000Hz
};

uint8_t const * tud_descriptor_configuration_cb(uint8_t index) {
    (void) index;
    return gp_desc_configuration;
}

/* ---- 字符串描述符 ----
 * 加 gp_ 前缀避免跟默认的 descriptor_str_tinyusb 撞符号 */
char const* gp_string_desc_arr[] = {
    (const char[]) { 0x09, 0x04 },            // 0: 语言 (English)
    "Espressif Systems",                      // 1: 厂商
    "Gamepad Physical Relay (ESP32-S3)",      // 2: 产品
    "GP-RELAY-001",                           // 3: 序列号（占位）
};

static uint16_t _desc_str[32];

uint16_t const* tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void) langid;
    uint8_t chr_count;

    if (index == 0) {
        memcpy(&_desc_str[1], gp_string_desc_arr[0], 2);
        chr_count = 1;
    } else {
        if (index >= sizeof(gp_string_desc_arr) / sizeof(gp_string_desc_arr[0])) {
            return NULL;
        }
        const char* str = gp_string_desc_arr[index];
        chr_count = strlen(str);
        if (chr_count > 31) chr_count = 31;
        for (uint8_t i = 0; i < chr_count; i++) {
            _desc_str[1 + i] = str[i];
        }
    }

    _desc_str[0] = (TUSB_DESC_STRING << 8) | (2 * chr_count + 2);
    return _desc_str;
}
