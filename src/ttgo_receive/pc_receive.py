#!/usr/bin/env python3
"""
pc_receive.py - Réception d'images JPEG SSDV depuis le TTGO récepteur via port série.

Protocole attendu sur le port série (115200 bauds) :
    SSDV_JPG_START:<taille>:<crc32_hex>\n
    <taille octets JPEG bruts>
    \nSSDV_JPG_END\n

Usage :
    python3 pc_receive.py --port /dev/ttyUSB0 --baud 115200 --out test.jpg
"""

import argparse
import sys
import time
import zlib
import serial


def read_exact(ser: serial.Serial, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = ser.read(n - len(buf))
        if not chunk:
            continue
        buf.extend(chunk)
    return bytes(buf)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Récepteur série PC pour images SSDV reconstituées par TTGO"
    )
    parser.add_argument(
        "-p", "--port", default="/dev/ttyUSB0", help="Port série (ex: /dev/ttyUSB0 ou COM3)"
    )
    parser.add_argument("-b", "--baud", type=int, default=115200, help="Débit série (115200)")
    parser.add_argument("-o", "--out", default="test.jpg", help="Fichier JPEG de sortie")
    args = parser.parse_args()

    print(f"[PC] Ouverture de {args.port} à {args.baud} bauds...")
    try:
        ser = serial.Serial(args.port, args.baud, timeout=1.0)
    except serial.SerialException as e:
        print(f"[ERR] Impossible d'ouvrir {args.port} : {e}", file=sys.stderr)
        return 1

    print("[PC] En attente de données depuis le TTGO (Ctrl+C pour quitter)...")
    try:
        while True:
            raw_line = ser.readline()
            if not raw_line:
                continue

            if raw_line.startswith(b"SSDV_JPG_START:"):
                header = raw_line.decode("ascii", errors="replace").strip()
                parts = header.split(":")
                if len(parts) != 3:
                    print(f"[WARN] En-tête malformé : {header}")
                    continue

                expected_size = int(parts[1])
                expected_crc = int(parts[2], 16)
                print(f"[PC] Réception image JPEG ({expected_size} octets, CRC=0x{expected_crc:08X})...")

                jpg_data = read_exact(ser, expected_size)
                # Lire le marqueur de fin
                end_marker = b""
                for _ in range(3):
                    line = ser.readline().strip()
                    if line == b"SSDV_JPG_END":
                        end_marker = line
                        break

                actual_crc = zlib.crc32(jpg_data) & 0xFFFFFFFF
                if actual_crc != expected_crc:
                    print(
                        f"[ERR] CRC32 invalide ! Attendu=0x{expected_crc:08X}, Reçu=0x{actual_crc:08X}"
                    )
                    continue

                if end_marker != b"SSDV_JPG_END":
                    print("[WARN] Marqueur SSDV_JPG_END non reçu, mais CRC32 valide.")

                with open(args.out, "wb") as f:
                    f.write(jpg_data)
                ts_name = f"ssdv_{int(time.time())}.jpg"
                with open(ts_name, "wb") as f:
                    f.write(jpg_data)

                print(f"[OK] Image enregistrée dans '{args.out}' (copie '{ts_name}', {len(jpg_data)} octets)")
            else:
                text = raw_line.decode("utf-8", errors="replace").rstrip()
                if text:
                    print(f"[TTGO] {text}")

    except KeyboardInterrupt:
        print("\n[PC] Arrêt demandé par l'utilisateur.")
    finally:
        ser.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
