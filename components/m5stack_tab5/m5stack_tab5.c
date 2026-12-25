/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Vendored for 5herbet from M5Tab5-UserDemo (platforms/tab5/components/
 * m5stack_tab5, commit b4e356b, 2026-09-15) and trimmed — see README.md in
 * this directory for every change. The SD-card mount, SPIFFS, camera clock,
 * the ILI9881C/GT911 and ST7123 panel paths, and the touch driver were removed;
 * 5herbet supports the ST7121 panel only (docs/DECISIONS.md 2026-10-16).
 */

#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_ldo_regulator.h"
#include "usb/usb_host.h"
#include "freertos/task.h"
#include "esp_lcd_st7121.h"
#include "bsp/m5stack_tab5.h"
#include "bsp/display.h"
#include "bsp_err_check.h"
#include "esp_codec_dev_defaults.h"

static const char* TAG = "M5STACK_TAB5";

// 5herbet: the DPI panel, kept for framebuffer capture (bsp_display_get_panel).
static esp_lcd_panel_handle_t s_dpi_panel = NULL;

// USB Host Library task
static TaskHandle_t usb_host_task;

// sys i2c
static bool i2c_initialized               = false;
static i2c_master_bus_handle_t i2c_handle = NULL;
// ext i2c
static bool ext_i2c_initialized                   = false;
static i2c_master_bus_handle_t ext_i2c_bus_handle = NULL;
// grove i2c
static bool grove_i2c_initialized                   = false;
static i2c_master_bus_handle_t grove_i2c_bus_handle = NULL;
// i2s
static i2s_chan_handle_t i2s_tx_chan            = NULL;
static i2s_chan_handle_t i2s_rx_chan            = NULL;
static const audio_codec_data_if_t* i2s_data_if = NULL; /* Codec data interface */

//==================================================================================
// i2c
//==================================================================================
esp_err_t bsp_i2c_init(void)
{
    /* I2C was initialized before */
    if (i2c_initialized) {
        return ESP_OK;
    }

    i2c_master_bus_config_t i2c_bus_conf = {
        .clk_source                   = I2C_CLK_SRC_DEFAULT,
        .sda_io_num                   = BSP_I2C_SDA,
        .scl_io_num                   = BSP_I2C_SCL,
        .i2c_port                     = BSP_I2C_NUM,
        .flags.enable_internal_pullup = true,
    };
    BSP_ERROR_CHECK_RETURN_ERR(i2c_new_master_bus(&i2c_bus_conf, &i2c_handle));

    i2c_initialized = true;

    return ESP_OK;
}

esp_err_t bsp_i2c_deinit(void)
{
    BSP_ERROR_CHECK_RETURN_ERR(i2c_del_master_bus(i2c_handle));
    i2c_initialized = false;
    return ESP_OK;
}

i2c_master_bus_handle_t bsp_i2c_get_handle(void)
{
    return i2c_handle;
}

esp_err_t bsp_ext_i2c_init(void)
{
    if (ext_i2c_initialized) {
        return ESP_OK;
    }

    i2c_master_bus_config_t i2c_mst_config = {
        .clk_source                   = I2C_CLK_SRC_DEFAULT,
        .i2c_port                     = BSP_EXT_I2C_NUM,
        .scl_io_num                   = BSP_EXT_I2C_SCL,
        .sda_io_num                   = BSP_EXT_I2C_SDA,
        .flags.enable_internal_pullup = true,
    };
    BSP_ERROR_CHECK_RETURN_ERR(i2c_new_master_bus(&i2c_mst_config, &ext_i2c_bus_handle));

    ext_i2c_initialized = true;

    return ESP_OK;
}

esp_err_t bsp_ext_i2c_deinit(void)
{
    ext_i2c_initialized = false;
    return i2c_del_master_bus(ext_i2c_bus_handle);
}

i2c_master_bus_handle_t bsp_ext_i2c_get_handle(void)
{
    return ext_i2c_bus_handle;
}

esp_err_t bsp_grove_i2c_init(void)
{
    if (grove_i2c_initialized) {
        return ESP_OK;
    }

    i2c_master_bus_config_t i2c_mst_config = {
        .clk_source                   = I2C_CLK_SRC_DEFAULT,
        .i2c_port                     = BSP_EXT_I2C_NUM,
        .scl_io_num                   = 54,  // BSP_EXT_I2C_SCL,
        .sda_io_num                   = 53,  // BSP_EXT_I2C_SDA,
        .flags.enable_internal_pullup = true,
    };
    BSP_ERROR_CHECK_RETURN_ERR(i2c_new_master_bus(&i2c_mst_config, &grove_i2c_bus_handle));

    grove_i2c_initialized = true;

    return ESP_OK;
}

