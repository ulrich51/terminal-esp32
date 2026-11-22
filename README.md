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
  - `main/mc_ui.c` : écran LVGL (palette reprise de `web/style.css`
    `:root` — fond `#05070a`, cyan `#22d3ee`, bordures `#2c3a4a`).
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

1. **Finir l'install ESP-IDF** si pas déjà fait (voir ci-dessus).
2. **Source l'environnement** dans le terminal :
   ```bash
   . ~/esp/esp-idf/export.sh
   ```
3. **Configurer** (SSID Wi-Fi, mot de passe Wi-Fi, IP de l'instance
   Mission Control à afficher, mot de passe Mission Control) :
   ```bash
   cd ~/projet/agents/mission-control-kiosk/firmware
   idf.py menuconfig
   # → Mission Control Kiosk  (tout en haut du menu principal)
   ```
   Par défaut la cible est le Mac (`192.168.1.52` à ajuster — IP LAN du
   Mac, pas celle de la tour : voir la note dans `main/Kconfig.projbuild`
   sur `MC_HOST`, la tour n'écoute qu'en loopback+Tailscale, pas en LAN
   direct). Le mot de passe Mission Control est celui déjà défini via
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
     "connecté" après le premier login+fetch (quelques secondes).
   - Les tuiles épinglées de Mission Control apparaissent avec leur
     statut (point vert ACTIF / jaune RALENTI / gris DORMANT).
   - Épingler/désépingler un projet dans le dashboard web doit se
     refléter sur l'écran au rafraîchissement suivant (15s par défaut,
     réglable via `MC_POLL_INTERVAL_SECONDS` dans le menuconfig).
   - Si l'écran affiche un message d'erreur rouge : vérifier dans l'ordre
     Wi-Fi (SSID/mdp), puis `curl http://<MC_HOST>:8765/api/kiosk/summary`
     depuis un Mac sur le même réseau pour isoler Wi-Fi vs backend vs
     mot de passe.

## Hors scope (v1)

- Pas de tactile exploité encore (GT911 déjà initialisé par le BSP,
  prêt pour un futur ajout — ex. taper une tuile pour voir plus de
  détail, ou déclencher un rescan).
- Pas d'OTA (mise à jour par USB uniquement pour l'instant).
- Pas de portage sur la tour (AI-Tower n'écoute qu'en loopback+Tailscale
  sur son interface LAN ; pointer le kiosk dessus demanderait d'ouvrir
  un bind LAN dédié côté service systemd, hors scope ici).
- Pas de provisioning Wi-Fi à l'exécution (SmartConfig/BLE) — SSID/mdp
  fixés à la compilation via Kconfig, à changer avec un nouveau
  `idf.py menuconfig` + reflash si le réseau change.
