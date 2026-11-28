#!/usr/bin/env bash
#
# send.sh - Capture une photo avec la caméra Raspberry Pi, la redimensionne en
#           320x256, l'encode en SSDV (.bin) et la transmet via LoRa RA-02.
#
# Usage :
#   ./send.sh [callsign] [image_id] [quality] [sf]
#

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CALLSIGN="${1:-BALLON}"
IMAGE_ID="${2:-0}"
QUALITY="${3:-4}"
SF="${4:-8}"

RAW_JPG="${SCRIPT_DIR}/capture_raw.jpg"
RESIZED_JPG="${SCRIPT_DIR}/capture_320x256.jpg"
SSDV_BIN="${SCRIPT_DIR}/capture.bin"

echo "=== [1/4] Capture photo depuis la camera CSI ==="
if command -v rpicam-still >/dev/null 2>&1; then
    rpicam-still -n -t 500 -o "${RAW_JPG}"
elif command -v libcamera-still >/dev/null 2>&1; then
    libcamera-still -n -t 500 -o "${RAW_JPG}"
elif command -v raspistill >/dev/null 2>&1; then
    raspistill -n -t 500 -o "${RAW_JPG}"
else
    echo "[ERR] Aucun outil camera trouve (rpicam-still / libcamera-still / raspistill)." >&2
    exit 1
fi

echo "=== [2/4] Redimensionnement en 320x256 ==="
if command -v convert >/dev/null 2>&1; then
    convert "${RAW_JPG}" -resize 320x256! -quality 80 "${RESIZED_JPG}"
elif command -v ffmpeg >/dev/null 2>&1; then
    ffmpeg -y -loglevel error -i "${RAW_JPG}" -vf "scale=320:256" "${RESIZED_JPG}"
else
    echo "[ERR] ImageMagick (convert) ou ffmpeg requis pour redimensionner." >&2
    exit 1
fi

echo "=== [3/4] Encodage JPEG -> SSDV (.bin) ==="
"${SCRIPT_DIR}/ssdv_encode" "${RESIZED_JPG}" "${SSDV_BIN}" "${CALLSIGN}" "${IMAGE_ID}" "${QUALITY}"

echo "=== [4/4] Emission LoRa 434.650 MHz (SF${SF}, BW125, CR4/5) ==="
"${SCRIPT_DIR}/lora_send" "${SSDV_BIN}" "${SF}"

echo "=== Termine ==="