esp_err_t bsp_grove_i2c_deinit(void)
{
    grove_i2c_initialized = false;
    return i2c_del_master_bus(grove_i2c_bus_handle);
}

i2c_master_bus_handle_t bsp_grove_i2c_get_handle(void)
{
    return grove_i2c_bus_handle;
}

esp_err_t bsp_i2c_scan()
{
    esp_err_t ret;
    uint8_t address;

    printf("scan i2c device\n");
    printf("\n     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\r\n");
    for (int i = 0; i < 128; i += 16) {
        printf("%02x: ", i);
        for (int j = 0; j < 16; j++) {
            fflush(stdout);
            address = i + j;
            ret     = i2c_master_probe(i2c_handle, address, 50);
            if (ret == ESP_OK) {
                printf("%02x ", address);
            } else if (ret == ESP_ERR_TIMEOUT) {
                printf("UU ");
            } else {
                printf("-- ");
            }
        }
        printf("\r\n");
    }
    printf("\nscan i2c device finished\n");

    return ESP_OK;
}

//==================================================================================
// I/O Exapnder PI4IOE5V6416
//==================================================================================
#define I2C_DEV_ADDR_PI4IOE1  0x43  // addr pin low
#define I2C_DEV_ADDR_PI4IOE2  0x44  // addr pin high
#define I2C_MASTER_TIMEOUT_MS 50

static i2c_master_dev_handle_t i2c_dev_handle_pi4ioe1;
static i2c_master_dev_handle_t i2c_dev_handle_pi4ioe2;

// PI4IO registers
#define PI4IO_REG_CHIP_RESET 0x01
#define PI4IO_REG_IO_DIR     0x03
#define PI4IO_REG_OUT_SET    0x05
#define PI4IO_REG_OUT_H_IM   0x07
#define PI4IO_REG_IN_DEF_STA 0x09
#define PI4IO_REG_PULL_EN    0x0B
#define PI4IO_REG_PULL_SEL   0x0D
#define PI4IO_REG_IN_STA     0x0F
#define PI4IO_REG_INT_MASK   0x11
#define PI4IO_REG_IRQ_STA    0x13

#define setbit(x, y) x |= (0x01 << y)
#define clrbit(x, y) x &= ~(0x01 << y)

