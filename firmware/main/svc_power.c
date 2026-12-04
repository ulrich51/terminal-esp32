#include <string.h>
#include "driver/temperature_sensor.h"
#include "esp_log.h"
#include "svc_i2c.h"
#include "svc_power.h"

// Registres repris de XPowersLib (exemple Waveshare).
#define AXP_ADDR 0x34
#define AXP_STATUS1 0x00
#define AXP_STATUS2 0x01
#define AXP_GAUGE_CTRL 0x18
#define AXP_BAT_DET_CTRL 0x68
#define AXP_ADC_CTRL 0x30
#define AXP_VBAT_H 0x34
#define AXP_PERCENT 0xA4

static const char *TAG = "power";
static i2c_master_dev_handle_t s_axp;
static temperature_sensor_handle_t s_temp;

// Active un bit sans toucher aux autres. Réservé aux fonctions de mesure :
// aucun rail d'alimentation n'est modifié.
static esp_err_t set_bit(uint8_t reg, int bit)
{
    uint8_t value;
    esp_err_t err = svc_i2c_dev_read(s_axp, reg, &value, 1);
    if (err != ESP_OK) return err;
    const uint8_t cmd[2] = { reg, value | (1 << bit) };
    return i2c_master_transmit(s_axp, cmd, sizeof(cmd), 100);
}

esp_err_t svc_power_init(void)
{
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);
    if (temperature_sensor_install(&cfg, &s_temp) != ESP_OK ||
        temperature_sensor_enable(s_temp) != ESP_OK) {
        ESP_LOGW(TAG, "Capteur de température CPU indisponible");
        s_temp = NULL;
    }

    esp_err_t err = svc_i2c_dev_add(AXP_ADDR, &s_axp);
    if (err != ESP_OK) return err;

    err = set_bit(AXP_ADC_CTRL, 0);                          // mesure VBAT
    if (err == ESP_OK) err = set_bit(AXP_BAT_DET_CTRL, 0);   // détection batterie
    if (err == ESP_OK) err = set_bit(AXP_GAUGE_CTRL, 3);     // jauge (pourcentage)
    return err;
}

void svc_power_read(power_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->battery_percent = -1;
    if (s_temp) {
        out->cpu_temp_ok = temperature_sensor_get_celsius(s_temp, &out->cpu_temp_c) == ESP_OK;
    }
    if (!s_axp) return;

    uint8_t status[2];
    if (svc_i2c_dev_read(s_axp, AXP_STATUS1, &status[0], 1) != ESP_OK ||
        svc_i2c_dev_read(s_axp, AXP_STATUS2, &status[1], 1) != ESP_OK) {
        return;
    }
    out->pmic_ok = true;
    out->usb_present = status[0] & (1 << 5);
    out->battery_present = status[0] & (1 << 3);
    int direction = status[1] >> 5;
    out->charge = direction == 1 ? POWER_CHARGING : direction == 2 ? POWER_DISCHARGING : POWER_STANDBY;

    if (!out->battery_present) return;
    uint8_t v[2], pct;
    if (svc_i2c_dev_read(s_axp, AXP_VBAT_H, v, 2) == ESP_OK) {
        out->battery_mv = ((v[0] & 0x1F) << 8) | v[1];
    }
    if (svc_i2c_dev_read(s_axp, AXP_PERCENT, &pct, 1) == ESP_OK && pct <= 100) {
        out->battery_percent = pct;
    }
}
