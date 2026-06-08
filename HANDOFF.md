# ESP32-S3 Firmware Handoff

## Project Goal

This firmware is the ESP32-S3 side of Gamepad Physical Relay:

```text
Android phone receives physical gamepad input -> Android sends UDP packets -> ESP32-S3 exposes a HID gamepad to the host
```

The intended use is a low-latency hardware relay path that does not require virtual gamepad drivers on the host.

## Sanitized Public Repo Notes

This repository is prepared for public GitHub upload.

- Real Wi-Fi SSID and password were removed from `main/main.c`.
- Local absolute paths were removed from documentation.
- Local serial port names were removed from documentation.
- LAN IP addresses were replaced with generic examples.
- Generated `build/` output and generated `sdkconfig` are ignored.
- Device-specific logs and local notes are ignored.

## Current Firmware State

| Area | Status | Notes |
|---|---|---|
| Wi-Fi STA | Implemented | Connects to configured 2.4 GHz AP. |
| UDP server | Implemented | Listens on port `9999`. |
| Android `0x42` parser | Implemented | Converts 14-byte normalized packets to HID reports. |
| Legacy Xbox parser | Implemented | Kept for older raw-HID experiments. |
| USB HID | Implemented | TinyUSB path, currently enabled with `USE_USB_HID`. |
| BLE HID | Experimental | HID path and simple beacon test exist. |
| Heartbeat handling | Implemented | `0x50` packets are ignored. |

## Key Files

```text
CMakeLists.txt
```

ESP-IDF root project file.

```text
sdkconfig.defaults
```

Portable default config for ESP32-S3, BLE, TinyUSB, Wi-Fi, logging, and the custom partition table.

```text
partitions_custom.csv
```

Custom partition table with a 2 MB factory app partition.

```text
main/main.c
```

Main firmware logic: Wi-Fi initialization, UDP receive loop, packet parsing, report storage, HID report loop, TinyUSB callbacks, and `app_main()`.

```text
main/ble_gamepad.c / main/ble_gamepad.h
```

BLE HID gamepad implementation and the shared packed `gp_hid_report_t` structure.

```text
main/usb_descriptors.c / main/usb_descriptors.h
```

USB device, configuration, HID report, and string descriptors.

```text
main/esp_hid_gap.c / main/esp_hid_gap.h
```

BLE GAP helper code copied from Espressif examples and extended with advertising helpers.

```text
main/Kconfig.projbuild
```

TinyUSB HID Kconfig workaround for ESP-IDF v4.4.x.

## Build Commands

Use your local ESP-IDF installation path.

```bash
. /path/to/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
```

Flash with your own serial port:

```bash
idf.py -p /dev/tty.YOUR_ESP32S3_PORT flash monitor
```

## Wi-Fi Configuration

`main/main.c` contains safe placeholders:

```c
#ifndef WIFI_SSID
#define WIFI_SSID       "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS       "YOUR_WIFI_PASSWORD"
#endif
```

For private local builds, either edit those placeholders or pass compiler definitions from your local build setup. Do not commit real credentials.

## Compile-Time Modes

`main/main.c`:

```c
// #define SKIP_WIFI_FOR_BLE_TEST
#define USE_USB_HID
```

- `USE_USB_HID`: routes HID reports through TinyUSB USB HID.
- Without `USE_USB_HID`: routes HID reports through BLE HID.
- `SKIP_WIFI_FOR_BLE_TEST`: skips Wi-Fi for BLE-only advertising tests.

`main/ble_gamepad.c`:

```c
// #define BLE_SIMPLE_SCAN_TEST
```

- `BLE_SIMPLE_SCAN_TEST`: starts a minimal BLE beacon and bypasses the HID stack.

## Packet Handling

### Current Android Packet

The active Android app sends normalized 14-byte packets:

```text
0x42, LX i16, LY i16, RX i16, RY i16, LT u8, RT u8, buttons u16, dpad u8
```

Firmware conversion:

- Sticks are reduced from signed 16-bit to signed 8-bit with `>> 8`.
- Triggers are converted from `0..255` to signed HID axes with `value - 128` and clamped to `-127..127`.
- Buttons and hat are passed through.

### Legacy Packet

Packets with length `>=20` are parsed as a legacy Xbox-style raw HID packet. Keep this only for backward compatibility with earlier experiments.

### Heartbeat Packet

Android heartbeat packets start with `0x50`. The firmware ignores them.

## HID Report Format

The packed HID report is 9 bytes:

```c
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
```

The same structure is used by USB HID and BLE HID.

## Notable Fixes Already Applied

- USB HID report ID mismatch fixed by using `tud_hid_report(0, ...)`.
- Trigger conversion fixed to avoid values outside HID logical minimum `-127`.
- ESP32-S3 flash size defaults set for 16 MB.
- BLE GATTS callback registration added before HID device initialization.
- BLE advertising initialization order aligned with Espressif examples.
- USB device class set at interface level (`bDeviceClass = 0x00`) so host HID drivers can bind correctly.
- TinyUSB HID Kconfig workaround added through `main/Kconfig.projbuild`.

## Known Risks

- BLE HID remains experimental and may require further host-specific pairing and radio validation.
- ESP-IDF v4.4.x TinyUSB callback behavior may require a local IDF patch depending on the exact IDF checkout.
- The HID descriptor uses 8-bit axes. This is adequate for many games but lower resolution than full 16-bit controller reports.
- Rumble, audio, touchpad, and vendor-specific controller features are not implemented.
- Public commits must avoid generated build output because it can contain local paths and hardware details.

## Upload Checklist

- Keep: source files, CMake files, `sdkconfig.defaults`, partition table, README, HANDOFF, `.gitignore`.
- Exclude: `build/`, generated `sdkconfig`, local logs, serial port names, local absolute paths, real Wi-Fi credentials, IDE metadata, `.DS_Store`.
