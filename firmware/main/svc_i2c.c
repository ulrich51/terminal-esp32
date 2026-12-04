#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "svc_i2c.h"

#define I2C_TIMEOUT_MS 100

static const char *TAG = "i2c";

esp_err_t svc_i2c_dev_add(uint8_t address, i2c_master_dev_handle_t *out)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 400000,
    };
    return i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, out);
}

esp_err_t svc_i2c_dev_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, I2C_TIMEOUT_MS);
}

const svc_i2c_chip_t svc_i2c_chips[SVC_I2C_CHIPS] = {
    { 0x18, "ES8311" }, { 0x34, "AXP2101" }, { 0x40, "ES7210" },
    { 0x51, "PCF85063" }, { 0x6B, "QMI8658" },
};

bool svc_i2c_present(uint8_t address)
{
    return i2c_master_probe(bsp_i2c_get_handle(), address, I2C_TIMEOUT_MS) == ESP_OK;
}

void svc_i2c_probe_board(void)
{
    for (int i = 0; i < SVC_I2C_CHIPS; i++) {
        ESP_LOGI(TAG, "0x%02X %s : %s", svc_i2c_chips[i].address, svc_i2c_chips[i].name,
                 svc_i2c_present(svc_i2c_chips[i].address) ? "présent" : "absent");
    }
}
