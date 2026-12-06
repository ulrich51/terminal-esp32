#pragma once

#include "esp_err.h"

// Accéléromètre QMI8658 : oriente l'écran selon la gravité pour qu'il reste
// face à l'utilisateur, dans toutes les applications (rotation LVGL globale).
// Non fatal : sans capteur, l'écran garde son orientation d'origine.
esp_err_t svc_imu_start(void);
