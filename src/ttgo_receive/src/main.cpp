/**
 * ttgo_receive - Récepteur SSDV LoRa pour TTGO LoRa32 (SX1278 433 MHz)
 *
 * Paramètres LoRa (Profil "Standard Ballon") :
 *   - Fréquence       : 434.650 MHz
 *   - Bande passante  : 125.0 kHz
 *   - Spreading Factor: SF8 (doit correspondre à l'émetteur)
 *   - Coding Rate     : 4/5 (CR = 5 dans RadioLib)
 *   - Sync Word       : 0x12
 *
 * Fonctionnement :
 *   1. Écoute en continu sur LoRa.
 *   2. Stocke chaque paquet SSDV (256 octets) en RAM (indexé par packet_id).
 *   3. Dès que l'image est complète (EOI reçu et tous les paquets présents, ou
 *      timeout après EOI en cas de paquet manquant), reconstruit le JPEG en RAM,
 *      l'enregistre en SPIFFS (/test.jpg), puis l'envoie sur le port série
 *      avec un encadrement binaire pour le script Python pc_receive.py.
 */

#include <Arduino.h>
#include <SPI.h>
#include <SPIFFS.h>
#include <RadioLib.h>
#include "ssdv.h"

// ==================== Configuration LoRa ====================
#define LORA_FREQ_MHZ   434.650f
#define LORA_BW_KHZ     125.0f
#define LORA_SF         8
#define LORA_CR         5
#define LORA_SYNC_WORD  0x12
#define LORA_POWER_DBM  17
#define LORA_PREAMBLE   8

// ==================== Configuration SSDV / RAM ====================
#define MAX_SSDV_PACKETS    200         // 200 * 256 = 50 Ko en RAM
#define JPG_OUT_BUF_SIZE    (64 * 1024) // 64 Ko max pour le JPEG reconstitué
#define JPG_PATH            "/test.jpg"
#define EOI_GRACE_MS        3000        // Attente max après EOI si paquet manquant
#define IMAGE_TIMEOUT_MS    12000       // Timeout global si EOI perdu

// ==================== Broches TTGO LoRa32 ====================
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
static volatile bool rxFlag = false;
static bool radioReady = false;

// Stockage RAM des paquets SSDV reçus
static uint8_t pktStorage[MAX_SSDV_PACKETS][SSDV_PKT_SIZE];
static bool pktPresent[MAX_SSDV_PACKETS];

static bool hasActiveImage = false;
static uint8_t activeImageId = 0;
static uint16_t highestPacketId = 0;
static uint16_t receivedCount = 0;
static bool eoiReceived = false;
static uint16_t eoiPacketId = 0;
static uint32_t lastPacketMs = 0;
static uint32_t eoiReceivedMs = 0;

void IRAM_ATTR onRxDone(void) {
    rxFlag = true;
}

static uint32_t calcCrc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return ~crc;
}

static void resetImageBuffer() {
    memset(pktPresent, 0, sizeof(pktPresent));
    hasActiveImage = false;
    activeImageId = 0;
    highestPacketId = 0;
    receivedCount = 0;
    eoiReceived = false;
    eoiPacketId = 0;
    lastPacketMs = 0;
    eoiReceivedMs = 0;
}

static bool allPacketsPresentUpTo(uint16_t maxId) {
    if (maxId >= MAX_SSDV_PACKETS) {
        return false;
    }
    for (uint16_t i = 0; i <= maxId; i++) {
        if (!pktPresent[i]) {
            return false;
        }
    }
    return true;
}

static void sendJpegOverSerial(const uint8_t *data, size_t len) {
    uint32_t crc = calcCrc32(data, len);
    Serial.printf("SSDV_JPG_START:%u:%08X\n", (unsigned)len, (unsigned)crc);
    Serial.write(data, len);
    Serial.print("\nSSDV_JPG_END\n");
    Serial.flush();
}

