# `ttgo_web` — Interface Web autonome pour émission et réception SSDV LoRa

`ttgo_web` transforme un module **TTGO LoRa32 (SX1278 433 MHz + OLED SSD1306)** en point d'accès (ou client Wi-Fi) hébergeant une application Web **100 % hors-ligne** dans sa mémoire SPIFFS.

---
## Installation automatique du [firmware](https://f4goh.github.io/ssdv/index.html) ttgo WEB (pas de compilation)

## 1. Fonctionnalités principales

- **100 % autonome (hors-ligne)** : tous les fichiers Web (`index.html`, `style.css`, `app.js`) sont stockés dans le **SPIFFS** de l'ESP32, sans aucun lien ou CDN externe.
- **Afficheur OLED SSD1306 intégré** : affiche en temps réel :
  - le mode Wi-Fi (`WiFi: AP` ou `WiFi: CLIENT`),
  - le SSID et l'adresse IP,
  - la fréquence, SF et BW LoRa actifs,
  - l'état TX/RX (nombre de paquets et RSSI).
  
  ![oled](images/oled.jpg)
  
- **Onglet Émission (TX)** :
  - Prise de photo directe depuis l'appareil photo du smartphone ou choix dans la galerie.
  - Redimensionnement et recadrage côté navigateur en **QVGA (320×240)**, **VGA (640×480)** ou **SVGA (800×592)** *(592 px car SSDV impose des dimensions multiples de 16)*.
  - Incrustation optionnelle du **Callsign**, du **Locator** et de la résolution.
  - Aperçu en direct avant envoi, puis encodage SSDV et transmission LoRa non-bloquante (intervalle de 80 ms entre paquets pour fiabiliser la réception).
  
  ![TX](images/TX.png)
  
- **Onglet Réception (RX)** :
  - Stockage des paquets reçus **en RAM** (aucun accès SPIFFS pendant la réception, évitant les pertes de paquets).
  - Décodage progressif en temps réel : l'image s'affiche **ligne par ligne** sur l'écran au fur et à mesure de l'arrivée des paquets.
  - Affichage des blocs manquants, RSSI/SNR, bouton **Sauvegarder JPEG** et bouton **Réinitialiser écoute** (efface le tampon et relance le récepteur SX1278).

![RX](images/RX.png)
  
- **Onglet Config** :
  - Wi-Fi : Point d'Accès (**AP**) ou Client (**STA**). **En mode Client (STA), si la box est hors de portée (ex. démonstration sur le terrain), le TTGO bascule automatiquement en mode AP (`TTGO-SSDV` / `192.168.4.1`) au bout de 12 secondes** sans effacer la config STA.
  - LoRa : Fréquence (MHz), Bande passante (62.5 / 125 / 250 / 500 kHz), SF (7–12), CR (4/5–4/8), Puissance (2–17 dBm).
  - Station : Callsign (max 6 car.), Locator Maidenhead, taille d'image par défaut, qualité SSDV (0–7).
  - **Transfert HTTP POST (Réception)** : option radio **Activé / Désactivé** pour envoyer automatiquement l'image JPEG complète par `HTTP POST` vers un serveur distant (ex. `http://192.168.1.50:8080/upload`).
  - Sauvegarde persistante en mémoire flash NVS (`Preferences`).

![CONFIG](images/CONFIG.png)

---

## 4. Serveur Python de réception HTTP POST (`server_rx.py`)

Si vous activez l'option **Transfert HTTP POST** dans l'onglet **Config**, lancez sur votre PC/serveur :

```bash
python3 ttgo_web/server_rx.py --port 8080 --dir ./received_images
```

Puis configurez l'URL dans le TTGO (ex. `http://<IP_DU_PC>:8080/upload`). Chaque image complète reçue par LoRa sera automatiquement enregistrée sur le disque dur (`received_images/<CALLSIGN>_id<N>_<DATE>.jpg` et `latest.jpg`).

---

## 2. Flasher le TTGO LoRa32

> **Important :** Il faut flasher **à la fois** le firmware (`upload`) **et** le système de fichiers SPIFFS (`uploadfs`).

```bash
cd ttgo_web
pio run -t upload
pio run -t uploadfs
```

*(Pour une carte TTGO LoRa32 V2.1, utilisez `-e ttgo-lora32-v21`.)*

---

## 3. Première connexion

1. À la mise sous tension, l'écran OLED affiche :
   - `WiFi: AP (TTGO-SSDV)`
   - `IP: 192.168.4.1`
2. Connectez votre smartphone ou PC au réseau Wi-Fi **`TTGO-SSDV`** (mot de passe par défaut : **`12345678`**).
3. Ouvrez un navigateur sur **`http://192.168.4.1`**.
4. Dans l'onglet **Config**, personnalisez votre **Callsign**, **Locator** et les paramètres **LoRa** (par défaut : `434.650 MHz`, `BW 125 kHz`, `SF8`, `CR 4/5`).

Où se trouve le délai entre chaque paquet émis ?
Raspberry Pi (rpi_send) : lora_send.cpp — std::this_thread::sleep_for(std::chrono::milliseconds(20)); (20 ms actuellement, modifiable si vous souhaitez augmenter à 80 ms comme ttgo_web).
TTGO série (ttgo_send) : main.cpp — delay(20); (20 ms).
TTGO Web (ttgo_web) : main.cpp — #define TX_PACKET_INTERVAL_MS 80 (80 ms, non-bloquant).

## 4. Tests en réception

- Image en QVGA
![ssdv_qvga](images/ssdv_qvga.jpg)

- Image en SVGA

![ssdv_svga](images/ssdv_svga.jpg)
![svga](images/svga.png)


## 5. Sources

- [TomasTT7/LoRa_SSDV](https://github.com/TomasTT7/LoRa_SSDV)
- [KevWal/ESP32-Cam-Pico-Project (Code)](https://github.com/KevWal/ESP32-Cam-Pico-Project/tree/main/Code)
- [RoelKroes/TBTracker-ESP32](https://github.com/RoelKroes/TBTracker-ESP32)

