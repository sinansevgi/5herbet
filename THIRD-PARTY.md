# Third-party software, fonts and data

5herbet's own code is MIT ([LICENSE](LICENSE)). The rest keeps its own
licence. Full texts are in [LICENSES](LICENSES) and `assets/fonts`; exact
versions are in [dependencies.lock](dependencies.lock).

## In this repository

| What | Where | Licence |
| :--- | :--- | :--- |
| Tab5 board support, from Espressif and M5Stack, changed | `components/m5stack_tab5` | Apache-2.0 |
| ST7121 panel driver, Espressif | `components/esp_lcd_st7121` | Apache-2.0 |
| Montserrat, Noto Sans Italic | `assets/fonts`, `components/hb_shell/fonts` | SIL OFL 1.1 |
| Font Awesome 5 Free (icons) | same | SIL OFL 1.1 |
| DejaVu Sans Mono | `assets/fonts`, `components/hb_app_ssh/fonts` | DejaVu (Bitstream Vera) |
| Cities and world map, from Natural Earth | `components/hb_time/src` | public domain |
| Time zone rules, from the IANA database | `components/hb_time/src` | public domain |

## Downloaded when building, and part of the release files

| Library | Licence |
| :--- | :--- |
| [ESP-IDF](https://github.com/espressif/esp-idf) | Apache-2.0; its parts (FreeRTOS, lwIP, Mbed TLS, FatFs, cJSON, newlib …) are listed in Espressif's [copyrights page](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32p4/COPYRIGHT.html) |
| [LVGL](https://github.com/lvgl/lvgl) | MIT |
| [esp_lvgl_port](https://github.com/espressif/esp-bsp), [esp_codec_dev](https://github.com/espressif/esp-adf), [usb_host_msc](https://github.com/espressif/esp-usb) | Apache-2.0 |
| [esp_hosted](https://github.com/espressif/esp-hosted-mcu), [esp_wifi_remote](https://github.com/espressif/esp-wifi-remote), [eppp_link, sock_utils](https://github.com/espressif/esp-protocols), [esp_serial_slave_link](https://github.com/espressif/idf-extra-components) | Apache-2.0 |
| [esp_audio_codec](https://github.com/espressif/esp-adf-libs) | Espressif Modified MIT: **for use on Espressif chips only** |
| [libssh](https://www.libssh.org/), as [packaged for ESP-IDF](https://github.com/david-cermak/libssh) | LGPL-2.1, parts BSD |

**libssh** is linked into the firmware under the LGPL. To use a changed libssh,
change the copy in `managed_components`, rename that folder into `components/`
as an override, and build: all the source needed is in this repository.
