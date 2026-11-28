#!/usr/bin/env python3
"""
server_rx.py - Serveur HTTP léger recevant les images JPEG envoyées par ttgo_web
               en HTTP POST lorsque l'option "Transfert HTTP POST" est activée.

Aucune dépendance externe requise (bibliothèque standard Python uniquement).

Usage :
    python3 server_rx.py --port 8080 --dir ./received_images
"""

import argparse
import os
from datetime import datetime
from http.server import BaseHTTPRequestHandler, HTTPServer


class ImageUploadHandler(BaseHTTPRequestHandler):
    save_dir = "received_images"

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        if length <= 0:
            self.send_response(400)
            self.end_headers()
            self.wfile.write(b"Empty body")
            return

        data = self.rfile.read(length)
        callsign = self.headers.get("X-Callsign", "SSDV").strip() or "SSDV"
        img_id = self.headers.get("X-Image-Id", "0").strip()
        ts = datetime.now().strftime("%Y%m%d_%H%M%S")

        os.makedirs(self.save_dir, exist_ok=True)
        filename = f"{callsign}_id{img_id}_{ts}.jpg"
        filepath = os.path.join(self.save_dir, filename)
        latest_path = os.path.join(self.save_dir, "latest.jpg")

        with open(filepath, "wb") as f:
            f.write(data)
        with open(latest_path, "wb") as f:
            f.write(data)

        print(f"[HTTP] Image recue ({len(data)} octets) -> {filepath}")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.end_headers()
        self.wfile.write(b"OK")

    def log_message(self, format, *args):
        # Garde la console propre
        return


def main():
    parser = argparse.ArgumentParser(description="Serveur HTTP POST de reception SSDV")
    parser.add_argument("-p", "--port", type=int, default=8080, help="Port d'ecoute (8080)")
    parser.add_argument("-d", "--dir", default="received_images", help="Dossier de sauvegarde")
    args = parser.parse_args()

    ImageUploadHandler.save_dir = args.dir
    server = HTTPServer(("0.0.0.0", args.port), ImageUploadHandler)
    print(f"[HTTP] Serveur pret sur http://0.0.0.0:{args.port}/upload (dossier: {args.dir})")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[HTTP] Arret du serveur.")
        server.server_close()


if __name__ == "__main__":
    main()