void bsp_io_expander_pi4ioe_init(i2c_master_bus_handle_t bus_handle)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    /* */
    i2c_device_config_t dev_cfg1 = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = I2C_DEV_ADDR_PI4IOE1,
        .scl_speed_hz    = 400000,
    };
    if (i2c_master_bus_add_device(bus_handle, &dev_cfg1, &i2c_dev_handle_pi4ioe1) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add PI4IOE1 I2C device");
        return;
    }

    write_buf[0] = PI4IO_REG_CHIP_RESET;
    write_buf[1] = 0xFF;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_CHIP_RESET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    /* 复位后默认 Hi-Z + 下拉。屏端 LCD_RST 无 1.8V 上拉，P4 不能推挽输出 3.3V，用输入上拉释放复位 */
    write_buf[0] = PI4IO_REG_PULL_SEL;
    write_buf[1] = 0b01111111;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2,
                        I2C_MASTER_TIMEOUT_MS);  // pull up/down select, 0 down, 1 up
    write_buf[0] = PI4IO_REG_PULL_EN;
    write_buf[1] = 0b01111111;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    // 5herbet: P2 (EXT5V_EN: Port A, the M5-Bus) starts low; main raises it once
    // Wi-Fi has joined, so that the units do not start together with it (LESSONS 80).
    write_buf[1] = 0b01100010;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);  // P4 锁存 0，拉低复位时不推 3.3V
    write_buf[0] = PI4IO_REG_OUT_H_IM;
    write_buf[1] = 0b00000000;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = 0b01111111;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);  // P4 先输出拉低复位
    vTaskDelay(pdMS_TO_TICKS(10));
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = 0b01101111;
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);  // P4 输入上拉释放 RST
    vTaskDelay(pdMS_TO_TICKS(50));

    /* */
    i2c_device_config_t dev_cfg2 = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = I2C_DEV_ADDR_PI4IOE2,
        .scl_speed_hz    = 400000,
    };
    if (i2c_master_bus_add_device(bus_handle, &dev_cfg2, &i2c_dev_handle_pi4ioe2) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add PI4IOE2 I2C device");
        return;
    }

    write_buf[0] = PI4IO_REG_CHIP_RESET;
    write_buf[1] = 0xFF;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_CHIP_RESET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = 0b10111001;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);  // 0: input 1: output
    write_buf[0] = PI4IO_REG_OUT_H_IM;
    write_buf[1] = 0b00000110;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2,
                        I2C_MASTER_TIMEOUT_MS);  // 使用到的引脚关闭 High-Impedance
    write_buf[0] = PI4IO_REG_PULL_SEL;
    write_buf[1] = 0b10110001;  // 5herbet: P3 pulled down, off until driven
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2,
                        I2C_MASTER_TIMEOUT_MS);  // pull up/down select, 0 down, 1 up
    write_buf[0] = PI4IO_REG_PULL_EN;
    write_buf[1] = 0b11111001;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2,
                        I2C_MASTER_TIMEOUT_MS);  // pull up/down enable, 0 disable, 1 enable
    write_buf[0] = PI4IO_REG_IN_DEF_STA;
    write_buf[1] = 0b01000000;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);  // P6 默认高电平
    write_buf[0] = PI4IO_REG_INT_MASK;
    write_buf[1] = 0b10111111;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2,
                        I2C_MASTER_TIMEOUT_MS);  // P6 中断使能 0 enable, 1 disable
    /* Output Port Register P0(WLAN_PWR_EN) 输出高电平 */
    write_buf[0] = PI4IO_REG_OUT_SET;
    // 5herbet: P3 (USB5V_EN) stays low. M5Stack's code raised it here, so a stick
    // left in USB-A was powered at every boot, on top of what is on Port A, while
    // Wi-Fi started: brownouts, 46 in a row (LESSONS 80). hb_usb
    // raises it when the user opens the drive.
    write_buf[1] = 0b00000001;
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_set_charge_qc_en(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        clrbit(write_buf[1], 5);
    } else {
        setbit(write_buf[1], 5);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

// PWROFF_PULSE (expander 0x44, bit 4): toggled ~10 times, 50 ms apart, the
// Tab5 powers off (M5Unified Power_Class::_powerOff; 5herbet addition).
void bsp_set_power_off_pulse(bool level)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (level) {
        setbit(write_buf[1], 4);
    } else {
        clrbit(write_buf[1], 4);
    }
    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_set_charge_en(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        setbit(write_buf[1], 7);
    } else {
        clrbit(write_buf[1], 7);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_set_usb_5v_en(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        setbit(write_buf[1], 3);
    } else {
        clrbit(write_buf[1], 3);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_set_ext_5v_en(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        setbit(write_buf[1], 2);
    } else {
        clrbit(write_buf[1], 2);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_generate_poweroff_signal()
{
    ESP_LOGW(TAG, "Generate poweroff signal!");
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[1] = read_buf[0];

    // Try to generate poweroff signal 3 times to make sure it works :)
    for (int i = 0; i < 3; i++) {
        setbit(write_buf[1], 4);
        i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
        vTaskDelay(100 / portTICK_PERIOD_MS);

        clrbit(write_buf[1], 4);
        i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
        vTaskDelay(100 / portTICK_PERIOD_MS);
    }
}

bool bsp_headphone_detect()
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_IN_STA;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    // printf("get %02x\n", read_buf[0]);

    // Get bit 8
    bool ret = false;
    if (read_buf[0] & 0b10000000) {
        ret = true;
    }

    return ret;
}

bool bsp_usb_c_detect()
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_IN_STA;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    // printf("get %02x\n", read_buf[0]);

    // Get bit 6
    bool ret = false;
    if (read_buf[0] & 0b01000000) {
        ret = true;
    }

    return ret;
}

void bsp_set_ext_antenna_enable(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        setbit(write_buf[1], 0);
    } else {
        clrbit(write_buf[1], 0);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
}

void bsp_set_wifi_power_enable(bool en)
{
    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    ESP_LOGI(TAG, "set_wifi_power_enable: %d", en);

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    if (en) {
        setbit(write_buf[1], 0);
    } else {
        clrbit(write_buf[1], 0);
    }

    i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    printf("0x%02X: %02x\n", PI4IO_REG_OUT_SET, read_buf[0]);
}

void bsp_reset_tp()
{
    ESP_LOGI(TAG, "reset tp");

    ESP_LOGI(TAG, "reset gpio %d", GPIO_NUM_23);
    gpio_reset_pin(GPIO_NUM_23);

    uint8_t write_buf[2] = {0};
    uint8_t read_buf[1]  = {0};

    /* LCD_RST(P4) 锁存保持 0：输出时只拉低，释放时切回输入上拉，避免推挽 3.3V */
    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    clrbit(write_buf[1], 4);
    clrbit(write_buf[1], 5);
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_IO_DIR;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = read_buf[0];
    setbit(write_buf[1], 4);
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    write_buf[0] = PI4IO_REG_OUT_SET;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = read_buf[0];
    clrbit(write_buf[1], 4);
    setbit(write_buf[1], 5);
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);

    write_buf[0] = PI4IO_REG_IO_DIR;
    i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, write_buf, 1, read_buf, 1, I2C_MASTER_TIMEOUT_MS);
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = read_buf[0];
    clrbit(write_buf[1], 4);
    i2c_master_transmit(i2c_dev_handle_pi4ioe1, write_buf, 2, I2C_MASTER_TIMEOUT_MS);
    vTaskDelay(100 / portTICK_PERIOD_MS);
}
//==================================================================================
// audio es7210 + es8388
//==================================================================================
static esp_codec_dev_handle_t play_dev_handle;
static esp_codec_dev_handle_t record_dev_handle;
static bsp_codec_config_t g_codec_handle;
static int volume;

