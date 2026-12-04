#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    POWER_STANDBY,
    POWER_CHARGING,
    POWER_DISCHARGING,
} power_charge_t;

typedef struct {
    bool pmic_ok;
    bool usb_present;
    bool battery_present;
    int battery_mv;
    int battery_percent; // -1 si inconnu
    power_charge_t charge;
    bool cpu_temp_ok;
    float cpu_temp_c;
} power_status_t;

// Lecture seule de l'AXP2101 : aucune sortie DCDC/LDO n'est modifiée
// (les rails sont déjà configurés par le matériel pour l'écran et l'ESP32).
// Seuls les canaux de mesure de l'ADC sont activés.
esp_err_t svc_power_init(void);
void svc_power_read(power_status_t *out);