static void sendSpiffsFileOverSerial() {
    if (!SPIFFS.exists(JPG_PATH)) {
        Serial.printf("[ERR] %s absent de SPIFFS\n", JPG_PATH);
        return;
    }
    File f = SPIFFS.open(JPG_PATH, FILE_READ);
    if (!f) {
        Serial.println(F("[ERR] Impossible d'ouvrir /test.jpg"));
        return;
    }
    size_t len = f.size();
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        Serial.println(F("[ERR] Memoire insuffisante"));
        f.close();
        return;
    }
    f.read(buf, len);
    f.close();
    sendJpegOverSerial(buf, len);
    free(buf);
}

static void finalizeAndDecodeImage() {
    if (!hasActiveImage || receivedCount == 0) {
        resetImageBuffer();
        return;
    }

    Serial.printf("[SSDV] Reconstruction de l'image ID=%u (%u paquets recus, max_id=%u)...\n",
                  activeImageId, receivedCount, highestPacketId);

    uint8_t *jpgOut = (uint8_t *)malloc(JPG_OUT_BUF_SIZE);
    if (!jpgOut) {
        Serial.println(F("[ERR] Echec allocation RAM pour sortie JPEG !"));
        resetImageBuffer();
        return;
    }

    ssdv_t ssdv;
    ssdv_dec_init(&ssdv);
    ssdv_dec_set_buffer(&ssdv, jpgOut, JPG_OUT_BUF_SIZE);

    uint16_t limit = (highestPacketId < MAX_SSDV_PACKETS) ? highestPacketId : (MAX_SSDV_PACKETS - 1);
    for (uint16_t i = 0; i <= limit; i++) {
        if (pktPresent[i]) {
            int st = ssdv_dec_feed(&ssdv, pktStorage[i]);
            if (st != SSDV_OK && st != SSDV_EOI) {
                Serial.printf("[WARN] ssdv_dec_feed pkt %u -> %d\n", i, st);
            }
        }
    }

    uint8_t *jpegPtr = nullptr;
    size_t jpegLen = 0;
    if (ssdv_dec_get_jpeg(&ssdv, &jpegPtr, &jpegLen) == SSDV_OK && jpegPtr != nullptr && jpegLen > 0) {
        Serial.printf("[SSDV] JPEG reconstitue : %u octets\n", (unsigned)jpegLen);

        File f = SPIFFS.open(JPG_PATH, FILE_WRITE);
        if (f) {
            size_t written = f.write(jpegPtr, jpegLen);
            f.close();
            Serial.printf("[SPIFFS] Enregistre %s (%u octets)\n", JPG_PATH, (unsigned)written);
        } else {
            Serial.println(F("[ERR] Impossible d'ecrire /test.jpg en SPIFFS"));
        }

        Serial.println(F("[SERIAL] Envoi de l'image JPEG vers le PC..."));
        sendJpegOverSerial(jpegPtr, jpegLen);
    } else {
        Serial.println(F("[ERR] Echec reconstruction JPEG SSDV"));
    }

    free(jpgOut);
    resetImageBuffer();
}

static bool initRadio() {
    SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
    Serial.print(F("[LoRa] Initialisation SX1278 (RX)... "));
    int state = radio.begin(LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR,
                            LORA_SYNC_WORD, LORA_POWER_DBM, LORA_PREAMBLE, 0);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("ECHEC (code %d)\n", state);
        return false;
    }
    radio.setCRC(true);
    radio.setDio0Action(onRxDone, RISING);
    state = radio.startReceive();
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("ECHEC startReceive (code %d)\n", state);
        return false;
    }
    Serial.println(F("OK - En ecoute sur 434.650 MHz (SF8, BW125, CR4/5)"));
    return true;
}

