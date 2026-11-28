# Configuration de l'horloge RTC DS3231 sur Raspberry Pi Zero (Trixie Lite 64 bits)

Sans connexion Wi-Fi ni NTP sur le terrain, le Raspberry Pi perd l'heure à chaque coupure d'alimentation.
L'ajout d'un module **RTC DS3231** (avec pile CR2032/LIR2032) sur le bus I2C permet de conserver l'heure exacte même hors ligne.

---

## 1. Câblage du DS3231 sur Raspberry Pi Zero

| Broche DS3231 | Broche Raspberry Pi (40 pins) | GPIO (BCM) |
| :--- | :---: | :---: |
| **VCC** | Pin 1 (3,3 V) | — |
| **GND** | Pin 6 ou Pin 9 | — |
| **SDA** | Pin 3 | **GPIO 2** (`SDA1`) |
| **SCL** | Pin 5 | **GPIO 3** (`SCL1`) |

> **Important :** Alimentez toujours le module DS3231 en **3,3 V** (jamais en 5 V) pour ne pas endommager les GPIO du Raspberry Pi.

---

## 2. Activer l'I2C et déclarer le DS3231 dans le noyau Linux

1. Activez l'interface I2C :
   ```bash
   sudo raspi-config nonint do_i2c 0
   ```
2. Installez `i2c-tools` pour vérifier la détection :
   ```bash
   sudo apt-get update && sudo apt-get install -y --no-install-recommends i2c-tools
   ```
3. Éditez `/boot/firmware/config.txt` :
   ```bash
   sudo nano /boot/firmware/config.txt
   ```
   Ajoutez à la fin du fichier :
   ```ini
   dtparam=i2c_arm=on
   dtoverlay=i2c-rtc,ds3231
   ```
4. Désactivez `fake-hwclock` (qui sauvegarde une fausse heure sur la carte SD et entre en conflit avec la vraie RTC) :
   ```bash
   sudo systemctl disable --now fake-hwclock
   sudo apt-get purge -y fake-hwclock
   ```
5. Redémarrez le Raspberry Pi :
   ```bash
   sudo reboot
   ```

---

## 3. Vérification et mise à l'heure de la RTC

### Vérifier que le noyau a pris le DS3231 en charge
```bash
sudo i2cdetect -y 1
```
Vous devez voir **`UU`** à l'adresse **`0x68`** (signifiant que le pilote noyau `rtc-ds3231` utilise le composant).

### Lire l'heure actuelle de la RTC
```bash
sudo hwclock -r
```

### Écrire l'heure système (synchronisée en Wi-Fi par NTP) dans la RTC
Faites cette opération une fois à la maison / au labo lorsque le RPi est connecté à Internet :
```bash
# Vérifier que l'heure système est juste :
date
# Écrire l'heure système dans la pile du DS3231 :
sudo hwclock -w
# Vérifier :
sudo hwclock -r
```

### Fonctionnement automatique hors Wi-Fi au démarrage
Sous Raspberry Pi OS Trixie, dès que `dtoverlay=i2c-rtc,ds3231` est présent et `fake-hwclock` supprimé, la règle `udev` (`/lib/udev/rules.d/85-hwclock.rules`) / `systemd` lit automatiquement le DS3231 (`hwclock -s`) au démarrage **avant même la fin du boot**, sans aucune connexion réseau.

En cas de doute dans un script, vous pouvez forcer la resynchronisation :
```bash
sudo hwclock -s
```
