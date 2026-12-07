#pragma once

#include "cJSON.h"
#include "esp_err.h"

// GET authentifié d'une route JSON de Mission Control (tuiles WORLDWIDE NEWS et
// LLMFIT). Tampons propres, utilisable depuis une tâche à part. Le résultat est à
// libérer avec cJSON_Delete ; NULL en cas d'échec (reseau, HTTP != 200, JSON invalide).
cJSON *mc_info_get(const char *path);
