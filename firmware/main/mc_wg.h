#pragma once

#include "esp_err.h"

// Monte le tunnel WireGuard vers AI-Tower (si MC_WG_ENABLE) et synchronise
// l'horloge par SNTP au préalable — esp_wireguard a besoin d'une horloge
// correcte pour valider le handshake. Bloquant, à appeler une fois le Wi-Fi
// connecté, avant tout appel mc_client.
esp_err_t mc_wg_connect(void);