/* Can be used for `i2s_std_gpio_config_t` and/or `i2s_std_config_t` initialization */
#define BSP_I2S_GPIO_CFG           \
    {                              \
        .mclk = BSP_I2S_MCLK,      \
        .bclk = BSP_I2S_SCLK,      \
        .ws   = BSP_I2S_LCLK,      \
        .dout = BSP_I2S_DOUT,      \
        .din  = BSP_I2S_DSIN,      \
        .invert_flags =            \
            {                      \
                .mclk_inv = false, \
                .bclk_inv = false, \
                .ws_inv   = false, \
            },                     \
    }

/* This configuration is used by default in `bsp_extra_audio_init()` */
#define BSP_I2S_DUPLEX_MONO_CFG(_sample_rate)                                                         \
    {                                                                                                 \
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(_sample_rate),                                         \
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO), \
        .gpio_cfg = BSP_I2S_GPIO_CFG,                                                                 \
    }

esp_err_t bsp_audio_init(const i2s_std_config_t* i2s_config)
{
    if (i2s_tx_chan && i2s_rx_chan) {
        /* Audio was initialized before */
        return ESP_OK;
    }

    /* Setup I2S peripheral */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(CONFIG_BSP_I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear        = true;  // Auto clear the legacy data in the DMA buffer
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &i2s_tx_chan, &i2s_rx_chan), TAG, "i2s_new_channel failed");

    /* Setup I2S channels */
    // const i2s_std_config_t std_cfg_default = BSP_I2S_DUPLEX_MONO_CFG(16000);
    const i2s_std_config_t std_cfg_default = BSP_I2S_DUPLEX_MONO_CFG(48000);
    const i2s_std_config_t* p_i2s_cfg      = &std_cfg_default;
    if (i2s_config != NULL) {
        p_i2s_cfg = i2s_config;
    }

    if (i2s_tx_chan != NULL) {
        ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(i2s_tx_chan, p_i2s_cfg), TAG, "i2s tx init failed");
        ESP_RETURN_ON_ERROR(i2s_channel_enable(i2s_tx_chan), TAG, "i2s tx enable failed");
    }

    i2s_tdm_config_t tdm_cfg = {
        .clk_cfg =
            {
                .sample_rate_hz  = (uint32_t)48000,
                .clk_src         = I2S_CLK_SRC_DEFAULT,
                .ext_clk_freq_hz = 0,
                .mclk_multiple   = I2S_MCLK_MULTIPLE_256,
                .bclk_div        = 8,
            },
        .slot_cfg = {.data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
                     .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
                     .slot_mode      = I2S_SLOT_MODE_STEREO,
                     .slot_mask      = (I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3),
                     .ws_width       = I2S_TDM_AUTO_WS_WIDTH,
                     .ws_pol         = false,
                     .bit_shift      = true,
                     .left_align     = false,
                     .big_endian     = false,
                     .bit_order_lsb  = false,
                     .skip_mask      = false,
                     .total_slot     = I2S_TDM_AUTO_SLOT_NUM},
        .gpio_cfg = BSP_I2S_GPIO_CFG,
    };

    if (i2s_rx_chan != NULL) {
        ESP_RETURN_ON_ERROR(i2s_channel_init_tdm_mode(i2s_rx_chan, &tdm_cfg), TAG, "i2s rx tdm init failed");
        ESP_RETURN_ON_ERROR(i2s_channel_enable(i2s_rx_chan), TAG, "i2s rx enable failed");
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port      = CONFIG_BSP_I2S_NUM,
        .tx_handle = i2s_tx_chan,
        .rx_handle = i2s_rx_chan,
    };
    i2s_data_if = audio_codec_new_i2s_data(&i2s_cfg);

    return ESP_OK;
}

