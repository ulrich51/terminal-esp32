# Terminal Mission Control — Waveshare ESP32-S3-Touch-LCD-4B

Firmware ESP-IDF pour afficher un résumé live de Mission Control
(`~/projet/agents/mission-control`) sur l'écran tactile 4" 480×480 du
boîtier 86 Box ESP32-S3 de Waveshare. Pas un portage du dashboard web
(Chromium est hors de portée d'un microcontrôleur) : une UI LVGL native
qui interroge un endpoint JSON compact (`/api/kiosk/summary`) et affiche
les tuiles choisies pour le kiosk (pied de page : version firmware), dans la même
palette noir/cyan que le dashboard.

## État

Version 1.2.0 : interface à tuiles et applications (voir ci-dessous).
Flashée en USB le 2026-12-04 ; démarrage, tunnel, login et réception de la
météo vérifiés au log série. Sortie haut-parleur : mesure par les micros peu
concluante, audibilité à confirmer à l'oreille. Le rendu des écrans reste à
valider sur la carte. La dernière version publiée par OTA est la 1.1.2. Le
rollback n'a pas été testé.

## Applications

Accueil façon smartphone, 4 tuiles par écran, au style de Mission Control
(équerres cyan, anneaux animés, logo). Barre d'état tactile : météo (ouvre la
prévision), roue crantée (ouvre les réglages), Wi-Fi/batterie (ouvre la config
Wi-Fi), heure (ouvre l'horloge).

- **Mission Control** : résumé live des projets (le kiosk d'origine).
- **English Coach** : conversation orale en anglais (niveau B1-B2) par sujet.
  Choisir un sujet : le coach salue, puis seul l'orbe blanc de Mission Control
  reste à l'écran (halo vert et yeux qui s'écarquillent avec la voix : à vous
  de parler ; regard en haut à gauche et halo bleu : réflexion ; bouche animée
  et expression selon la réplique : le coach parle ; sans halo, regard qui se
  promène : en pause, toucher pour parler ; yeux tristes et message rouge :
  erreur, toucher pour réessayer). Il cligne des yeux et s'assoupit après une
  minute de pause. La fin de phrase est détectée au silence (1,6 s ; 3 s si la
  phrase reste en suspens, un peu moins après une question) ; toucher envoie
  tout de suite, ou coupe la parole du coach. Pas de mots, dictionnaire ni
  flashcards, et la conversation n'est pas conservée. Après une mise en veille du
  modèle, la première réponse peut prendre jusqu'à une vingtaine de secondes ou
  plus (le modèle est réveillé dès l'ouverture de la tuile).
- **English Coach en flux** : `POST /api/kiosk/coach/stream` de Mission Control,
  par le tunnel WireGuard. La voix monte pendant que l'élève parle (IMA ADPCM
  16 kHz) ; à la première pause (0,3 s) le relais transcrit et prépare déjà la
  réponse ; celle-ci revient phrase par phrase et se joue dès la première, avec
  un petit mot d'attente (« Okay. », « I see. »…, réglables par
  `EC_KIOSK_FILLERS` sur la tour) si elle n'est pas prête. Le Wi-Fi reste sans
  économie d'énergie pendant une conversation. L'ancienne route
  `/api/kiosk/coach` reste servie pour les firmwares antérieurs.
  L'orbe réagit au doigt, comme sur le web : toucher la boule la chatouille
  (yeux « > < », rire) ; la toucher quand elle dort, ou glisser vite vers elle,
  la fait sursauter ; tourner autour avec le doigt lui donne le vertige
  (spirales) ; un doigt posé une seconde entre les yeux la fait loucher ; son
  regard suit le doigt. Un simple toucher garde son rôle (envoyer, couper,
  reprendre) ; un geste ou un appui long entre les yeux ne pilote rien.
