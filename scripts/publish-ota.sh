#!/bin/bash
# Compile le firmware et le publie sur Mission Control : le kiosk l'installe
# de lui-même au poll suivant. Incrémenter PROJECT_VER (firmware/CMakeLists.txt)
# avant de lancer, le kiosk n'installe qu'une version
# strictement plus récente que la sienne.
set -euo pipefail
FW="$(cd "$(dirname "$0")/../firmware" && pwd)"
IDF_EXPORT="${IDF_EXPORT:-/Users/ethan/esp/esp-idf/export.sh}"
TOWER="${TOWER:-ulrich51@ai-tower}"
DEST="${DEST:-/mnt/ssd2/dev/nico/projet/agents/mission-control/kiosk-firmware}"
BUILD="${BUILD:-build-ota}"

. "$IDF_EXPORT" >/dev/null
cd "$FW"
idf.py -B "$BUILD" build
VERSION="$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["project_version"])' "$BUILD/project_description.json")"

# L'image contient les secrets (Wi-Fi, WireGuard, mot de passe) : droits 600.
ssh "$TOWER" "mkdir -p '$DEST' && chmod 700 '$DEST'"
scp "$BUILD/mission_control_kiosk.bin" "$TOWER:$DEST/firmware.bin.tmp"
# La version est écrite en dernier, une fois l'image complète en place.
ssh "$TOWER" "cd '$DEST' && chmod 600 firmware.bin.tmp && mv firmware.bin.tmp firmware.bin && echo '$VERSION' > version.txt"
echo "Publié : $VERSION"