esp_codec_dev_handle_t bsp_audio_codec_speaker_init(void)
{
    static esp_codec_dev_handle_t codec = NULL;
    if (codec) {
        return codec;
    }

    if (i2s_data_if == NULL) {
        /* Initilize I2C */
        BSP_ERROR_CHECK_RETURN_NULL(bsp_i2c_init());
        /* Configure I2S peripheral and Power Amplifier */
        BSP_ERROR_CHECK_RETURN_NULL(bsp_audio_init(NULL));
    }
    BSP_NULL_CHECK(i2s_data_if, NULL);

    i2c_master_bus_handle_t i2c_bus_handle = bsp_i2c_get_handle();
    audio_codec_i2c_cfg_t i2c_cfg          = {
                 .port       = BSP_I2C_NUM,
                 .addr       = ES8388_CODEC_DEFAULT_ADDR,
                 .bus_handle = i2c_bus_handle,
    };
    const audio_codec_ctrl_if_t* i2c_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    BSP_NULL_CHECK(i2c_ctrl_if, NULL);

    es8388_codec_cfg_t es8388_cfg = {
        .codec_mode  = ESP_CODEC_DEV_WORK_MODE_DAC,
        .master_mode = false,
        .ctrl_if     = i2c_ctrl_if,
        .pa_pin      = -1,  // PI4IOE1 P1 控制
    };
    const audio_codec_if_t* es8388_dev = es8388_codec_new(&es8388_cfg);
    BSP_NULL_CHECK(es8388_dev, NULL);

    esp_codec_dev_cfg_t codec_dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = es8388_dev,
        .data_if  = i2s_data_if,
    };
    codec = esp_codec_dev_new(&codec_dev_cfg);
    BSP_NULL_CHECK(codec, NULL);

    return codec;
}

esp_codec_dev_handle_t bsp_audio_codec_microphone_init(void)
{
    if (i2s_data_if == NULL) {
        /* Initilize I2C */
        BSP_ERROR_CHECK_RETURN_NULL(bsp_i2c_init());
        /* Configure I2S peripheral and Power Amplifier */
        BSP_ERROR_CHECK_RETURN_NULL(bsp_audio_init(NULL));
    }
    BSP_NULL_CHECK(i2s_data_if, NULL);

    i2c_master_bus_handle_t i2c_bus_handle = bsp_i2c_get_handle();
    audio_codec_i2c_cfg_t i2c_cfg          = {
                 .port       = BSP_I2C_NUM,
                 .addr       = ES7210_CODEC_DEFAULT_ADDR,
                 .bus_handle = i2c_bus_handle,
    };
    const audio_codec_ctrl_if_t* i2c_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    BSP_NULL_CHECK(i2c_ctrl_if, NULL);

    es7210_codec_cfg_t es7210_cfg = {
        .ctrl_if = i2c_ctrl_if,  // Codec Control interface
    };
    es7210_cfg.mic_selected            = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3 | ES7210_SEL_MIC4;
    const audio_codec_if_t* es7210_dev = es7210_codec_new(&es7210_cfg);
    BSP_NULL_CHECK(es7210_dev, NULL);

    esp_codec_dev_cfg_t codec_es7210_dev_cfg = {
        .dev_type =
            ESP_CODEC_DEV_TYPE_IN,  // Codec device type: Codec input device like ADC (capture data from microphone)
        .codec_if = es7210_dev,     // Codec interface
        .data_if  = i2s_data_if,    // Codec data interface
    };

    return esp_codec_dev_new(&codec_es7210_dev_cfg);
}

