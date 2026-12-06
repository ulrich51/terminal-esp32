#include <math.h>
#include <stdlib.h>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "svc_i2c.h"
#include "svc_imu.h"

#define IMU_ADDR 0x6B
#define REG_WHO_AM_I 0x00 // 0x05 attendu
#define REG_CTRL1 0x02    // bit 6 : adresse auto-incrémentée
#define REG_CTRL2 0x03    // accéléromètre : plage (bits 6:4), débit (bits 3:0)
#define REG_CTRL7 0x08    // bit 0 : accéléromètre actif
#define REG_AX_L 0x35     // 6 octets : X, Y, Z (int16, petit-boutiste)
#define LSB_PER_G 16384.0f // plage ±2 g

#define PERIOD_MS 100
#define STABLE_SAMPLES 6      // 600 ms dans la même position avant de tourner
#define MIN_IN_PLANE_G 0.45f  // en dessous : carte à plat, on ne bouge pas
#define DOMINANCE 1.4f        // un axe doit l'emporter nettement sur l'autre

static const char *TAG = "imu";

// Position de la carte, repérée par l'axe du capteur qui pointe vers le haut :
//   0 : +Y (carte droite)       1 : +X       2 : -Y (tête en bas)       3 : -X
// Rotation LVGL à appliquer pour chaque position. C'est le seul endroit à
// ajuster si le capteur est monté dans l'autre sens.
static const lv_display_rotation_t k_rotation[4] = {
    LV_DISPLAY_ROTATION_0,   // +Y en haut
    LV_DISPLAY_ROTATION_90,  // +X en haut
    LV_DISPLAY_ROTATION_180, // -Y en haut
    LV_DISPLAY_ROTATION_270, // -X en haut
};

static bool read_g(i2c_master_dev_handle_t dev, float g[3])
{
    uint8_t raw[6];
    if (svc_i2c_dev_read(dev, REG_AX_L, raw, sizeof(raw)) != ESP_OK) return false;
    for (int i = 0; i < 3; i++) {
        g[i] = (int16_t)(raw[2 * i] | (raw[2 * i + 1] << 8)) / LSB_PER_G;
    }
    return true;
}

// -1 : pas de position franche (à plat, ou entre deux positions).
static int classify(const float g[3])
{
    float ax = g[0], ay = g[1];
    float fx = fabsf(ax), fy = fabsf(ay);
    if (fx < MIN_IN_PLANE_G && fy < MIN_IN_PLANE_G) return -1;
    if (fy > fx * DOMINANCE) return ay > 0 ? 0 : 2;
    if (fx > fy * DOMINANCE) return ax > 0 ? 1 : 3;
    return -1;
}

static void imu_task(void *arg)
{
    i2c_master_dev_handle_t dev = arg;
    int current = 0, candidate = 0, count = 0;
    lv_display_rotation_t applied = LV_DISPLAY_ROTATION_0;
    TickType_t last_log = 0;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
        float g[3];
        if (!read_g(dev, g)) continue;

        int pos = classify(g);
        if (pos < 0 || pos == current) {
            count = 0;
            candidate = current;
        } else if (pos == candidate) {
            count++;
        } else {
            candidate = pos;
            count = 1;
        }

        if (count >= STABLE_SAMPLES) {
            current = candidate;
            count = 0;
            lv_display_rotation_t rot = k_rotation[current];
            if (rot != applied) {
                ESP_LOGI(TAG, "g = %.2f %.2f %.2f -> position %d, rotation %d°", g[0], g[1], g[2],
                         current, rot * 90);
                bsp_display_lock(0);
                bsp_display_rotate(lv_display_get_default(), rot);
                lv_obj_invalidate(lv_screen_active());
                bsp_display_unlock();
                applied = rot;
            }
        }

        // Trace de calage, discrète : une ligne toutes les 5 s.
        TickType_t now = xTaskGetTickCount();
        if (now - last_log > pdMS_TO_TICKS(5000)) {
            last_log = now;
            ESP_LOGD(TAG, "g = %.2f %.2f %.2f", g[0], g[1], g[2]);
        }
    }
}

esp_err_t svc_imu_start(void)
{
    static i2c_master_dev_handle_t dev;
    esp_err_t err = svc_i2c_dev_add(IMU_ADDR, &dev);
    if (err != ESP_OK) return err;

    uint8_t id = 0;
    err = svc_i2c_dev_read(dev, REG_WHO_AM_I, &id, 1);
    if (err != ESP_OK) return err;
    if (id != 0x05) {
        ESP_LOGW(TAG, "identité inattendue 0x%02X", id);
        return ESP_ERR_NOT_FOUND;
    }

    const uint8_t init[][2] = {
        { REG_CTRL1, 0x40 }, // adresse auto-incrémentée
        { REG_CTRL2, 0x06 }, // ±2 g, 125 Hz
        { REG_CTRL7, 0x01 }, // accéléromètre seul
    };
    for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); i++) {
        err = i2c_master_transmit(dev, init[i], 2, 100);
        if (err != ESP_OK) return err;
    }

    xTaskCreate(imu_task, "imu", 3072, dev, 3, NULL);
    ESP_LOGI(TAG, "QMI8658 actif : écran orienté par la gravité");
    return ESP_OK;
}