static void handleReceivedPacket() {
    uint8_t rxBuf[SSDV_PKT_SIZE - 1];
    size_t len = radio.getPacketLength();
    int state = radio.readData(rxBuf, sizeof(rxBuf));

    // Relancer l'écoute immédiatement
    radio.startReceive();

    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RX] Erreur lecture LoRa (code %d)\n", state);
        return;
    }
    if (len != SSDV_PKT_SIZE - 1) {
        Serial.printf("[RX] Paquet ignore (taille %u != 255)\n", (unsigned)len);
        return;
    }

    // Reconstitution du paquet SSDV 256 octets avec l'octet de synchro 0x55
    uint8_t pkt[SSDV_PKT_SIZE];
    pkt[0] = 0x55;
    memcpy(&pkt[1], rxBuf, SSDV_PKT_SIZE - 1);

    int rsErrors = 0;
    if (ssdv_dec_is_packet(pkt, &rsErrors) != 0) {
        Serial.println(F("[RX] Paquet SSDV invalide (CRC/entete)"));
        return;
    }

    ssdv_packet_info_t info;
    ssdv_dec_header(&info, pkt);

    // Si une nouvelle image commence alors que la précédente était en cours
    if (hasActiveImage && info.image_id != activeImageId) {
        Serial.printf("[RX] Nouvelle image ID=%u detectee, finalisation de ID=%u\n",
                      info.image_id, activeImageId);
        finalizeAndDecodeImage();
    }

    if (!hasActiveImage) {
        hasActiveImage = true;
        activeImageId = info.image_id;
        Serial.printf("[RX] Debut reception image ID=%u (%ux%u, call=%s)\n",
                      info.image_id, info.width, info.height, info.callsign_s);
    }

    if (info.packet_id < MAX_SSDV_PACKETS) {
        if (!pktPresent[info.packet_id]) {
            memcpy(pktStorage[info.packet_id], pkt, SSDV_PKT_SIZE);
            pktPresent[info.packet_id] = true;
            receivedCount++;
        }
        if (info.packet_id > highestPacketId) {
            highestPacketId = info.packet_id;
        }
    } else {
        Serial.printf("[WARN] packet_id=%u >= MAX_SSDV_PACKETS\n", info.packet_id);
    }

    lastPacketMs = millis();
    if (info.eoi) {
        eoiReceived = true;
        eoiPacketId = info.packet_id;
        eoiReceivedMs = lastPacketMs;
    }

    Serial.printf("[RX] Img=%u Pkt=%u %s| %ux%u | RSSI=%.1f dBm | SNR=%.1f dB\n",
                  info.image_id, info.packet_id, info.eoi ? "(EOI) " : "",
                  info.width, info.height, radio.getRSSI(), radio.getSNR());

    // Si EOI reçu et tous les paquets 0..eoiPacketId sont présents -> décodage immédiat
    if (eoiReceived && allPacketsPresentUpTo(eoiPacketId)) {
        finalizeAndDecodeImage();
    }
}

void setup() {
    Serial.begin(115200);
    delay(1500);

    Serial.println();
    Serial.println(F("========================================"));
    Serial.println(F("   TTGO SSDV LoRa - RECEPTEUR (RX)"));
    Serial.println(F("========================================"));

    if (!SPIFFS.begin(true)) {
        Serial.println(F("[ERR] Echec montage SPIFFS !"));
    } else {
        Serial.println(F("[SPIFFS] Monte avec succes."));
    }

    resetImageBuffer();
    radioReady = initRadio();
}

void loop() {
    if (rxFlag) {
        rxFlag = false;
        handleReceivedPacket();
    }

    if (hasActiveImage) {
        uint32_t now = millis();
        if (eoiReceived && (now - eoiReceivedMs >= EOI_GRACE_MS)) {
            Serial.println(F("[RX] Timeout post-EOI, reconstruction avec les paquets recus..."));
            finalizeAndDecodeImage();
        } else if (!eoiReceived && (now - lastPacketMs >= IMAGE_TIMEOUT_MS)) {
            Serial.println(F("[RX] Timeout sans EOI, reconstruction partielle..."));
            finalizeAndDecodeImage();
        }
    }

    if (Serial.available() > 0) {
        char cmd = (char)Serial.read();
        if (cmd == 'r' || cmd == 'R') {
            sendSpiffsFileOverSerial();
        } else if (cmd == 'c' || cmd == 'C') {
            finalizeAndDecodeImage();
        }
    }
}
