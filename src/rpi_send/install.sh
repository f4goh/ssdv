#!/usr/bin/env bash
#
# install.sh - Installation des dépendances et compilation pour Raspberry Pi Zero
#

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "=== [1/4] Mise a jour APT et installation des dependances ==="
sudo apt-get update
sudo apt-get install -y \
    build-essential \
    g++ \
    make \
    imagemagick \
    rpicam-apps || sudo apt-get install -y build-essential g++ make imagemagick libcamera-apps

echo "=== [2/4] Activation du bus SPI0 (/dev/spidev0.0) ==="
if command -v raspi-config >/dev/null 2>&1; then
    sudo raspi-config nonint do_spi 0
    echo "SPI0 active."
else
    echo "[INFO] raspi-config absent : verifiez que dtparam=spi=on est dans /boot/firmware/config.txt"
fi

echo "=== [3/4] Permissions SPI / GPIO pour l'utilisateur courant ==="
sudo usermod -aG spi,gpio "${USER}" || true

echo "=== [4/4] Compilation de ssdv_encode et lora_send ==="
cd "${SCRIPT_DIR}"
make clean
make
chmod +x "${SCRIPT_DIR}/send.sh"

echo "=== Installation terminee ==="
echo "Note : si SPI ou les groupes viennent d'etre modifies, redemarrez le Raspberry Pi (sudo reboot)."
