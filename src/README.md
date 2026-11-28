# Transmission d'images SSDV par LoRa pour Ballon Sonde (320×256)

Ce projet met en œuvre la transmission d'images JPEG **320×256 pixels** via le protocole **SSDV** (*Slow Scan Digital Video*, de Philip Heron — [codeberg.org/fsphil/ssdv](https://codeberg.org/fsphil/ssdv)) sur modulation **LoRa (434,650 MHz)** :

## Tests unitaires annexes

1. **`ttgo_send/`** : Émetteur de test sur **TTGO LoRa32 (SX1278)** avec image `test.jpg` en SPIFFS et contrôle via console série (`e` pour encoder, `s` pour envoyer).
2. **`ttgo_receive/`** : Récepteur sur **TTGO LoRa32 (SX1278)** stockant les paquets en RAM, reconstituant le JPEG en SPIFFS puis le transférant au PC via série, accompagné du script Python **`pc_receive.py`**.
3. **`rpi_send/`** : Émetteur embarqué pour **Raspberry Pi Zero** avec caméra CSI et module LoRa **RA-02 (SX1278)** sur SPI (`install.sh`, `ssdv_encode`, `lora_send`, `send.sh`).

---

## 1. Le protocole SSDV en détail et son adaptation à LoRa

### 1.1 Pourquoi SSDV plutôt qu'un simple transfert JPEG ?
Un fichier JPEG classique est extrêmement sensible à la perte d'octets : si un seul paquet radio est perdu, les tables de Huffman et les différences DC suivantes deviennent illisibles et le reste de l'image est détruit.

**SSDV** résout ce problème en découpant le flux JPEG en **paquets autonomes de taille fixe (256 octets)** :
- Chaque paquet contient l'identifiant du **premier MCU** (*Minimum Coded Unit*, bloc de 16×16 pixels en sous-échantillonnage 4:2:0) qui débute dans le paquet, son décalage en octets (`mcu_offset`) et les valeurs DC réinitialisées (équivalent aux *Restart Markers* JPEG `DRI`/`RSTn`).
- Les tables de quantification (`DQT`) et de Huffman (`DHT`) sont normalisées et compactées directement dans les métadonnées d'en-tête (indice de qualité `0..7` et `mcu_mode`), ce qui évite d'avoir à transmettre les en-têtes JPEG complets dans chaque trame.
- Ainsi, **si un paquet LoRa est perdu en vol**, seul un bloc horizontal de MCU est manquant (affiché en gris/noir ou ignoré) et **le décodage reprend proprement dès le paquet suivant**.

### 1.2 Structure d'un paquet SSDV (256 octets)

Un paquet SSDV brut fait exactement **256 octets** (`0x100`) :

