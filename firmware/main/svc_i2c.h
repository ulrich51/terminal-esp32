#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

// Accès registre sur le bus I2C partagé du BSP.
esp_err_t svc_i2c_dev_add(uint8_t address, i2c_master_dev_handle_t *out);
esp_err_t svc_i2c_dev_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *data, size_t len);
#define SVC_I2C_CHIPS 5
typedef struct {
    uint8_t address;
    const char *name;
} svc_i2c_chip_t;
extern const svc_i2c_chip_t svc_i2c_chips[SVC_I2C_CHIPS];
bool svc_i2c_present(uint8_t address);
// Journalise la présence des puces attendues sur la carte.
void svc_i2c_probe_board(void);