static esp_err_t bsp_i2s_read(void* audio_buffer, size_t len, size_t* bytes_read, uint32_t timeout_ms)
{
    if (!record_dev_handle) {
        *bytes_read = 0;
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = esp_codec_dev_read(record_dev_handle, audio_buffer, len);
    *bytes_read   = len;
    return ret;
}

static esp_err_t bsp_i2s_write(void* audio_buffer, size_t len, size_t* bytes_written, uint32_t timeout_ms)
{
    if (!play_dev_handle) {
        *bytes_written = 0;
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret  = esp_codec_dev_write(play_dev_handle, audio_buffer, len);
    *bytes_written = len;
    return ret;
}

static esp_err_t bsp_codec_set_in_gain(float gain)
{
    if (!record_dev_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_codec_dev_set_in_gain(record_dev_handle, gain);
}

static esp_err_t bsp_codec_set_mute(bool enable)
{
    if (!play_dev_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_codec_dev_set_out_mute(play_dev_handle, enable);
}

static esp_err_t bsp_codec_set_volume(int v)
{
    if (!play_dev_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = ESP_OK;

    if (v <= 0) {
        volume = 0;
        ret    = esp_codec_dev_set_out_mute(play_dev_handle, true);
    } else {
        volume = v;
        ret    = esp_codec_dev_set_out_mute(play_dev_handle, false);
        ret |= esp_codec_dev_set_out_vol(play_dev_handle, volume);
    }

    return ret;
}

static int bsp_codec_get_volume(void)
{
    return volume;
}

bsp_codec_config_t* bsp_get_codec_handle(void)
{
    return &g_codec_handle;
}

static esp_err_t bsp_codec_es8388_set(uint32_t rate, uint32_t bps, i2s_slot_mode_t ch)
{
    esp_err_t ret = ESP_OK;

    esp_codec_dev_sample_info_t fs = {
        .sample_rate     = rate,
        .channel         = ch,
        .bits_per_sample = bps,
    };

    if (play_dev_handle) {
        ret = esp_codec_dev_close(play_dev_handle);
        ret = esp_codec_dev_open(play_dev_handle, &fs);
    }

    return ret;
}

static esp_err_t bsp_codec_es7210_set(uint32_t rate, uint32_t bps, i2s_slot_mode_t ch)
{
    esp_err_t ret = ESP_OK;

    esp_codec_dev_sample_info_t fs = {
        .sample_rate     = rate,
        .channel         = ch,
        .bits_per_sample = bps,
    };

    if (record_dev_handle) {
        ret = esp_codec_dev_close(record_dev_handle);
        ret = esp_codec_dev_open(record_dev_handle, &fs);
    }

    // esp_codec_dev_set_in_gain(record_dev_handle, 80.0); // Set codec input gain

    return ret;
}

void bsp_codec_init(void)
{
    play_dev_handle = bsp_audio_codec_speaker_init();
    if (!play_dev_handle) {
        ESP_LOGW(TAG, "play_dev_handle not initialized");
    }

    record_dev_handle = bsp_audio_codec_microphone_init();
    if (!record_dev_handle) {
        ESP_LOGW(TAG, "record_dev_handle not initialized");
    }

    // bsp_codec_es7210_set(16000, 16, 2);
    // bsp_codec_es8388_set(16000, 16, 2);
    // bsp_codec_es7210_set(48000, 16, 2);
    if (record_dev_handle) {
        bsp_codec_es7210_set(48000, 16, 4);
    }
    if (play_dev_handle) {
        bsp_codec_es8388_set(48000, 16, 2);
    }

    /* 初始化 codec handle */
    bsp_codec_config_t* codec_cfg  = bsp_get_codec_handle();  // 获取 codec handle
    codec_cfg->i2s_read            = bsp_i2s_read;            // I2S 读数据
    codec_cfg->i2s_write           = bsp_i2s_write;           // I2S 写数据
    codec_cfg->set_mute            = bsp_codec_set_mute;      // 静音设置
    codec_cfg->set_volume          = bsp_codec_set_volume;    // 音量设置
    codec_cfg->get_volume          = bsp_codec_get_volume;
    codec_cfg->set_in_gain         = bsp_codec_set_in_gain;  // 麦克风输入增益设置
    codec_cfg->codec_reconfig_fn   = bsp_codec_es7210_set;
    codec_cfg->i2s_reconfig_clk_fn = bsp_codec_es8388_set;

    codec_cfg->set_volume(80);
}

uint8_t bsp_codec_feed_channel(void)
{
    return 3;  // 2*mic_num + ref_num
}
//==================================================================================
// lcd ili9881c 1280x720  gt911
//==================================================================================
// Bit number used to represent command and parameter
#define LCD_LEDC_CH LEDC_CHANNEL_1  // CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH
esp_err_t bsp_display_brightness_init(void)
{
    // Setup LEDC peripheral for PWM backlight control
    const ledc_timer_config_t lcd_backlight_timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                                     //  .duty_resolution = LEDC_TIMER_10_BIT,
                                                     .duty_resolution = LEDC_TIMER_12_BIT,
                                                     .timer_num       = LEDC_TIMER_0,
                                                     .freq_hz         = 5000,
                                                     // .freq_hz = 20000,
                                                     .clk_cfg = LEDC_AUTO_CLK};
    ESP_RETURN_ON_ERROR(ledc_timer_config(&lcd_backlight_timer), TAG, "ledc_timer_config failed");

    const ledc_channel_config_t lcd_backlight_channel = {.gpio_num   = BSP_LCD_BACKLIGHT,
                                                         .speed_mode = LEDC_LOW_SPEED_MODE,
                                                         .channel    = LCD_LEDC_CH,
                                                         .intr_type  = LEDC_INTR_DISABLE,
                                                         .timer_sel  = LEDC_TIMER_0,
                                                         .duty       = 0,
                                                         .hpoint     = 0};

    ESP_RETURN_ON_ERROR(ledc_channel_config(&lcd_backlight_channel), TAG, "ledc_channel_config failed");

    return ESP_OK;
}

esp_err_t bsp_display_brightness_set(int brightness_percent)
{
    if (brightness_percent > 100) {
        brightness_percent = 100;
    }
    if (brightness_percent < 0) {
        brightness_percent = 0;
    }

    ESP_LOGI(TAG, "Setting LCD backlight: %d%%", brightness_percent);
    // uint32_t duty_cycle = (1023 * brightness_percent) / 100; // LEDC resolution set to 10bits, thus: 100% = 1023
    uint32_t duty_cycle = (4095 * brightness_percent) / 100;  // LEDC resolution set to 12bits, thus: 100% = 4095
    BSP_ERROR_CHECK_RETURN_ERR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LCD_LEDC_CH, duty_cycle));
    BSP_ERROR_CHECK_RETURN_ERR(ledc_update_duty(LEDC_LOW_SPEED_MODE, LCD_LEDC_CH));
    return ESP_OK;
}

esp_err_t bsp_display_backlight_off(void)
{
    return bsp_display_brightness_set(0);
}

esp_err_t bsp_display_backlight_on(void)
{
    return bsp_display_brightness_set(100);
}

static esp_err_t bsp_enable_dsi_phy_power(void)
{
#if BSP_MIPI_DSI_PHY_PWR_LDO_CHAN > 0
    // Turn on the power for MIPI DSI PHY, so it can go from "No Power" state to "Shutdown" state
    static esp_ldo_channel_handle_t phy_pwr_chan = NULL;
    esp_ldo_channel_config_t ldo_cfg             = {
                    .chan_id    = BSP_MIPI_DSI_PHY_PWR_LDO_CHAN,
                    .voltage_mv = BSP_MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV,
    };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &phy_pwr_chan), TAG, "Acquire LDO channel for DPHY failed");
    ESP_LOGI(TAG, "MIPI DSI PHY Powered on");
#endif  // BSP_MIPI_DSI_PHY_PWR_LDO_CHAN > 0

    return ESP_OK;
}

