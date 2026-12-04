#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

// RTC PCF85063, conservée en UTC. svc_rtc_init() fixe le fuseau (Europe/Paris)
// et recale l'horloge système depuis la RTC si son contenu est fiable.
esp_err_t svc_rtc_init(void);
// Recopie l'heure système (après synchro SNTP) dans la RTC.
esp_err_t svc_rtc_save_system_time(void);
// true dès que l'heure système vient d'une source fiable (RTC, SNTP ou saisie).
bool svc_rtc_time_valid(void);
// Démarre (ou redémarre) la synchro SNTP ; chaque synchro met la RTC à jour.
esp_err_t svc_rtc_sntp_start(void);
void svc_rtc_sntp_stop(void);
// Date de la dernière synchro NTP depuis le démarrage ; 0 si aucune.
time_t svc_rtc_last_sync(void);
// Heure locale saisie par l'utilisateur : horloge système et RTC.
esp_err_t svc_rtc_set_local(struct tm *local);
