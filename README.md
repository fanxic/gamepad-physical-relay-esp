# Gamepad Physical Relay ESP Firmware

ESP32-S3 firmware for the Gamepad Physical Relay project. It receives normalized gamepad packets over UDP and exposes them to a host as a HID gamepad through USB HID or BLE HID experiments.

```text
Gamepad -> Android app -> UDP :9999 -> ESP32-S3 -> USB HID / BLE HID -> host
```

The companion Android app repository is:

```text
https://github.com/fanxic/gamepad-physical-relay
```

## Status

- Active target: ESP32-S3.
- Active network path: Wi-Fi STA, UDP port `9999`.
- Active packet format: Android normalized `0x42` 14-byte packets.
- USB HID path: implemented with TinyUSB and enabled by `USE_USB_HID` in `main/main.c`.
- BLE HID path: implemented as an experimental alternative, currently behind the USB/BLE compile-time switch.
- Heartbeat packets (`0x50`) are ignored by the firmware.

## Repository Layout

```text
gamepad_relay_fw/
  CMakeLists.txt                 ESP-IDF project root
  sdkconfig.defaults             ESP32-S3, BLE, TinyUSB, partition defaults
  partitions_custom.csv          Custom partition table
  main/
    CMakeLists.txt               Main component registration
    main.c                       Wi-Fi, UDP server, packet parser, HID report loop
    ble_gamepad.c                BLE HID gamepad implementation
    ble_gamepad.h                Shared 9-byte HID report structure
    usb_descriptors.c            TinyUSB HID gamepad descriptors
    usb_descriptors.h            USB descriptor declarations
    esp_hid_gap.c                BLE GAP helper copied from Espressif examples
    esp_hid_gap.h                BLE GAP helper declarations
    Kconfig.projbuild            TinyUSB HID Kconfig workaround for ESP-IDF v4.4.x
  README.md
  HANDOFF.md
```

## Privacy And Local Configuration

No personal Wi-Fi credentials are committed. Configure Wi-Fi before flashing.

For quick local testing, edit these placeholders in `main/main.c`:

```c
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASS       "YOUR_WIFI_PASSWORD"
```

Alternatively, override them from your build environment with compiler definitions.

Do not commit local build output, generated `sdkconfig`, serial port names, LAN IP addresses, or device-specific logs.

## Build

Install ESP-IDF and load its environment first. This project was developed against ESP-IDF v4.4.x.

```bash
. /path/to/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
```

Flash using your own board serial port:

```bash
idf.py -p /dev/tty.YOUR_ESP32S3_PORT flash monitor
```

The project intentionally does not commit generated `sdkconfig`; `sdkconfig.defaults` is the portable baseline.

## Runtime Flow

1. `app_main()` initializes NVS.
2. USB HID or BLE HID is initialized depending on the compile-time switch.
3. Wi-Fi STA connects to the configured access point.
4. The UDP server binds to port `9999`.
5. Incoming gamepad packets are parsed into `gp_hid_report_t`.
6. The HID report task sends the latest report at a fixed interval.

## Compile-Time Switches

In `main/main.c`:

```c
// #define SKIP_WIFI_FOR_BLE_TEST
#define USE_USB_HID
```

- `USE_USB_HID` enables the TinyUSB USB HID output path.
- If `USE_USB_HID` is disabled, the firmware initializes the BLE HID output path.
- `SKIP_WIFI_FOR_BLE_TEST` skips Wi-Fi and is useful only for BLE advertising experiments.

In `main/ble_gamepad.c`:

```c
// #define BLE_SIMPLE_SCAN_TEST
```

- `BLE_SIMPLE_SCAN_TEST` starts a minimal BLE beacon without the HID stack.

## UDP Input Protocol

### Normalized Android Gamepad Packet

Length: 14 bytes. Magic byte: `0x42`.

| Offset | Length | Field | Description |
|---:|---:|---|---|
| 0 | 1 | magic | `0x42` |
| 1 | 2 | LX | Left stick X, int16 LE |
| 3 | 2 | LY | Left stick Y, int16 LE |
| 5 | 2 | RX | Right stick X, int16 LE |
| 7 | 2 | RY | Right stick Y, int16 LE |
| 9 | 1 | LT | Left trigger, uint8 |
| 10 | 1 | RT | Right trigger, uint8 |
| 11 | 2 | buttons | Button bitmask, uint16 LE |
| 13 | 1 | dpad | Hat value, `0` for centered, `1..8` for directions |

Conversion to HID report:

| UDP field | HID field | Conversion |
|---|---|---|
| LX | X | `int16 >> 8` |
| LY | Y | `int16 >> 8` |
| RX | Z | `int16 >> 8` |
| RY | Rz | `int16 >> 8` |
| LT | Rx | `value - 128`, clamped to `-127..127` |
| RT | Ry | `value - 128`, clamped to `-127..127` |
| buttons | buttons | direct 16-bit bitmask |
| dpad | hat | direct value |

### Legacy Xbox Raw HID Packet

Packets with length `>=20` and no `0x42` magic are treated as a legacy Xbox-style raw HID packet. This parser remains for older experiments.

### Heartbeat Packet

Packets with magic `0x50` are treated as service heartbeat packets and ignored by the firmware.

## USB HID Device

USB descriptors use:

```text
VID 0x303A
PID 0x4016
Product: Gamepad Physical Relay (ESP32-S3)
```

The HID report layout is 9 bytes:

```text
x, y, z, rz, rx, ry, hat, buttons_low, buttons_high
```

## ESP-IDF v4.4.x TinyUSB Notes

This project includes `main/Kconfig.projbuild` as a workaround for ESP-IDF v4.4.x TinyUSB HID Kconfig gaps.

The local development environment also required patching ESP-IDF's TinyUSB additions file `components/tinyusb/additions/src/descriptors_control.c` so project-defined HID callbacks could override the default weak callbacks. If you build against an unpatched ESP-IDF v4.4.x tree and hit duplicate symbol or HID callback signature errors, inspect that ESP-IDF file.

Newer ESP-IDF versions may not need the same workaround, but may require small API adjustments.

## Troubleshooting

- ESP32-S3 Wi-Fi is 2.4 GHz only.
- Confirm the Android app sends UDP to the ESP's actual LAN IP.
- If the host does not enumerate USB HID, try another data-capable USB cable and reconnect the board.
- If BLE advertising is not visible, test with a phone BLE scanner before debugging host pairing.
- Keep generated build files out of commits because they contain local absolute paths and toolchain details.

## License

Personal project. Use at your own risk.