esp_err_t bsp_display_new_with_handles(const bsp_display_config_t* config, bsp_lcd_handles_t* ret_handles)
{
    esp_err_t ret                         = ESP_OK;
    esp_lcd_panel_io_handle_t io          = NULL;
    esp_lcd_panel_handle_t disp_panel     = NULL;
    esp_lcd_dsi_bus_handle_t mipi_dsi_bus = NULL;

    ESP_RETURN_ON_ERROR(bsp_display_brightness_init(), TAG, "Brightness init failed");
    ESP_RETURN_ON_ERROR(bsp_enable_dsi_phy_power(), TAG, "DSI PHY power failed");

    /* create MIPI DSI bus first, it will initialize the DSI PHY as well */
    esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id             = 0,
        .num_data_lanes     = 2,  // ST7121 uses 2 data lanes
        .phy_clk_src        = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = 965,  // ST7121 lane bitrate
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_config, &mipi_dsi_bus), TAG, "New DSI bus init failed");

    // we use DBI interface to send LCD commands and parameters
    esp_lcd_dbi_io_config_t dbi_config = {
        .virtual_channel = 0,
        .lcd_cmd_bits    = 8,  // according to the LCD spec
        .lcd_param_bits  = 8,  // according to the LCD spec
    };
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_io_dbi(mipi_dsi_bus, &dbi_config, &io), err, TAG, "New panel IO failed");

    esp_lcd_dpi_panel_config_t dpi_config = {
        .virtual_channel    = 0,
        .dpi_clk_src        = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = 70,  // DPI clock frequency
        .pixel_format       = LCD_COLOR_PIXEL_FORMAT_RGB565,
        .num_fbs            = 1,
        .video_timing =
            {
                .h_size            = 720,
                .v_size            = 1280,
                .hsync_pulse_width = 2,
                .hsync_back_porch  = 40,
                .hsync_front_porch = 40,
                .vsync_pulse_width = 20,
                .vsync_back_porch  = 24,
                .vsync_front_porch = 200,
            },
        .flags =
            {
                .use_dma2d = true,
            },
    };

    st7121_vendor_config_t vendor_config = {
        .init_cmds      = NULL,  // the driver's built-in sequence
        .init_cmds_size = 0,
        .mipi_config =
            {
                .dsi_bus    = mipi_dsi_bus,
                .dpi_config = &dpi_config,
            },
    };

    const esp_lcd_panel_dev_config_t lcd_dev_config = {
        .reset_gpio_num = -1,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian    = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 24,
        .vendor_config  = &vendor_config,
    };

    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_st7121(io, &lcd_dev_config, &disp_panel), err, TAG,
                      "New LCD panel ST7121 failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_reset(disp_panel), err, TAG, "LCD panel reset failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_init(disp_panel), err, TAG, "LCD panel init failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_disp_on_off(disp_panel, true), err, TAG, "LCD panel display on failed");

    /* Return all handles */
    ret_handles->io           = io;
    ret_handles->mipi_dsi_bus = mipi_dsi_bus;
    ret_handles->panel        = disp_panel;
    ret_handles->control      = NULL;

    s_dpi_panel = disp_panel;
    ESP_LOGI(TAG, "ST7121 display initialized, %dx%d", 720, 1280);

    return ret;

