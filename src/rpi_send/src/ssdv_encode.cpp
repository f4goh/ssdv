/**
 * ssdv_encode - Convertisseur JPEG -> SSDV (.bin) pour Raspberry Pi / Linux
 *
 * Usage :
 *   ./ssdv_encode <input.jpg> <output.bin> [callsign] [image_id] [quality]
 */

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include "ssdv.h"

static void print_usage(const char *prog) {
    std::fprintf(stderr,
        "Usage: %s <input.jpg> <output.bin> [callsign] [image_id] [quality]\n"
        "  callsign : indicatif max 6 car. (defaut: BALLON)\n"
        "  image_id : 0..255 (defaut: 0)\n"
        "  quality  : 0..7 (defaut: 4)\n",
        prog);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 1;
    }

    const char *in_path = argv[1];
    const char *out_path = argv[2];
    char callsign[8] = "BALLON";
    if (argc >= 4) {
        std::strncpy(callsign, argv[3], 6);
        callsign[6] = '\0';
    }
    uint8_t image_id = (argc >= 5) ? static_cast<uint8_t>(std::atoi(argv[4])) : 0;
    int8_t quality = (argc >= 6) ? static_cast<int8_t>(std::atoi(argv[5])) : 4;

    FILE *fin = std::fopen(in_path, "rb");
    if (!fin) {
        std::perror("Erreur ouverture fichier JPEG");
        return 1;
    }

    FILE *fout = std::fopen(out_path, "wb");
    if (!fout) {
        std::perror("Erreur creation fichier SSDV .bin");
        std::fclose(fin);
        return 1;
    }

    ssdv_t ssdv;
    uint8_t pkt[SSDV_PKT_SIZE];
    uint8_t feed[128];

    // SSDV_TYPE_NOFEC : 256 octets/paquet (237 octets utiles), adapte a LoRa
    ssdv_enc_init(&ssdv, SSDV_TYPE_NOFEC, callsign, image_id, quality);
    ssdv_enc_set_buffer(&ssdv, pkt);

    uint32_t packets = 0;
    int status = 0;
    while (true) {
        while ((status = ssdv_enc_get_packet(&ssdv)) == SSDV_FEED_ME) {
            size_t n = std::fread(feed, 1, sizeof(feed), fin);
            if (n == 0) {
                break;
            }
            ssdv_enc_feed(&ssdv, feed, n);
        }

        if (status == SSDV_EOI) {
            break;
        }
        if (status != SSDV_OK) {
            std::fprintf(stderr, "[ERR] Erreur encodage SSDV (code %d)\n", status);
            std::fclose(fin);
            std::fclose(fout);
            return 1;
        }

        if (std::fwrite(pkt, 1, SSDV_PKT_SIZE, fout) != SSDV_PKT_SIZE) {
            std::perror("Erreur ecriture paquet SSDV");
            std::fclose(fin);
            std::fclose(fout);
            return 1;
        }
        packets++;
    }

    std::fclose(fin);
    std::fclose(fout);

    std::printf("[SSDV] Encodage OK : %u paquets (%u octets) -> %s\n",
                packets, packets * SSDV_PKT_SIZE, out_path);
    return 0;
}
