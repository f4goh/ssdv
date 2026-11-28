/**
 * ttgo_send - Émetteur SSDV LoRa pour TTGO LoRa32 (SX1278 433 MHz)
 *
 * Paramètres LoRa (Profil "Standard Ballon") :
 *   - Fréquence       : 434.650 MHz
 *   - Bande passante  : 125.0 kHz
 *   - Spreading Factor: SF8 (modifiable via LORA_SF : 8 ou 9)
 *   - Coding Rate     : 4/5 (CR = 5 dans RadioLib)
 *   - Sync Word       : 0x12
 *   - Puissance       : 17 dBm
 *
 * Commandes Console Série (115200 bauds) :
 *   - 'e' : Encode /test.jpg (SPIFFS) en paquets SSDV (/test.ssdv dans SPIFFS)
 *   - 's' : Envoie /test.ssdv par LoRa (255 octets/paquet, sans l'octet de synchro 0x55)
 *   - 'i' : Affiche les informations sur les fichiers en SPIFFS
 */

#include <Arduino.h>
#include <SPI.h>
#include <SPIFFS.h>
#include <RadioLib.h>
#include "ssdv.h"

// ==================== Configuration LoRa ====================
#define LORA_FREQ_MHZ   434.650f
#define LORA_BW_KHZ     125.0f
#define LORA_SF         8       // Standard Ballon : SF8 (ou SF9)
#define LORA_CR         5       // Coding Rate 4/5
#define LORA_SYNC_WORD  0x12
#define LORA_POWER_DBM  17
#define LORA_PREAMBLE   8

// ==================== Configuration SSDV ====================
#define SSDV_CALLSIGN   "BALLON"
#define SSDV_QUALITY    4       // Qualité SSDV (0..7, 4 = bon compromis)
#define JPG_PATH        "/test.jpg"
#define SSDV_PATH       "/test.ssdv"
#define FEED_BUF_SIZE   128

// ==================== Broches TTGO LoRa32 ====================
// Utilise les macros définies par la variante de carte (pins_arduino.h)
#ifndef LORA_SCK
#define LORA_SCK  5
#endif
#ifndef LORA_MISO
#define LORA_MISO 19
#endif
#ifndef LORA_MOSI
#define LORA_MOSI 27
#endif
#ifndef LORA_CS
#define LORA_CS   18
#endif
#ifndef LORA_RST
#define LORA_RST  14
#endif
#ifndef LORA_IRQ
#define LORA_IRQ  26
#endif

SX1278 radio = new Module(LORA_CS, LORA_IRQ, LORA_RST, RADIOLIB_NC);
static uint8_t currentImageId = 0;
static bool radioReady = false;

static void printMenu() {
    Serial.println();
    Serial.println(F("========================================"));
    Serial.println(F("   TTGO SSDV LoRa - EMETTEUR (TX)"));
    Serial.println(F("========================================"));
    Serial.printf("Freq: %.3f MHz | BW: %.1f kHz | SF%d | CR 4/%d\n",
                  LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR);
    Serial.println(F("Commandes :"));
    Serial.println(F("  [e] Encoder /test.jpg -> /test.ssdv (SPIFFS)"));
    Serial.println(F("  [s] Envoyer /test.ssdv par LoRa"));
    Serial.println(F("  [i] Info fichiers SPIFFS"));
    Serial.println(F("========================================"));
}

static bool initRadio() {
    SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
    Serial.print(F("[LoRa] Initialisation SX1278... "));
    int state = radio.begin(LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR,
                            LORA_SYNC_WORD, LORA_POWER_DBM, LORA_PREAMBLE, 0);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("ECHEC (code %d)\n", state);
        return false;
    }
    radio.setCRC(true);
    Serial.println(F("OK"));
    return true;
}

static void showSpiffsInfo() {
    Serial.printf("[SPIFFS] Total: %u octets, Utilise: %u octets\n",
                  (unsigned)SPIFFS.totalBytes(), (unsigned)SPIFFS.usedBytes());
    if (SPIFFS.exists(JPG_PATH)) {
        File f = SPIFFS.open(JPG_PATH, FILE_READ);
        Serial.printf("  - %s : %u octets\n", JPG_PATH, (unsigned)f.size());
        f.close();
    } else {
        Serial.printf("  - %s : ABSENT\n", JPG_PATH);
    }
    if (SPIFFS.exists(SSDV_PATH)) {
        File f = SPIFFS.open(SSDV_PATH, FILE_READ);
        Serial.printf("  - %s : %u octets (%u paquets)\n",
                      SSDV_PATH, (unsigned)f.size(), (unsigned)(f.size() / SSDV_PKT_SIZE));
        f.close();
    } else {
        Serial.printf("  - %s : ABSENT\n", SSDV_PATH);
    }
}

