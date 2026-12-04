#pragma once

// Interroge GET /api/kiosk/firmware et installe l'image proposée si sa
// version diffère de celle qui tourne. Redémarre en cas de succès. À appeler
// depuis la tâche de polling, après un fetch réussi (cookie de session valide).
void mc_ota_check(void);

// Confirme l'image courante après un premier fetch réussi (Wi-Fi + tunnel +
// login prouvés). Sans cet appel, le bootloader revient à l'image précédente
// au redémarrage suivant.
void mc_ota_mark_valid(void);
