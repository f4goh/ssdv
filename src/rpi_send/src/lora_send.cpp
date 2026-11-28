/**
 * lora_send - Émetteur SSDV LoRa RA-02 (SX1278) sur Raspberry Pi Zero
 *
 * Lit un fichier binaire SSDV (.bin, paquets de 256 octets) et transmet chaque
 * paquet sur 434.650 MHz (BW 125 kHz, SF8, CR 4/5) en retirant l'octet de
 * synchro 0x55 (255 octets utiles LoRa).
 *
 * Usage :
 *   ./lora_send <fichier.bin> [sf]
 */

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include "sx1278_rpi.hpp"

static constexpr size_t SSDV_PKT_SIZE = 256;

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s <fichier_ssdv.bin> [sf=8]\n", argv[0]);
        return 1;
    }

    const char *binPath = argv[1];
    uint8_t sf = (argc >= 3) ? static_cast<uint8_t>(std::atoi(argv[2])) : 8;

    FILE *f = std::fopen(binPath, "rb");
    if (!f) {
        std::perror("[ERR] Ouverture fichier .bin");
        return 1;
    }

    std::fseek(f, 0, SEEK_END);
    long fileSize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);

    if (fileSize <= 0 || (fileSize % SSDV_PKT_SIZE) != 0) {
        std::fprintf(stderr, "[ERR] Taille invalide (%ld octets, doit etre un multiple de 256)\n", fileSize);
        std::fclose(f);
        return 1;
    }

    uint32_t totalPackets = static_cast<uint32_t>(fileSize / SSDV_PKT_SIZE);
    std::vector<uint8_t> buffer(static_cast<size_t>(fileSize));
    if (std::fread(buffer.data(), 1, buffer.size(), f) != buffer.size()) {
        std::perror("[ERR] Lecture fichier .bin");
        std::fclose(f);
        return 1;
    }
    std::fclose(f);

    // Brochage RPi Zero : SPI0 (SCK=11, MOSI=10, MISO=9, CS=8), RST=GPIO 0, DIO0=GPIO 22
    SX1278Rpi radio("/dev/spidev0.0", "/dev/gpiochip0", 0, 22);
    if (!radio.begin(434.650, sf, 5, 0x12, 17)) {
        std::fprintf(stderr, "[ERR] Echec initialisation SX1278 RA-02\n");
        return 1;
    }

    std::printf("[TX] Envoi de %u paquets SSDV (434.650 MHz, BW125, SF%u, CR4/5)...\n",
                totalPackets, sf);
    auto t0 = std::chrono::steady_clock::now();

    for (uint32_t i = 0; i < totalPackets; i++) {
        const uint8_t *pkt = &buffer[i * SSDV_PKT_SIZE];
        // On retire l'octet 0x55 (pkt[0]) pour respecter la limite FIFO 255 octets du SX1278
        if (!radio.transmitPacket(&pkt[1], SSDV_PKT_SIZE - 1)) {
            std::fprintf(stderr, "[ERR] Echec TX paquet %u/%u\n", i + 1, totalPackets);
            return 1;
        }
        std::printf("[TX] Paquet %u/%u envoye\n", i + 1, totalPackets);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    auto t1 = std::chrono::steady_clock::now();
    double secs = std::chrono::duration<double>(t1 - t0).count();
    std::printf("[TX] Transmission terminee en %.2f s\n", secs);
    return 0;
}