- **Horloge** (heure de l'en-tête) : heure et date, tenues par la RTC (UTC). Fuseau Europe/Paris.
- **NTP** : `fr.pool.ntp.org`, `time.cloudflare.com` puis `pool.ntp.org` ;
  resynchronisation toutes les heures, recopiée dans la RTC. La page Date et
  heure affiche la dernière synchro.
- **Date et heure** (bouton de l'horloge) : heure
  automatique par SNTP (activée par défaut) ou saisie manuelle écrite dans la
  RTC. Une heure fausse peut bloquer le tunnel WireGuard.
- **Météo** (température de l'en-tête ou widget Mission Control) : conditions
  actuelles et prévision horaire depuis l'heure courante, via
  `GET /api/weather` de Mission Control, actualisée toutes les 10 minutes et à
  l'ouverture.
- **Réglages** (roue crantée de l'en-tête) :
  - *Wi-Fi* (2,4 GHz) : scan (SSID, RSSI, canal, sécurité), connexion au
    clavier tactile, état et MAC. « Hotspot + QR » ouvre un point d'accès
    WPA2 (mot de passe aléatoire) avec portail captif sur
    `http://192.168.4.1`. L'enregistrement (NVS) redémarre le terminal.
  - *Audio* : volume 0-100 par pas de 5 (NVS), musique de test (volume
    ajustable pendant la lecture), test micro (4 s d'enregistrement puis
    réécoute amplifiée).
  - *Affichage* : luminosité 10-100 % (NVS).
  - *Alimentation* : tension, pourcentage, état de charge (AXP2101),
    température CPU.
  - *À propos* : « Firmware Nico », versions, MAC, flash, PSRAM, écran, puces I2C détectées.

Libellés sans accents : les polices Montserrat intégrées à LVGL ne les ont
pas.

## Ce que contient le projet

- **Backend** (dans le repo `mission-control`, pas ici) : route
  `GET /api/kiosk/summary` (fonction `kiosk_summary()` de
  `server/server.py`). Payload volontairement petit, pensé pour un parsing
  `cJSON` direct. Les tuiles sont les projets `kiosk_visible: true`
  (indépendant de l'épinglage de la home), triés par `kiosk_order`. Toute
  évolution du payload se fait côté `mission-control`.
- **Firmware** (`firmware/`) : projet ESP-IDF basé sur l'exemple officiel
  Waveshare `02_lvgl_demo_v9`. Le composant BSP managé
  `waveshare/esp32_s3_touch_lcd_4b` 2.0.0 gère l'init ST7701 (RGB), GT911
  (tactile I2C), TCA9554 (expander) et AXP2101 (PMIC).
  - `main/svc_*.c` : services matériels (réglages NVS, Wi-Fi, hotspot,
    RTC, alimentation, audio, I2C).
  - `main/app_*.c`, `main/ui_theme.c` : shell à tuiles, horloge, heure,
    météo, réglages.
  - `main/ui_assets.c` : anneaux, logo et emojis météo, générés par
    `python3 scripts/gen-assets.py <chemin de mission-control>` (macOS,
    Pillow).
  - `main/mc_coach.c`, `main/mc_adpcm.c`, `main/app_coach.c` : English Coach
    (client du relais sur socket TCP, codec audio, écran de conversation). La liste des sujets doit rester identique à celle de
    `server/kiosk_coach.py` (Mission Control).
  - `main/orb.c` : l'avatar « orb » de `shared/avatar-widget/avatar.js`,
    redessiné sur le terminal (C sans LVGL, RGB565, seuls les yeux et la bouche
    sont redessinés d'une image à l'autre, sauf pendant le saut de surprise ;
    ni vidéo ni réseau).
  - `main/mc_client.c` : `POST /api/login` (cookie de session),
    `GET /api/kiosk/summary`, parsing `cJSON`.
  - `main/mc_wg.c` : tunnel WireGuard vers AI-Tower (composant
    `trombik/esp_wireguard`), monté juste après le Wi-Fi. L'horloge est
    d'abord synchronisée par SNTP (obligatoire pour le handshake).
  - `main/mc_ui.c` : écran LVGL (palette reprise de `web/style.css`). Entre
    la topbar et la grille des tuiles : une ligne de widgets (masquée si
    aucun n'est actif), alimentée par la clé `"widgets"` du payload — v1 :
    météo, avec les mêmes emojis que le dashboard. Le catalogue et la sélection
    des widgets vivent côté serveur (`data/kiosk-widgets.json`, page
    `web/terminal-esp32.html`).
  - `main/Kconfig.projbuild` : réglages propres au déploiement (Wi-Fi, hôte,
    mots de passe, clés WireGuard), saisis via `idf.py menuconfig`.
- **Référence vendorisée** (gitignorée, `vendor-ws/`) : clone de
  `waveshareteam/ESP32-S3-Touch-LCD-4B` — schémas
  (`vendor-ws/hardware/schematics/`), audit de pinout
  (`vendor-ws/hardware/pin-audit.md`) et autres exemples (AXP2101,
  esp-brookesia, analyseur de spectre…) pour de futures extensions.

## Utilisation tactile

- Toucher une tuile : vue détail (description, dernier commit). Toucher à
  nouveau pour fermer.
- Bouton rafraîchir (haut de la page Mission Control) : lance un rescan Mission Control
  (`POST /api/rescan`) puis recharge l'écran.

Les polices LVGL embarquées n'ont pas les accents : le serveur envoie les
textes de détail en ASCII.

## Mise à jour OTA

1. Incrémenter `PROJECT_VER` dans `firmware/CMakeLists.txt`.
2. Lancer `scripts/publish-ota.sh` (build puis copie sur AI-Tower).
3. Au poll suivant, si la version publiée est plus récente (`x.y.z`), le
   kiosk télécharge l'image via le tunnel, redémarre, et la valide après son
   premier fetch réussi. Après un échec, nouvel essai une heure plus tard.

Si la nouvelle image redémarre avant d'être validée, le bootloader revient
à la précédente et cette version n'est plus réinstallée. Une image qui
tourne sans jamais joindre le serveur reste en attente jusqu'au prochain
redémarrage (couper l'alimentation déclenche le retour).

L'image contient les secrets (Wi-Fi, clé WireGuard, mot de passe) : elle
reste dans `kiosk-firmware/` sur la tour (gitignoré, servi derrière le
login). Un changement de table de partitions ou de bootloader impose un
flash USB.

## Build et flash

ESP-IDF `release/v5.5`, installé dans `/Users/ethan/esp/esp-idf` (machine
partagée). Brancher le board en USB-C sur le port marqué **« USB TO
UART »** (pont CH343P avec auto-reset) ; le port « USB-OTG » alimente mais
ne flashe pas.

```bash
cd /Users/nico/projet/esp32/mission-control-kiosk/firmware
. /Users/ethan/esp/esp-idf/export.sh
idf.py -B build-ota menuconfig   # menu « Mission Control Kiosk », si un réglage change
idf.py -B build-ota -p /dev/cu.usbmodem* build flash monitor   # Ctrl+] pour quitter
```

## Configuration (`idf.py menuconfig`)

- Wi-Fi : SSID et mot de passe par défaut, utilisés tant que rien n'est
  enregistré depuis l'écran Réglages.
- `MC_HOST` : `10.66.0.1`, l'IP de la tour **dans le tunnel** — jamais son
  IP LAN, rien n'y écoute.
- `MC_WG_PRIVATE_KEY` / `MC_WG_SERVER_PUBLIC_KEY` : voir
  `wg-secrets.local.md` (gitignoré).
- `MC_WG_SERVER_ENDPOINT` / `MC_WG_SERVER_PORT` : IP publique de la box,
  port `28765`.
- `MC_LOGIN_PASSWORD` : mot de passe défini côté serveur par
  `python3 server/auth.py set-password`.
- `MC_POLL_INTERVAL_SECONDS` : 15 par défaut.

`firmware/sdkconfig` contient ces secrets en clair : gitignoré, à ne
jamais committer.

## Installation côté réseau (une seule fois)

- Box Internet : port-forward `UDP 28765` → `192.168.1.52` (AI-Tower).
- Sur la tour : exécuter `setup-wg-kiosk.local.sh` (racine du repo,
  gitignoré), qui installe WireGuard, monte le tunnel et configure le DNAT.

## Dépannage

Si l'écran affiche une erreur rouge, vérifier dans l'ordre :

1. Wi-Fi (SSID, mot de passe).
2. Tunnel : `ssh ulrich51@ai-tower "sudo wg show wg-kiosk"` doit montrer un
   handshake récent. Sinon, vérifier le port-forward et l'IP publique de la
   box.
3. Mot de passe Mission Control.
4. Sur la tour : `curl http://127.0.0.1:8765/api/kiosk/summary`.

Pièges déjà rencontrés :

- **Crash Guru Meditation (LoadProhibited) à la connexion WireGuard** :
  `CONFIG_LWIP_PPP_SUPPORT=y` doit rester actif (explication dans
  `firmware/sdkconfig.defaults`). Un `sdkconfig` existant ne reprend pas
  automatiquement les changements de `sdkconfig.defaults`.
- **`Connection reset by peer` au login** : `MC_HOST` pointe sur l'IP LAN au
  lieu de `10.66.0.1`.

## Accès distant via WireGuard

Le kiosk peut être sur un réseau complètement différent de celui d'AI-Tower
(cas prévu dès la conception : pas besoin que le kiosk soit sur le LAN
domicile). Accès réalisé via un tunnel WireGuard **dédié** (pas le client
Tailscale — pas de portage officiel pour ESP32 — mais le protocole
WireGuard brut via le composant `trombik/esp_wireguard`), plutôt que
d'exposer tout le dashboard publiquement :

- Côté tour : service `wg-quick@wg-kiosk` (`/etc/wireguard/wg-kiosk.conf`,
  port `28765/UDP`), IP tunnel
  `10.66.0.1/24`, règle DNAT `wg-kiosk → 127.0.0.1:8765` (le bind du service systemd
  `mission-control` reste `127.0.0.1`, inchangé — pas de conflit avec
  `tailscale serve` qui occupe déjà `100.125.66.50:8765`).
- Côté ESP32 : IP tunnel `10.66.0.2/32`, clé publique/privée générées une
  fois (voir menuconfig `MC_WG_*`), endpoint = IP publique de la box
  domicile (`176.133.212.31` au moment de l'écriture — **peut changer**
  si la box redémarre ; passer à un DDNS si le kiosk perd la connexion
  après une coupure Internet prolongée).
- Une fois le tunnel up, `mc_client.c` parle en HTTP simple à
  `10.66.0.1:8765` (chiffrement déjà assuré par WireGuard, pas de TLS
  nécessaire en plus) — accès au dashboard complet, pas juste
  `/api/kiosk/summary`.

## Hors scope

- Annulation d'écho (AEC) : non implémentée, elle demande le composant
  `espressif/esp-sr`. English Coach écoute donc seulement quand le coach se
  tait.
- IMU QMI8658 et boutons PWR/BOOT : pas de fonction associée.
- Réseaux Wi-Fi WEP, WPA (première version) et d'entreprise (802.1X).
- Pas de DDNS configuré — l'endpoint WireGuard pointe sur l'IP publique
  actuelle de la box, à mettre à jour (`idf.py menuconfig` + reflash) si
  elle change et que le kiosk perd la connexion.
