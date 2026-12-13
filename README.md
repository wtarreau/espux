# espux - ESP unix services

**espux** is the common ground of applications running on Espressif chips which want to look like a small Unix machine: a shell (**e32shell**), an interpreter (**ebasic**). It holds what does not depend on the language spoken to the user: the access to the hardware, and as it moves here, the storage, the display, the console and the network.

Its calls are plain C and return espux's own error codes, so that each application gives them its own syntax and error messages.

![](assets/devices.jpg)

---

## Principles

* **A library, not a framework:** no main loop, no task started on its own, no global setup taken over. An application calls what it needs; `e32shell`, which is meant to be embedded in someone else's application to debug it in place, must stay able to use espux without disturbing its host.
* **The low-level services applications need:** hardware access, file systems, Wi-Fi and Bluetooth, the display and fonts, maybe tasks. Not their user interface: commands, syntax and messages stay in each application.
* **Not tied to one build system:** the headers and sources are plain C (`include/`, `lib/`, `platform/`), the ESP-IDF component in `idf/` only lists them. `ESP8266_RTOS_SDK` 3.4 builds them too (with `#if` for what it lacks), and `make` builds the portable parts and the Unix platform as `libespux.a` (applications built with `nolibc` compile the sources themselves).
* **Two layers:** `lib/` is the portable code, which needs no hardware nor system (character set and fonts, URL and JSON encoding, PNG writing); `platform/esp/`, `platform/wio/`, `platform/rp2040/` and `platform/unix/` are the drivers of each platform, which may rely on `lib/` (the Unix display is a framebuffer saved as PNG).
* **Network socket APIs for lwIP** in `net/lwip/` that depends on the platform's network layer (optional).
* **Chip drivers in `drivers/`:** a device behind a bus (an I2C OLED) is neither portable code without hardware (`lib/`) nor a platform's driver, since it only needs espux's bus calls, which every platform provides. Its file builds everywhere: on the ESP platforms it uses `ux_i2c_xfer()` by default, and the application may give it another transfer function, which is how `tests/lib_test.c` checks it on Unix against a mock chip.
* **Safe by default:** what the board uses (flash, PSRAM, display, SD card, console pins) is refused to the calls, so that a user typing on a shell or in BASIC cannot crash the board.
* **Thread-safe where the applications need it:** the hardware calls, the display, the SPI transfers and the SD card are locked, since a shell runs several jobs and telnet sessions at once.

---

## Using it

Next to the application's repository (or anywhere, given in `ESPUX_PATH`), in the project's `CMakeLists.txt`, before `project()`:

```cmake
set(ESPUX_PATH ${CMAKE_CURRENT_LIST_DIR}/../../../espux CACHE PATH "")
list(APPEND EXTRA_COMPONENT_DIRS ${ESPUX_PATH}/idf)
```

then `"espux"` in the `REQUIRES` of the components which use it.

---

## The board

`idf.py menuconfig` shows a menu `espux board`: the board (`generic`, `ESP32-CAM`, `ODROID-GO`), its SD card, display, SPI bus and buttons. The drivers open these devices when the application passes `NULL` as their settings; an application with devices of its own passes its settings and leaves the menu alone. Each driver reserves the pins it uses, so that the hardware calls refuse them.

---

## Contents

### Headers (`include/`)

| Header | Description |
| :--- | :--- |
| `espux.h` | platform detection, error codes, the break function of the calls which wait |

### Portable library (`lib/`)

