# Configuration Wi-Fi et démarrage autonome sur le terrain (Raspberry Pi OS Trixie Lite 64 bits)

## Pourquoi le script bloque ou refuse de démarrer le jour du lancement ?

Pendant le développement, le Raspberry Pi Zero se connecte au Wi-Fi du laboratoire pour l'accès SSH.
Le jour du lancement (loin de tout point d'accès connu), deux problèmes classiques surviennent sous **Raspberry Pi OS Trixie / Bookworm** (qui utilise **NetworkManager**) :

1. **Attente réseau au démarrage (`NetworkManager-wait-online.service`)** : si un service `systemd` dépend de `network-online.target`, il attend jusqu'à 30–90 secondes (voire échoue) lorsque le Wi-Fi ne se connecte pas.
2. **Timeouts réseau ou dépendance réseau dans le script** : certains scripts ou services attendent une adresse IP ou une résolution DNS avant de lancer la prise de vue.

---

## 1. Désactiver l'attente du réseau au boot

Sur le Raspberry Pi (connecté une dernière fois en SSH avant le vol) :

```bash
sudo systemctl disable NetworkManager-wait-online.service
sudo systemctl mask NetworkManager-wait-online.service
```

Vérifiez qu'aucun service ne reste bloqué :
```bash
systemd-analyze blame | head -n 20
```

---

## 2. Lancer `send.sh` automatiquement au démarrage via `systemd` (sans attendre le Wi-Fi)

Créez un service dédié `/etc/systemd/system/ssdv-ballon.service` qui démarre dès que les systèmes de fichiers locaux et la caméra sont prêts (`After=local-fs.target`), **indépendamment du Wi-Fi** :

```ini
[Unit]
Description=Emission SSDV LoRa Ballon Sonde
After=local-fs.target

[Service]
Type=simple
User=pi
WorkingDirectory=/home/pi/rpi_send
ExecStart=/bin/bash -c 'while true; do /home/pi/rpi_send/send.sh BALLON 0 4 8; sleep 10; done'
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
```

*(Adaptez `User=pi` et `/home/pi/rpi_send` selon votre nom d'utilisateur.)*

Activez le service :
```bash
sudo systemctl daemon-reload
sudo systemctl enable ssdv-ballon.service
```

Pour tester immédiatement sans redémarrer :
```bash
sudo systemctl start ssdv-ballon.service
journalctl -u ssdv-ballon.service -f
```

---

## 3. Optionnel : Garder un point d'accès Wi-Fi de secours sur le pas de tir

Si vous souhaitez pouvoir vous connecter en SSH avec votre smartphone sur le terrain (lorsque le Wi-Fi du labo est absent) **tout en laissant le script de vol tourner normalement** :

Créez un profil Hotspot secondaire avec une priorité plus basse que votre Wi-Fi principal :

```bash
sudo nmcli connection add type wifi ifname wlan0 con-name BallonAP autoconnect yes ssid "BALLON-RPI"
sudo nmcli connection modify BallonAP 802-11-wireless.mode ap 802-11-wireless.band bg ipv4.method shared
sudo nmcli connection modify BallonAP wifi-sec.key-mgmt wpa-psk wifi-sec.psk "ballon1234"
sudo nmcli connection modify BallonAP connection.autoconnect-priority -10
```

- **Au labo** : le RPi se connecte automatiquement à votre box/Wi-Fi (priorité `0 > -10`).
- **Sur le terrain** : après ~15 s sans trouver votre box, NetworkManager active le point d'accès `BALLON-RPI` (IP `10.42.0.1`), sans jamais bloquer le service `ssdv-ballon.service`.
- **En vol** : vous pouvez même couper le Wi-Fi au bout de quelques minutes dans votre script pour économiser la batterie (`sudo rfkill block wifi`).