#### Mode Normal avec FEC (`SSDV_TYPE_NORMAL = 0x00`, type `0x66`)
| Champ | Taille | Description |
| :--- | :---: | :--- |
| **Sync Byte** | 1 octet | `0x55` (synchronisation de trame) |
| **Packet Type** | 1 octet | `0x66` (mode normal avec Reed-Solomon) |
| **Callsign** | 4 octets | Indicatif radio (max 6 car. `A-Z0-9`) encodé en **Base-40** (`uint32_t` big-endian) |
| **Image ID** | 1 octet | Numéro d'image `0..255` (incrémenté à chaque nouvelle photo) |
| **Packet ID** | 2 octets | Numéro séquentiel du paquet dans l'image (`0..65535`, big-endian) |
| **Width / 16** | 1 octet | Largeur en blocs de 16 px (`320 / 16 = 20 = 0x14`) |
| **Height / 16** | 1 octet | Hauteur en blocs de 16 px (`256 / 16 = 16 = 0x10`) |
| **Flags** | 1 octet | Bits `7..6`: réservés, `5..3`: qualité (`0..7` ^ 4), `2`: EOI (fin d'image), `1..0`: `mcu_mode` |
| **MCU Offset** | 1 octet | Offset en octets du premier MCU complet dans le payload |
| **MCU ID** | 2 octets | Index du premier MCU complet dans le paquet (`0xFFFF` si aucun) |
| **Payload JPEG** | 205 octets | Données entropiques JPEG ré-encodées SSDV |
| **CRC-32** | 4 octets | Checksum CRC-32 calculé sur `Packet Type` + En-tête + Payload (219 octets) |
| **FEC Reed-Solomon** | 32 octets | Code `RS(255, 223)` corrigeant jusqu'à 16 octets erronés par paquet |

#### Mode Sans FEC (`SSDV_TYPE_NOFEC = 0x01`, type `0x67`) — Utilisé sur LoRa
Sur LoRa, la couche physique intègre déjà son propre entrelacement, un **Coding Rate** (FEC matériel 4/5 à 4/8) et un **CRC matériel** de trame. Ajouter 32 octets de Reed-Solomon est redondant et réduit le débit utile de ~15 %.
En mode `SSDV_TYPE_NOFEC` :
- Les **32 octets de Reed-Solomon** sont supprimés et réalloués au **Payload JPEG**, qui passe de **205 à 237 octets utiles** par paquet (soit ~13,5 % de paquets en moins pour une même image).
- La taille totale du paquet reste de **256 octets** (`1 + 14 + 237 + 4 = 256`).

### 1.3 Contrainte matérielle du SX1278 (255 octets max)
Le FIFO matériel du composant LoRa **Semtech SX1278** (présent sur les modules TTGO LoRa32 et RA-02) a une capacité maximale de **255 octets** en mode *Explicit Header*, alors qu'un paquet SSDV mesure **256 octets**.

**Solution standard HAB / UKHAS appliquée ici :**
1. **À l'émission (`ttgo_send` et `rpi_send`)** : on retire le premier octet de synchronisation `0x55` (`pkt[0]`), qui est constant pour tous les paquets, et on transmet les **255 octets restants** (`&pkt[1]`).
2. **À la réception (`ttgo_receive`)** : dès qu'une trame LoRa de 255 octets est reçue, on réinsère `0x55` en tête (`pkt[0] = 0x55`) pour reconstituer le paquet SSDV standard de 256 octets avant de le passer à `ssdv_dec_is_packet()` et `ssdv_dec_feed()`.

---

## 2. Paramètres LoRa pour Ballon Sonde

La fréquence retenue est **434,650 MHz** (bande ISM 433 MHz / bande amateur 70 cm).

| Usage / Profil | Bande passante (BW) | Spreading Factor (SF) | Coding Rate (CR) | Temps par paquet (255 o) | Durée SSDV (~13,5 Ko / ~57 pqts) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Standard Ballon (Compromis idéal)** | **125 kHz** | **SF8** ou **SF9** | **4/5** | ~420 ms (SF8) / ~760 ms (SF9) | **~24–45 s (SF8)** à **~45–85 s (SF9)** |
| Haut débit / Images fréquentes | 250 kHz | SF7 ou SF8 | 4/5 | ~120 ms (SF7) / ~210 ms (SF8) | ~13 s (SF7) à ~24 s (SF8) |
| Télémétrie GPS seule (secours) | 125 kHz | SF10 ou SF11 | 4/5 ou 4/8 | — | (paquet GPS en ~0,5 s) |

> **Note** : Dans tous les firmwares générés (`ttgo_send`, `ttgo_receive`, `rpi_send`), le profil actif par défaut est **Standard Ballon** : `434,650 MHz`, `BW = 125 kHz`, `SF8`, `CR = 4/5`, `SyncWord = 0x12`, `CRC = ON`, `Puissance = 17 dBm`.

---

## 3. Test sur 2 modules TTGO LoRa32

### 3.1 Émetteur (`ttgo_send/`)
- Fichier source : [`ttgo_send/src/main.cpp`](ttgo_send/src/main.cpp)
- Image de test SPIFFS : [`ttgo_send/data/test.jpg`](ttgo_send/data/test.jpg) (320×256 px)
- Binaires générés :
  - [`ttgo_send/firmware.bin`](ttgo_send/firmware.bin)
  - [`ttgo_send/spiffs.bin`](ttgo_send/spiffs.bin)

**Flasher le TTGO émetteur (firmware + SPIFFS) :**
```bash
cd ttgo_send
pio run -t upload
pio run -t uploadfs
pio device monitor -b 115200
```
**Utilisation dans la console série (115200 bauds) :**
- Touche **`e`** : encode `/test.jpg` (SPIFFS) vers `/test.ssdv` (SPIFFS).
- Touche **`s`** : transmet `/test.ssdv` paquet par paquet en LoRa (`434,650 MHz`, `SF8`, `BW 125 kHz`, `CR 4/5`).
- Touche **`i`** : affiche la taille des fichiers présents en SPIFFS.

### 3.2 Récepteur (`ttgo_receive/`) + PC Python
- Fichier source TTGO : [`ttgo_receive/src/main.cpp`](ttgo_receive/src/main.cpp)
- Binaire généré : [`ttgo_receive/firmware.bin`](ttgo_receive/firmware.bin)
- Script PC : [`ttgo_receive/pc_receive.py`](ttgo_receive/pc_receive.py)

**Flasher le TTGO récepteur :**
```bash
cd ttgo_receive
pio run -t upload
```

**Lancer la réception sur PC :**
```bash
pip install pyserial
python3 ttgo_receive/pc_receive.py --port /dev/ttyUSB0 --baud 115200 --out test.jpg
```
Le TTGO écoute en continu, stocke les paquets SSDV en RAM, reconstruit le fichier JPEG dès réception du flag `EOI` (ou après timeout si un paquet manque), l'enregistre en SPIFFS (`/test.jpg`), puis l'envoie sur le port série encadré par `SSDV_JPG_START:<taille>:<crc32>` et `SSDV_JPG_END`. Le script Python vérifie le CRC-32 et enregistre `test.jpg`.

---

## 4. Émetteur embarqué Raspberry Pi Zero + Caméra + RA-02 (`rpi_send/`)

### 4.1 Câblage GPIO (RA-02 SX1278 ↔ Raspberry Pi Zero)

| Signal RA-02 | GPIO (BCM) | Broche physique (Header 40 pins) | Rôle |
| :--- | :---: | :---: | :--- |
| **3.3V** | — | Pin 1 ou 17 | Alimentation 3,3 V (jamais 5 V !) |
| **GND** | — | Pin 6, 9, 14, 20, 25 | Masse |
| **SCK** | **GPIO 11** | Pin 23 | Horloge SPI0 (`SCLK`) |
| **MOSI** | **GPIO 10** | Pin 19 | Données Maître → Esclave (`MOSI`) |
| **MISO** | **GPIO 9** | Pin 21 | Données Esclave → Maître (`MISO`) |
| **NSS (CS)** | **GPIO 8** | Pin 24 | Chip Select SPI0 (`CE0`) |
| **RST** | **GPIO 0** | Pin 27 | Reset matériel SX1278 (`ID_SD`) |
| **DIO0** | **GPIO 22** | Pin 15 | Interruption `TxDone` |

> **Attention concernant GPIO 0 (Pin 27 / `ID_SD`) :** Sur Raspberry Pi, les broches GPIO 0 et GPIO 1 servent normalement à la détection d'EEPROM HAT au démarrage. Assurez-vous qu'aucun HAT I2C0 n'est branché et ne forcez pas `i2c_vc` dans `config.txt` afin que GPIO 0 reste libre pour la ligne `RST` du RA-02.

### 4.2 Installation et compilation sur Raspberry Pi Zero
Copiez le répertoire `rpi_send/` sur le Raspberry Pi Zero puis exécutez :
```bash
cd rpi_send
chmod +x install.sh send.sh
./install.sh
```
Le script `install.sh` :
1. Installe `g++`, `make`, `imagemagick` et `rpicam-apps` (ou `libcamera-apps`).
2. Active le bus SPI0 (`/dev/spidev0.0`).
3. Compile **`ssdv_encode`** (convertisseur JPG → `.bin`) et **`lora_send`** (émetteur C++ LoRa via `spidev0.0` et `/dev/gpiochip0`).

### 4.3 Exécution (`send.sh`)
Le script `send.sh` enchaîne automatiquement :
1. Prise de vue avec la caméra CSI (`rpicam-still` / `libcamera-still`).
2. Redimensionnement en **320×256** (`convert -resize 320x256!`).
3. Conversion JPEG → SSDV `.bin` via `./ssdv_encode`.
4. Transmission LoRa sur **434,650 MHz** via `./lora_send`.

```bash
./send.sh [INDICATIF] [IMAGE_ID] [QUALITE] [SF]
# Exemple :
./send.sh BALLON 1 4 8
```

```bash
Usage: ./ssdv_encode <input.jpg> <output.bin> [callsign] [image_id] [quality]
  callsign : indicatif max 6 car. (defaut: BALLON)
  image_id : 0..255 (defaut: 0)
  quality  : 0..7 (defaut: 4)

Usage: ./lora_send <fichier_ssdv.bin> [sf=8]
```

### Où se trouve le délai entre chaque paquet émis ?

Raspberry Pi (rpi_send) : `lora_send.cpp — std::this_thread::sleep_for(std::chrono::milliseconds(20));` (20 ms actuellement, 80 ms comme ttgo_web).
TTGO série (ttgo_send) : `main.cpp — delay(20); (20 ms).`
TTGO Web (ttgo_web) : `main.cpp — #define TX_PACKET_INTERVAL_MS 80` (80 ms, non-bloquant).