static void encodeImage() {
    if (!SPIFFS.exists(JPG_PATH)) {
        Serial.printf("[ERR] %s introuvable dans SPIFFS !\n", JPG_PATH);
        return;
    }

    File jpgFile = SPIFFS.open(JPG_PATH, FILE_READ);
    if (!jpgFile) {
        Serial.println(F("[ERR] Impossible d'ouvrir /test.jpg en lecture"));
        return;
    }

    File ssdvFile = SPIFFS.open(SSDV_PATH, FILE_WRITE);
    if (!ssdvFile) {
        Serial.println(F("[ERR] Impossible d'ouvrir /test.ssdv en ecriture"));
        jpgFile.close();
        return;
    }

    uint32_t t0 = millis();
    size_t jpgSize = jpgFile.size();
    Serial.printf("[SSDV] Encodage de %s (%u octets), ImageID=%u...\n",
                  JPG_PATH, (unsigned)jpgSize, currentImageId);

    ssdv_t ssdv;
    uint8_t pktBuf[SSDV_PKT_SIZE];
    uint8_t feedBuf[FEED_BUF_SIZE];

    // SSDV_TYPE_NOFEC : 256 octets/paquet (237 octets utiles), standard sur LoRa
    // car LoRa possède déjà sa propre correction d'erreurs (FEC + CRC).
    ssdv_enc_init(&ssdv, SSDV_TYPE_NOFEC, (char *)SSDV_CALLSIGN, currentImageId, SSDV_QUALITY);
    ssdv_enc_set_buffer(&ssdv, pktBuf);

    uint32_t packetCount = 0;
    int status;
    while (true) {
        while ((status = ssdv_enc_get_packet(&ssdv)) == SSDV_FEED_ME) {
            size_t n = jpgFile.read(feedBuf, FEED_BUF_SIZE);
            if (n == 0) {
                break;
            }
            ssdv_enc_feed(&ssdv, feedBuf, n);
        }

        if (status == SSDV_EOI) {
            break;
        }
        if (status != SSDV_OK) {
            Serial.printf("[ERR] Erreur encodage SSDV (code %d)\n", status);
            break;
        }

        ssdvFile.write(pktBuf, SSDV_PKT_SIZE);
        packetCount++;
    }

    jpgFile.close();
    ssdvFile.close();

    if (status == SSDV_EOI) {
        currentImageId++;
        uint32_t dt = millis() - t0;
        Serial.printf("[SSDV] Encodage termine : %u paquets (%u octets) en %u ms -> %s\n",
                      (unsigned)packetCount, (unsigned)(packetCount * SSDV_PKT_SIZE),
                      (unsigned)dt, SSDV_PATH);
    }
}

static void sendImage() {
    if (!radioReady) {
        Serial.println(F("[ERR] Radio LoRa non initialisee !"));
        return;
    }
    if (!SPIFFS.exists(SSDV_PATH)) {
        Serial.printf("[ERR] %s introuvable ! Tapez 'e' pour encoder d'abord.\n", SSDV_PATH);
        return;
    }

    File ssdvFile = SPIFFS.open(SSDV_PATH, FILE_READ);
    if (!ssdvFile) {
        Serial.println(F("[ERR] Impossible d'ouvrir /test.ssdv"));
        return;
    }

    size_t totalBytes = ssdvFile.size();
    uint32_t totalPackets = totalBytes / SSDV_PKT_SIZE;
    if (totalPackets == 0) {
        Serial.println(F("[ERR] /test.ssdv vide ou invalide"));
        ssdvFile.close();
        return;
    }

    Serial.printf("[TX] Debut transmission LoRa : %u paquets (434.650 MHz, SF%d, BW125, CR4/5)\n",
                  (unsigned)totalPackets, LORA_SF);
    uint32_t t0 = millis();

    uint8_t pktBuf[SSDV_PKT_SIZE];
    uint32_t sent = 0;

    while (ssdvFile.available() >= SSDV_PKT_SIZE) {
        size_t n = ssdvFile.read(pktBuf, SSDV_PKT_SIZE);
        if (n != SSDV_PKT_SIZE) {
            break;
        }

        // Le FIFO SX1278 est limité à 255 octets en mode header explicite.
        // On retire donc l'octet de synchronisation 0x55 (pktBuf[0]) et on transmet
        // les 255 octets suivants (&pktBuf[1]). Le récepteur rajoutera 0x55 en tête.
        int state = radio.transmit(&pktBuf[1], SSDV_PKT_SIZE - 1);
        sent++;

        if (state == RADIOLIB_ERR_NONE) {
            Serial.printf("[TX] Paquet %u/%u envoye\n", (unsigned)sent, (unsigned)totalPackets);
        } else {
            Serial.printf("[ERR] Echec TX paquet %u (code %d)\n", (unsigned)sent, state);
        }

        // Courte pause inter-paquet pour laisser le récepteur traiter la trame
        delay(20);
    }

    ssdvFile.close();
    uint32_t dt = millis() - t0;
    Serial.printf("[TX] Transmission terminee : %u/%u paquets en %.2f s\n",
                  (unsigned)sent, (unsigned)totalPackets, dt / 1000.0f);
}

void setup() {
    Serial.begin(115200);
    delay(1500);

    if (!SPIFFS.begin(true)) {
        Serial.println(F("[ERR] Echec montage SPIFFS !"));
    } else {
        Serial.println(F("[SPIFFS] Monte avec succes."));
    }

    radioReady = initRadio();
    showSpiffsInfo();
    printMenu();
}

void loop() {
    if (Serial.available() > 0) {
        char cmd = (char)Serial.read();
        if (cmd == '\n' || cmd == '\r') {
            return;
        }
        switch (cmd) {
            case 'e':
            case 'E':
                encodeImage();
                break;
            case 's':
            case 'S':
                sendImage();
                break;
            case 'i':
            case 'I':
                showSpiffsInfo();
                break;
            default:
                printMenu();
                break;
        }
    }
}
