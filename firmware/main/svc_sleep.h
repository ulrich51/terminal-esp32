#pragma once

// Veille profonde : Wi-Fi, tunnel et processeur coupés, rétroéclairage éteint.
// Le réveil se fait par le bouton BOOT ou RESET et redémarre le terminal
// (reconnexion Wi-Fi et WireGuard, une dizaine de secondes).
#define SLEEP_IDLE_MS (10 * 60 * 1000)

// À appeler au tout début d'app_main : libère le rétroéclairage figé avant la veille.
void svc_sleep_release(void);
// Mise en veille automatique après SLEEP_IDLE_MS sans toucher, sur batterie seulement (pas si l'USB est branché). Sous verrou LVGL.
void svc_sleep_auto_start(void);
// Entre en veille profonde (ne retourne pas).
void svc_sleep_now(void);