err:
    if (disp_panel) {
        esp_lcd_panel_del(disp_panel);
    }
    if (io) {
        esp_lcd_panel_io_del(io);
    }
    if (mipi_dsi_bus) {
        esp_lcd_del_dsi_bus(mipi_dsi_bus);
    }
    return ret;
}

esp_lcd_panel_handle_t bsp_display_get_panel(void)
{
    return s_dpi_panel;
}

#if (BSP_CONFIG_NO_GRAPHIC_LIB == 0)
static lv_display_t* bsp_display_lcd_init(const bsp_display_cfg_t* cfg)
{
    BSP_NULL_CHECK(cfg, NULL);
    bsp_lcd_handles_t lcd_panels;
    BSP_ERROR_CHECK_RETURN_NULL(bsp_display_new_with_handles(NULL, &lcd_panels));

    /* Add LCD screen */
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle      = lcd_panels.io,
        .panel_handle   = lcd_panels.panel,
        .control_handle = lcd_panels.control,
        .buffer_size    = cfg->buffer_size,
        .double_buffer  = cfg->double_buffer,
        .hres           = BSP_LCD_H_RES,
        .vres           = BSP_LCD_V_RES,
        .monochrome     = false,
        /* Rotation values must be same as used in esp_lcd for initial settings of the screen */
        .rotation =
            {
                .swap_xy  = false,
                .mirror_x = false,
                .mirror_y = false,
            },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma    = cfg->flags.buff_dma,
            .buff_spiram = cfg->flags.buff_spiram,
            .swap_bytes  = (BSP_LCD_BIGENDIAN ? true : false),
            // With CONFIG_LVGL_PORT_ENABLE_PPA the port's "software" rotation
            // is done by the PPA (docs/LESSONS.md D21).
            .sw_rotate = cfg->flags.sw_rotate,
        }};

    const lvgl_port_display_dsi_cfg_t dpi_cfg = {.flags = {.avoid_tearing = false}};

    return lvgl_port_add_disp_dsi(&disp_cfg, &dpi_cfg);
}

lv_display_t* bsp_display_start_with_config(const bsp_display_cfg_t* cfg)
{
    lv_display_t* disp;

    BSP_NULL_CHECK(cfg, NULL);
    BSP_ERROR_CHECK_RETURN_NULL(lvgl_port_init(&cfg->lvgl_port_cfg));
    BSP_NULL_CHECK(disp = bsp_display_lcd_init(cfg), NULL);
    return disp;
}

void bsp_display_rotate(lv_display_t* disp, lv_disp_rotation_t rotation)
{
    lv_disp_set_rotation(disp, rotation);
}

bool bsp_display_lock(uint32_t timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void bsp_display_unlock(void)
{
    lvgl_port_unlock();
}
#endif  // (BSP_CONFIG_NO_GRAPHIC_LIB == 0)

//==================================================================================
// usb
//==================================================================================
static void usb_lib_task(void* arg)
{
    while (1) {
        // Start handling system events
        uint32_t event_flags;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            (void)usb_host_device_free_all();
        }
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE) {
            ESP_LOGI(TAG, "USB: All devices freed");
            // Continue handling USB events to allow device reconnection
            // The only way this task can be stopped is by calling bsp_usb_host_stop()
        }
    }
}

esp_err_t bsp_usb_host_start(bsp_usb_host_power_mode_t mode, bool limit_500mA)
{
    // Install USB Host driver. Should only be called once in entire application
    ESP_LOGI(TAG, "Installing USB Host");
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags     = ESP_INTR_FLAG_LEVEL1,
    };
    BSP_ERROR_CHECK_RETURN_ERR(usb_host_install(&host_config));

    // Create a task that will handle USB library events
    if (xTaskCreate(usb_lib_task, "usb_lib", 4096, NULL, 10, &usb_host_task) != pdTRUE) {
        ESP_LOGE(TAG, "Creating USB host lib task failed");
        abort();
    }

    return ESP_OK;
}

esp_err_t bsp_usb_host_stop(void)
{
    usb_host_uninstall();
    if (usb_host_task) {
        vTaskSuspend(usb_host_task);
        vTaskDelete(usb_host_task);
    }
    return ESP_OK;
}