| Header | Source(s) | Description |
| :--- | :--- | :--- |
| `espux_cp437.h` | `cp437.c` | code page 437 and UTF-8 |
| `espux_font.h` | `font8x8.c`, `font8x16.c` | CP437 fonts 8x8 and 8x16 (made from the Linux console's by `tools/mkfont.py`) |
| `espux_url.h` | `url.c` | URL encoding |
| `espux_json.h` | `json.c` | a value picked from JSON by its path, strings encoded for JSON |
| `espux_gfx.h` | `gfx_fb.c` | drawing in a framebuffer: lines, boxes, circles, painting, scaled text, the changed area flushed |
| `espux_http.h` | `http.c`, `httpd.c` | an HTTP client, and a small file server |
| `espux_vt.h` | `vt.c` | a VT100 text terminal in a framebuffer |
| `espux_seg7.h` | `seg7.c` | 7-segment characters of any size in a framebuffer (big clock digits) |
| `espux_debounce.h` | `debounce.c` | a debounced push button as events: press, release, long, repeat, stop |
| `espux_png.h` | `png.c` (`platform/unix/png_fd.c` for a file descriptor on Unix) | a framebuffer of palette indexes as PNG |

### Chip drivers (`drivers/`)

Over espux's bus calls:

| Header | Source | Description |
| :--- | :--- | :--- |
| `espux_oled.h` | `ssd1306.c` | SSD1306 OLED on I2C (128x32, 128x64, 72x40...): a 1 bpp framebuffer flushed |
| `espux_rtc.h` | `rtc_ds.c` | DS1307 / DS3231 clock on I2C |
| `espux_hd44780.h` | `hd44780.c` | HD44780 character LCDs (1 to 4 lines of 8 to 40): text at x, y over a PCF8574 (I2C), 6 pins or a 74HC595 |

### Network and RTOS (`net/lwip/`)

| Header | Source / Type | Description |
| :--- | :--- | :--- |
| `espux_sock.h` | `sock_lwip.c` | TCP and UDP over lwIP's sockets (ESP and Wio) |
| `espux_rtos.h` | header | FreeRTOS's headers wherever they are, `UX_STACK()` for task stacks |

### Platforms

#### ESP platform (`platform/esp/`)

![](assets/basic-kbd.jpg)

| Header | Source / Type | Description |
| :--- | :--- | :--- |
| `espux_hw.h` | `hw_esp.c` | GPIO modes, waiting for pins, pulses and edge counting, DHT11/22, ADC in millivolts, PWM and I2C |
| `espux_spi.h` | `spi_esp.c` | the SPI bus shared by the devices |
| `espux_lcd.h` | `lcd_ili9341.c` | ILI9341 320x240 display: rectangles, text, framebuffers, backlight |
| `espux_buttons.h` | `buttons_esp.c` | the board's buttons (ODROID-GO's) |
| `espux_btkb.h` | `btkb_esp.c` | a Bluetooth Classic keyboard (ESP32) |
| `espux_storage.h` | `storage_esp.c` | the flash's file system (LittleFS, SPIFFS on ESP8266), the SD card |
| `espux_ramfs.h` | `ramfs_esp.c` | a RAM disk in PSRAM (ESP-IDF) |
| `espux_console.h` | `console_esp.c` | the console on UART0 or USB |
| `espux_net.h` | `net_esp.c` | NVS, the Wi-Fi station (or QEMU's Ethernet), its address, SNTP |
| `espux_sys.h` | `sys_esp.c` | time, delays, memory pools, restart, random, reset reason, deep sleep, addresses safe to read, strings kept (NVS) |
| `espux_fs.h` | inline | files by path: the C library's calls |

#### Wio Terminal platform (`platform/wio/`, Seeed's Arduino core)

The same calls as on ESP so that an application's code is the same:

| Header | Source / Type | Description |
| :--- | :--- | :--- |
| `espux_net.h` | `net_wio.cpp` | the RTL8720DN's Wi-Fi station through Seeed's `rpcWiFi`, SNTP over its UDP |
| `espux_hw.h` | `hw_wio.cpp` | Arduino pins: GPIO, waits, pulses, counts, DHT, ADC, PWM and I2C (`Wire`) |
| `espux_lcd.h` | `lcd_wio.cpp` | the 320x240 LCD (`TFT_eSPI`) |
| `espux_buttons.h` | `buttons_wio.cpp` | the 5-way switch and the keys A, B, C |
| `espux_console.h` | `console_wio.cpp` | USB serial, or the header's UART |
| `espux_storage.h` | `fs_wio.cpp` | the QSPI flash and the microSD card |
| `espux_fs.h` | FatFs | FAT, files by path over FatFs |
| `espux_sys.h` | `sys_wio.cpp` | the same as on ESP (strings in a file) |

With `UX_WIO_RTOS` (an application on FreeRTOS, which `rpcWiFi` brings), the Wio's drivers lock their calls for several tasks.

#### RP2040 platform (`platform/rp2040/`, Earle Philhower's `arduino-pico` core with FreeRTOS)

No network, the drivers locking their calls:

| Header | Source / Type | Description |
| :--- | :--- | :--- |
| `espux_hw.h` | `hw_rp2040.cpp` | GPIO 0-29: waits, pulses, counts, DHT, ADC (26-29), PWM (slices), and I2C (`Wire`) |
| `espux_console.h` | `console_rp2040.cpp` | USB serial, or the first UART |
| `espux_storage.h` | `fs_rp2040.cpp` | the flash space left by the board's |
| `espux_fs.h` | LittleFS | settings: LittleFS, files by path |
| `espux_sys.h` | `sys_rp2040.cpp` | the same as on ESP (strings in a file) |

#### Unix platform (`platform/unix/`)

* `espux_sys.h` (`kv_unix.c`): only the strings kept, in a file.
* `platform/unix/png_fd.c`: PNG output to a file descriptor on Unix.

### Build files, tests and docs

* `idf/espux/`: the ESP-IDF / `ESP8266_RTOS_SDK` component and its `Kconfig` (the `espux board` menu).
* `Makefile`: `libespux.a` for Unix (`lib/`, `drivers/`, `platform/unix/`); `make test` runs `tests/`.
* `doc/API.txt`: the calls, their errors, and how an application uses them.

---

## Users

`ebasic` and `e32shell`, in their `espux` branches for now. Both have no drivers left: their ESP and Wio ports are their user interface over espux (commands, statements, messages). `e32shell`'s Wio and RP2040 ports compile its ESP firmware's sources unchanged.

![](assets/basic-dht.jpg)

---

## License

MIT, see `LICENSE`.