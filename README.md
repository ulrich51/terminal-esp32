# Mission Control Kiosk — Waveshare ESP32-S3-Touch-LCD-4B

Firmware ESP-IDF pour afficher un résumé live de Mission Control
(`~/projet/agents/mission-control`) sur l'écran tactile 4" 480×480 du
boîtier 86 Box ESP32-S3 de Waveshare. Pas un portage du dashboard web
(Chromium est hors de portée d'un microcontrôleur) : une UI LVGL native
qui interroge un nouvel endpoint JSON compact (`/api/kiosk/summary`,
ajouté côté serveur) et affiche les tuiles épinglées + compteurs de
statut, dans la même palette noir/cyan que le dashboard.

Préparé **avant réception du board** — tout ce qui ne nécessite pas le
matériel physique est fait. Reste à faire à réception : voir
« Jour J » ci-dessous, normalement < 15 min.

## Ce qui est déjà prêt

- **Backend** : route `GET /api/kiosk/summary` ajoutée dans
  `mission-control/server/server.py` (fonction `kiosk_summary()`) —
  payload volontairement petit (projets épinglés + compteurs), pensé
  pour un parsing `cJSON` direct sans flux ni pagination. Déjà testable
  aujourd'hui : `curl http://localhost:8765/api/kiosk/summary`.
- **Firmware** (`firmware/`) : projet ESP-IDF complet basé sur l'exemple
  officiel Waveshare `02_lvgl_demo_v9` (composant BSP managé
  `waveshare/esp32_s3_touch_lcd_4b` 2.0.0 qui gère l'init ST7701 (RGB) +
  GT911 (tactile I2C) + TCA9554 (expander) + AXP2101 (PMIC) — pas besoin
  de réécrire ces drivers).
  - `main/mc_client.c` : Wi-Fi STA, `POST /api/login` (cookie de session,
    même flux qu'un iPad/iPhone sur le LAN — voir AGENTS.md « Accès
    distant »), `GET /api/kiosk/summary`, parsing `cJSON`.
  - `main/mc_wg.c` : tunnel WireGuard vers AI-Tower (composant
    `trombik/esp_wireguard`) — monté juste après le Wi-Fi, avant tout
    appel `mc_client`. Sync l'horloge par SNTP d'abord (obligatoire pour
    le handshake WireGuard). IP de l'ESP32 dans le tunnel : `10.66.0.2` ;
    IP de la tour dans le tunnel : `10.66.0.1` (voir « Accès distant via
    WireGuard » ci-dessous).
  - `main/mc_ui.c` : écran LVGL (palette reprise de `web/style.css`
    `:root` — fond `#05070a`, cyan `#22d3ee`, bordures `#2c3a4a`). Entre
    la topbar et la grille des tuiles épinglées : une ligne de widgets
    dédiés kiosk (masquée si aucun n'est activé), alimentée par la clé
    `"widgets"` de `/api/kiosk/summary` — v1 : météo (icône dessinée à
    la main en primitives LVGL, pas d'image/police embarquée), activable
    depuis la tuile TERMINAL ESP32 du dashboard web (page
    `web/terminal-esp32.html`, côté `mission-control`). Le catalogue de
    widgets et leur sélection vivent entièrement côté serveur
    (`data/kiosk-widgets.json`) — ce firmware se contente de rendre ce
    que `"widgets"` contient, sans connaître le catalogue à l'avance.
  - `main/Kconfig.projbuild` : tout le réglage spécifique au lieu de
    déploiement (SSID Wi-Fi, hôte Mission Control, mot de passe) est
    centralisé ici, à renseigner via `idf.py menuconfig` — rien en dur
    dans le code.
- **Toolchain** : clone ESP-IDF `release/v5.5` en cours dans
  `~/esp/esp-idf` (version utilisée par la CI Waveshare pour ce board).
  Vérifier l'avancement : `ls ~/esp/esp-idf/install.sh` existe déjà si le
  clone est fini ; sinon relancer `cd ~/esp/esp-idf && ./install.sh esp32s3`.
- **Référence vendorisée** (gitignorée, `vendor-ws/`) : clone du repo
  officiel `waveshareteam/ESP32-S3-Touch-LCD-4B` — schémas matériels
  (`vendor-ws/hardware/schematics/`), audit de pinout
  (`vendor-ws/hardware/pin-audit.md`), et tous les autres exemples
  (`01_AXP2101`, `03_esp-brookesia`, `04_Immersive_block`,
  `05_Spec_Analyzer`) en cas d'extension future (IMU, RTC, audio).

## Jour J — à réception du board

0. **Avant même de toucher au board** :
   - Port-forward sur la box Internet du domicile : `UDP 28765` →
     `192.168.1.52` (AI-Tower).
   - Sur la tour (`ssh ulrich51@ai-tower`) : exécuter
     `setup-wg-kiosk.local.sh` (racine de ce repo, gitignoré) — installe
     WireGuard, monte le tunnel, configure le DNAT vers Mission Control.
     Vérifier à la fin que `sudo wg show wg-kiosk` affiche bien le peer.
1. **Finir l'install ESP-IDF** si pas déjà fait (voir ci-dessus).
2. **Source l'environnement** dans le terminal :
   ```bash
   . ~/esp/esp-idf/export.sh
   ```
3. **Configurer** (SSID Wi-Fi, mot de passe Wi-Fi, clés WireGuard,
   mot de passe Mission Control) :
   ```bash
   cd ~/projet/agents/mission-control-kiosk/firmware
   idf.py menuconfig
   # → Mission Control Kiosk  (tout en haut du menu principal)
   ```
   Par défaut la cible est AI-Tower via le tunnel WireGuard dédié
   (`MC_HOST=10.66.0.1`, voir « Accès distant via WireGuard » ci-dessous).
   Clés `MC_WG_PRIVATE_KEY`/`MC_WG_SERVER_PUBLIC_KEY` à copier depuis
   `wg-secrets.local.md` (racine du repo, gitignoré — déjà généré). Le mot de passe
   Mission Control est celui déjà défini via
   `python3 server/auth.py set-password` — laisser vide uniquement si
   aucun mot de passe n'est configuré côté serveur.
4. **Brancher le board en USB-C sur le port marqué "USB TO UART"** (pas
   "USB-OTG" — c'est le pont CH343P avec le circuit auto-reset DTR/RTS
   utilisé pour le flash ; l'autre port alimente mais ne flashe pas).
5. **Flasher et observer les logs** :
   ```bash
   idf.py -p /dev/tty.usbmodem* build flash monitor
   ```
   (`idf.py` complète le port automatiquement si un seul device est
   branché ; `Ctrl+]` pour quitter le monitor série.)
6. **Vérifier** :
   - L'écran affiche "MISSION CONTROL" en cyan, puis bascule sur
     "connecté" après le Wi-Fi → sync horloge SNTP → tunnel WireGuard →
     login → fetch (quelques secondes).
   - Les tuiles épinglées de Mission Control apparaissent avec leur
     statut (point vert ACTIF / jaune RALENTI / gris DORMANT).
   - Épingler/désépingler un projet dans le dashboard web doit se
     refléter sur l'écran au rafraîchissement suivant (15s par défaut,
     réglable via `MC_POLL_INTERVAL_SECONDS` dans le menuconfig).
   - Si l'écran affiche un message d'erreur rouge : vérifier dans l'ordre
     Wi-Fi (SSID/mdp), puis le tunnel WireGuard (`sudo wg show wg-kiosk`
     sur la tour doit montrer un handshake récent), puis le mot de passe.

## Accès distant via WireGuard

Le kiosk peut être sur un réseau complètement différent de celui d'AI-Tower
(cas prévu dès la conception : pas besoin que le kiosk soit sur le LAN
domicile). Accès réalisé via un tunnel WireGuard **dédié** (pas le client
Tailscale — pas de portage officiel pour ESP32 — mais le protocole
WireGuard brut via le composant `trombik/esp_wireguard`), plutôt que
d'exposer tout le dashboard publiquement :

- Côté tour : service `wg-quick@wg-kiosk` (`/etc/wireguard/wg-kiosk.conf`,
  port `28765/UDP`, voir `~/.claude/PORTS.md`), IP tunnel `10.66.0.1/24`,
  règle DNAT `wg-kiosk → 127.0.0.1:8765` (le bind du service systemd
  `mission-control` reste `127.0.0.1`, inchangé — pas de conflit avec
  `tailscale serve` qui occupe déjà `100.125.66.50:8765`).
- Côté ESP32 : IP tunnel `10.66.0.2/32`, clé publique/privée générées une
  fois (voir menuconfig `MC_WG_*`), endpoint = IP publique de la box
  domicile (`176.133.212.31` au moment de l'écriture — **peut changer**
  si la box redémarre ; passer à un DDNS si le kiosk perd la connexion
  après une coupure Internet prolongée).
- Port-forward UDP `28765` → `192.168.1.52` (AI-Tower) requis sur la box
  Internet du domicile — à faire manuellement sur l'interface de la box.
- Une fois le tunnel up, `mc_client.c` parle en HTTP simple à
  `10.66.0.1:8765` (chiffrement déjà assuré par WireGuard, pas de TLS
  nécessaire en plus) — accès au dashboard complet, pas juste
  `/api/kiosk/summary`.

## Hors scope (v1)

- Pas de tactile exploité encore (GT911 déjà initialisé par le BSP,
  prêt pour un futur ajout — ex. taper une tuile pour voir plus de
  détail, ou déclencher un rescan).
- Pas d'OTA (mise à jour par USB uniquement pour l'instant).
- Pas de provisioning Wi-Fi à l'exécution (SmartConfig/BLE) — SSID/mdp
  fixés à la compilation via Kconfig, à changer avec un nouveau
  `idf.py menuconfig` + reflash si le réseau change.
- Pas de DDNS configuré — l'endpoint WireGuard pointe sur l'IP publique
  actuelle de la box, à mettre à jour (`idf.py menuconfig` + reflash) si
  elle change et que le kiosk perd la connexion.
