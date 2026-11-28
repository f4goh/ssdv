/**
 * ttgo_web - Émetteur / Récepteur SSDV LoRa avec interface Web embarquée (SPIFFS)
 *
 * Fonctionnalités :
 *   - 100% autonome hors-ligne (tous les fichiers HTML/CSS/JS sont en SPIFFS)
 *   - Afficheur OLED SSD1306 : mode Wi-Fi (AP/Client), SSID, adresse IP, état LoRa
 *   - Wi-Fi configurable : Point d'Accès (AP) ou Client (STA) avec fallback AP
 *   - Paramètres LoRa (Fréquence, BW, SF, CR, Puissance), Callsign, Locator, Taille
 *   - Émission (TX) : réception du JPEG redimensionné depuis le smartphone,
 *     encodage SSDV en SPIFFS et envoi LoRa non-bloquant avec intervalle inter-paquet
 *   - Réception (RX) : stockage des paquets en RAM (zéro latence SPIFFS pendant RX),
 *     décodage progressif temps réel (ligne par ligne), sauvegarde SPIFFS en fin d'image
 */

#include <Arduino.h>
#include <SPI.h>
#include <SPIFFS.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <RadioLib.h>
#include <Wire.h>
#include <SSD1306Wire.h>
#include "ssdv.h"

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

#ifndef OLED_SDA
#define OLED_SDA  4
#endif
#ifndef OLED_SCL
#define OLED_SCL  15
#endif
#ifndef OLED_RST
#define OLED_RST  16
#endif

// ==================== Constantes ====================
#define MAX_RX_PACKETS          256         // 256 * 256 = 64 Ko en RAM
#define RX_JPG_BUF_SIZE         (64 * 1024) // 64 Ko en RAM pour JPEG décodé
#define TX_PACKET_INTERVAL_MS   80          // Pause inter-paquet TX pour laisser le RX décoder
#define TX_JPG_PATH             "/tx_upload.jpg"
#define TX_SSDV_PATH            "/tx_upload.ssdv"
#define RX_LAST_JPG_PATH        "/rx_last.jpg"

// ==================== Configuration persistante ====================
struct AppConfig {
    uint8_t wifiMode;       // 0 = AP, 1 = STA (avec fallback AP)
    char apSsid[33];
    char apPass[65];
    char staSsid[33];
    char staPass[65];

    float freqMhz;
    float bwKhz;
    uint8_t sf;
    uint8_t cr;
    uint8_t powerDbm;

    char callsign[8];
    char locator[12];
    char imgSize[8];        // "QVGA", "VGA", "SVGA"
    uint8_t ssdvQuality;    // 0..7

    uint8_t httpPostEnabled; // 0 = non, 1 = oui
    char httpPostUrl[96];    // ex: http://192.168.1.50:8080/upload
};

static AppConfig cfg;
static Preferences prefs;
static WebServer server(80);
static SX1278 radio = new Module(LORA_CS, LORA_IRQ, LORA_RST, RADIOLIB_NC);
static SSD1306Wire *display = nullptr;
static bool oledOk = false;

static bool radioReady = false;
static volatile bool rxFlag = false;
static bool wifiIsSta = false;
static uint32_t lastOledMs = 0;

// ==================== État TX ====================
static File txUploadFile;
static bool txUploadOk = false;
static bool txActive = false;
static File txSsdvFile;
static uint32_t txTotalPackets = 0;
static uint32_t txSentPackets = 0;
static uint32_t txLastPktMs = 0;
static uint8_t txImageId = 0;
static String txLastError = "";

// ==================== État RX (100% RAM pendant réception) ====================
static uint8_t *rxPktBuf = nullptr;     // MAX_RX_PACKETS * 256
static bool rxPresent[MAX_RX_PACKETS];
static uint8_t *rxJpgBuf = nullptr;     // RX_JPG_BUF_SIZE
static size_t rxJpgLen = 0;
static bool rxHasImage = false;
static uint8_t rxImageId = 0;
static char rxCallsign[8] = "";
static uint16_t rxWidth = 0;
static uint16_t rxHeight = 0;
static uint16_t rxHighestId = 0;
static uint16_t rxCount = 0;
static bool rxEoi = false;
static uint16_t rxEoiId = 0;
static bool rxComplete = false;
static bool rxForwarded = false;
static uint32_t rxVersion = 0;
static float rxLastRssi = 0.0f;
static float rxLastSnr = 0.0f;

void IRAM_ATTR onRxDone(void) {
    rxFlag = true;
}

// ==================== OLED SSD1306 ====================
static bool probeOledI2C(int sda, int scl) {
    Wire.end();
    Wire.begin(sda, scl);
    Wire.setTimeOut(50);
    Wire.beginTransmission(0x3c);
    return (Wire.endTransmission() == 0);
}

static void initOled() {
    int detectedSda = -1;
    int detectedScl = -1;

    // Tester d'abord 21/22 (V2/V2.1) sans toucher a GPIO 16
    if (probeOledI2C(21, 22)) {
        detectedSda = 21;
        detectedScl = 22;
    } else {
        // Sinon reset OLED (GPIO 16 sur TTGO V1) et test 4/15
        pinMode(OLED_RST, OUTPUT);
        digitalWrite(OLED_RST, LOW);
        delay(20);
        digitalWrite(OLED_RST, HIGH);
        delay(20);
        if (probeOledI2C(OLED_SDA, OLED_SCL)) {
            detectedSda = OLED_SDA;
            detectedScl = OLED_SCL;
        }
    }

    if (detectedSda < 0) {
        Serial.println(F("[OLED] Aucun ecran SSD1306 detecte (0x3c), OLED desactive."));
        oledOk = false;
        return;
    }

    Serial.printf("[OLED] SSD1306 detecte sur SDA=%d, SCL=%d\r\n", detectedSda, detectedScl);
    display = new SSD1306Wire(0x3c, detectedSda, detectedScl, GEOMETRY_128_64, I2C_ONE, 100000);
    display->init();
    display->flipScreenVertically();
    display->setFont(ArialMT_Plain_10);
    display->clear();
    display->drawString(0, 0, "TTGO LoRa SSDV");
    display->drawString(0, 14, "Demarrage...");
    display->display();
    oledOk = true;
}

static void updateOled() {
    if (!oledOk || !display) return;
    display->clear();
    display->setFont(ArialMT_Plain_10);

    display->drawString(0, 0, "TTGO SSDV  " + String(cfg.callsign));

    if (wifiIsSta) {
        display->drawString(0, 13, "WiFi: CLIENT (" + String(cfg.staSsid) + ")");
        display->drawString(0, 25, "IP: " + WiFi.localIP().toString());
    } else {
        display->drawString(0, 13, "WiFi: AP (" + String(cfg.apSsid) + ")");
        display->drawString(0, 25, "IP: " + WiFi.softAPIP().toString());
    }

    char loraLine[32];
    snprintf(loraLine, sizeof(loraLine), "%.3fMHz SF%u BW%.0f",
             cfg.freqMhz, cfg.sf, cfg.bwKhz);
    display->drawString(0, 38, loraLine);

    if (txActive) {
        display->drawString(0, 51, "TX: " + String(txSentPackets) + "/" + String(txTotalPackets) + " pkts");
    } else if (rxHasImage) {
        String st = rxComplete ? "OK" : "RX";
        display->drawString(0, 51, st + ": " + String(rxCount) + " pkts (" + String(rxLastRssi, 0) + "dBm)");
    } else {
        display->drawString(0, 51, radioReady ? "RX: En ecoute..." : "LoRa: ERREUR");
    }

    display->display();
}

// ==================== Helpers JSON & Config ====================
static String jsonEscape(const char *s) {
    String out;
    while (*s) {
        if (*s == '"' || *s == '\\') out += '\\';
        out += *s++;
    }
    return out;
}

static void loadConfig() {
    prefs.begin("ttgo_ssdv", true);
    cfg.wifiMode = prefs.getUChar("wifiMode", 0);
    strlcpy(cfg.apSsid, prefs.getString("apSsid", "TTGO-SSDV").c_str(), sizeof(cfg.apSsid));
    strlcpy(cfg.apPass, prefs.getString("apPass", "12345678").c_str(), sizeof(cfg.apPass));
    strlcpy(cfg.staSsid, prefs.getString("staSsid", "").c_str(), sizeof(cfg.staSsid));
    strlcpy(cfg.staPass, prefs.getString("staPass", "").c_str(), sizeof(cfg.staPass));

    cfg.freqMhz = prefs.getFloat("freqMhz", 434.650f);
    cfg.bwKhz = prefs.getFloat("bwKhz", 125.0f);
    cfg.sf = prefs.getUChar("sf", 8);
    cfg.cr = prefs.getUChar("cr", 5);
    cfg.powerDbm = prefs.getUChar("powerDbm", 17);

    strlcpy(cfg.callsign, prefs.getString("callsign", "BALLON").c_str(), sizeof(cfg.callsign));
    strlcpy(cfg.locator, prefs.getString("locator", "JN18EU").c_str(), sizeof(cfg.locator));
    strlcpy(cfg.imgSize, prefs.getString("imgSize", "QVGA").c_str(), sizeof(cfg.imgSize));
    cfg.ssdvQuality = prefs.getUChar("ssdvQual", 4);
    cfg.httpPostEnabled = prefs.getUChar("httpEn", 0);
    strlcpy(cfg.httpPostUrl, prefs.getString("httpUrl", "http://192.168.1.50:8080/upload").c_str(), sizeof(cfg.httpPostUrl));
    prefs.end();
}

static void saveConfig() {
    prefs.begin("ttgo_ssdv", false);
    prefs.putUChar("wifiMode", cfg.wifiMode);
    prefs.putString("apSsid", cfg.apSsid);
    prefs.putString("apPass", cfg.apPass);
    prefs.putString("staSsid", cfg.staSsid);
    prefs.putString("staPass", cfg.staPass);

    prefs.putFloat("freqMhz", cfg.freqMhz);
    prefs.putFloat("bwKhz", cfg.bwKhz);
    prefs.putUChar("sf", cfg.sf);
    prefs.putUChar("cr", cfg.cr);
    prefs.putUChar("powerDbm", cfg.powerDbm);

    prefs.putString("callsign", cfg.callsign);
    prefs.putString("locator", cfg.locator);
    prefs.putString("imgSize", cfg.imgSize);
    prefs.putUChar("ssdvQual", cfg.ssdvQuality);
    prefs.putUChar("httpEn", cfg.httpPostEnabled);
    prefs.putString("httpUrl", cfg.httpPostUrl);
    prefs.end();
}

// ==================== Initialisation Wi-Fi ====================
static void initWiFi() {
    WiFi.disconnect(true);
    delay(100);
    wifiIsSta = false;

    if (cfg.wifiMode == 1 && strlen(cfg.staSsid) > 0) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(cfg.staSsid, cfg.staPass);
        Serial.printf("[WiFi] Connexion STA a '%s'...", cfg.staSsid);
        uint32_t t0 = millis();
        while (WiFi.status() != WL_CONNECTED && (millis() - t0 < 12000)) {
            delay(300);
            Serial.print(".");
        }
        if (WiFi.status() == WL_CONNECTED) {
            wifiIsSta = true;
            Serial.printf("\r\n[WiFi] Connecte en CLIENT (STA) ! IP: %s\r\n",
                          WiFi.localIP().toString().c_str());
            updateOled();
            return;
        }
        Serial.println(F("\r\n[WiFi] Echec STA, bascule en Point d'Acces (AP)..."));
    }

    WiFi.mode(WIFI_AP);
    if (strlen(cfg.apPass) >= 8) {
        WiFi.softAP(cfg.apSsid, cfg.apPass);
    } else {
        WiFi.softAP(cfg.apSsid);
    }
    Serial.printf("[WiFi] Mode AP actif : SSID='%s' | IP: %s\r\n",
                  cfg.apSsid, WiFi.softAPIP().toString().c_str());
    updateOled();
}

// ==================== Initialisation LoRa ====================
static bool initRadio() {
    SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
    Serial.printf("[LoRa] Init %.3f MHz | BW %.1f | SF%u | CR 4/%u | %u dBm...\r\n",
                  cfg.freqMhz, cfg.bwKhz, cfg.sf, cfg.cr, cfg.powerDbm);
    int state = radio.begin(cfg.freqMhz, cfg.bwKhz, cfg.sf, cfg.cr,
                            0x12, cfg.powerDbm, 8, 0);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[LoRa] ECHEC init (code %d)\r\n", state);
        return false;
    }
    radio.setCRC(true);
    radio.setDio0Action(onRxDone, RISING);
    state = radio.startReceive();
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[LoRa] ECHEC startReceive (code %d)\r\n", state);
        return false;
    }
    Serial.println(F("[LoRa] Pret en ecoute."));
    return true;
}

// ==================== RX : Stockage RAM + Décodage progressif ====================
static void resetRxState() {
    memset(rxPresent, 0, sizeof(rxPresent));
    rxHasImage = false;
    rxImageId = 0;
    rxCallsign[0] = '\0';
    rxWidth = 0;
    rxHeight = 0;
    rxHighestId = 0;
    rxCount = 0;
    rxEoi = false;
    rxEoiId = 0;
    rxComplete = false;
    rxForwarded = false;
    rxJpgLen = 0;
    rxVersion++;
}

static void forwardRxImageHttp() {
    if (!cfg.httpPostEnabled || strlen(cfg.httpPostUrl) == 0 || !rxJpgBuf || rxJpgLen == 0) {
        return;
    }
    HTTPClient http;
    http.setTimeout(5000);
    if (!http.begin(cfg.httpPostUrl)) {
        Serial.printf("[HTTP] URL invalide : %s\r\n", cfg.httpPostUrl);
        return;
    }
    http.addHeader("Content-Type", "image/jpeg");
    http.addHeader("X-Callsign", rxCallsign);
    http.addHeader("X-Image-Id", String(rxImageId));
    http.addHeader("X-Width", String(rxWidth));
    http.addHeader("X-Height", String(rxHeight));

    int code = http.POST(rxJpgBuf, rxJpgLen);
    if (code > 0) {
        Serial.printf("[HTTP] POST %u octets -> %s (code %d)\r\n",
                      (unsigned)rxJpgLen, cfg.httpPostUrl, code);
    } else {
        Serial.printf("[HTTP] Echec POST vers %s : %s\r\n",
                      cfg.httpPostUrl, http.errorToString(code).c_str());
    }
    http.end();
}

static bool checkAllRxPresent(uint16_t upTo) {
    if (upTo >= MAX_RX_PACKETS) return false;
    for (uint16_t i = 0; i <= upTo; i++) {
        if (!rxPresent[i]) return false;
    }
    return true;
}

static void decodeProgressiveRx() {
    if (!rxJpgBuf || !rxPktBuf || !rxHasImage || rxCount == 0) return;

    ssdv_t ssdv;
    ssdv_dec_init(&ssdv);
    ssdv_dec_set_buffer(&ssdv, rxJpgBuf, RX_JPG_BUF_SIZE);

    uint16_t limit = (rxHighestId < MAX_RX_PACKETS) ? rxHighestId : (MAX_RX_PACKETS - 1);
    for (uint16_t i = 0; i <= limit; i++) {
        if (rxPresent[i]) {
            ssdv_dec_feed(&ssdv, &rxPktBuf[(size_t)i * SSDV_PKT_SIZE]);
        }
    }

    uint8_t *jpgPtr = nullptr;
    size_t jpgLen = 0;
    if (ssdv_dec_get_jpeg(&ssdv, &jpgPtr, &jpgLen) == SSDV_OK && jpgPtr && jpgLen > 0) {
        rxJpgLen = jpgLen;
        rxVersion++;
        if (rxComplete) {
            File out = SPIFFS.open(RX_LAST_JPG_PATH, FILE_WRITE);
            if (out) {
                out.write(rxJpgBuf, rxJpgLen);
                out.close();
                Serial.printf("[RX] Image complete sauvegardee en SPIFFS (%u octets)\r\n", (unsigned)rxJpgLen);
            }
            if (!rxForwarded) {
                rxForwarded = true;
                forwardRxImageHttp();
            }
        }
    }
}

static void handleRxPacket() {
    uint8_t rxBuf[SSDV_PKT_SIZE - 1];
    size_t len = radio.getPacketLength();
    int state = radio.readData(rxBuf, sizeof(rxBuf));

    // Relancer immediatement l'ecoute avant tout traitement
    if (!txActive) {
        radio.startReceive();
    }

    if (state != RADIOLIB_ERR_NONE || len != (SSDV_PKT_SIZE - 1)) {
        return;
    }

    uint8_t pkt[SSDV_PKT_SIZE];
    pkt[0] = 0x55;
    memcpy(&pkt[1], rxBuf, SSDV_PKT_SIZE - 1);

    int rsErr = 0;
    if (ssdv_dec_is_packet(pkt, &rsErr) != 0) {
        Serial.println(F("[RX] Paquet SSDV invalide"));
        return;
    }

    ssdv_packet_info_t info;
    ssdv_dec_header(&info, pkt);

    if (rxHasImage && info.image_id != rxImageId) {
        Serial.printf("[RX] Nouvelle image ID=%u, reinitialisation buffer RX\r\n", info.image_id);
        resetRxState();
    }

    if (!rxHasImage) {
        rxHasImage = true;
        rxImageId = info.image_id;
        strlcpy(rxCallsign, info.callsign_s, sizeof(rxCallsign));
        rxWidth = info.width;
        rxHeight = info.height;
    }

    rxLastRssi = radio.getRSSI();
    rxLastSnr = radio.getSNR();

    if (info.packet_id < MAX_RX_PACKETS && rxPktBuf != nullptr) {
        memcpy(&rxPktBuf[(size_t)info.packet_id * SSDV_PKT_SIZE], pkt, SSDV_PKT_SIZE);
        if (!rxPresent[info.packet_id]) {
            rxPresent[info.packet_id] = true;
            rxCount++;
        }
        if (info.packet_id > rxHighestId) {
            rxHighestId = info.packet_id;
        }
    }

    if (info.eoi) {
        rxEoi = true;
        rxEoiId = info.packet_id;
    }
    if (rxEoi && checkAllRxPresent(rxEoiId)) {
        rxComplete = true;
    }

    Serial.printf("[RX] Img=%u Pkt=%u %s| RSSI=%.1f SNR=%.1f\r\n",
                  info.image_id, info.packet_id, info.eoi ? "(EOI) " : "", rxLastRssi, rxLastSnr);

    decodeProgressiveRx();
    updateOled();
}

// ==================== TX : Encodage SSDV & Envoi non-bloquant ====================
static bool startSsdvTxFromSpiffs() {
    if (!radioReady) {
        txLastError = "Radio LoRa non initialisee";
        return false;
    }
    File jpg = SPIFFS.open(TX_JPG_PATH, FILE_READ);
    if (!jpg) {
        txLastError = "Fichier /tx_upload.jpg introuvable";
        return false;
    }
    File out = SPIFFS.open(TX_SSDV_PATH, FILE_WRITE);
    if (!out) {
        jpg.close();
        txLastError = "Impossible d'ecrire /tx_upload.ssdv";
        return false;
    }

    ssdv_t ssdv;
    uint8_t pkt[SSDV_PKT_SIZE];
    uint8_t feed[128];

    ssdv_enc_init(&ssdv, SSDV_TYPE_NOFEC, cfg.callsign, txImageId++, cfg.ssdvQuality);
    ssdv_enc_set_buffer(&ssdv, pkt);

    uint32_t pkts = 0;
    int st = 0;
    while (true) {
        while ((st = ssdv_enc_get_packet(&ssdv)) == SSDV_FEED_ME) {
            size_t n = jpg.read(feed, sizeof(feed));
            if (n == 0) break;
            ssdv_enc_feed(&ssdv, feed, n);
        }
        if (st == SSDV_EOI) break;
        if (st != SSDV_OK) {
            txLastError = "Erreur encodage SSDV (dimensions multiples de 16 requises)";
            jpg.close();
            out.close();
            return false;
        }
        out.write(pkt, SSDV_PKT_SIZE);
        pkts++;
    }
    jpg.close();
    out.close();

    if (pkts == 0) {
        txLastError = "Aucun paquet SSDV genere";
        return false;
    }

    txSsdvFile = SPIFFS.open(TX_SSDV_PATH, FILE_READ);
    if (!txSsdvFile) {
        txLastError = "Erreur reouverture /tx_upload.ssdv";
        return false;
    }

    radio.clearDio0Action();
    txTotalPackets = pkts;
    txSentPackets = 0;
    txLastPktMs = 0;
    txLastError = "";
    txActive = true;
    Serial.printf("[TX] Debut emission SSDV : %u paquets\r\n", (unsigned)txTotalPackets);
    updateOled();
    return true;
}

static void stepTx() {
    if (!txActive) return;

    // Respecter l'intervalle inter-paquet sans bloquer le serveur Web
    if (txLastPktMs != 0 && (millis() - txLastPktMs < TX_PACKET_INTERVAL_MS)) {
        return;
    }

    if (txSsdvFile.available() >= SSDV_PKT_SIZE) {
        uint8_t pkt[SSDV_PKT_SIZE];
        if (txSsdvFile.read(pkt, SSDV_PKT_SIZE) == SSDV_PKT_SIZE) {
            radio.transmit(&pkt[1], SSDV_PKT_SIZE - 1);
            txSentPackets++;
            txLastPktMs = millis();
            Serial.printf("[TX] Paquet %u/%u\r\n", (unsigned)txSentPackets, (unsigned)txTotalPackets);
            updateOled();
            return;
        }
    }

    // Fin de transmission : retour en RX
    txSsdvFile.close();
    txActive = false;
    radio.setDio0Action(onRxDone, RISING);
    radio.startReceive();
    Serial.println(F("[TX] Emission terminee, retour en ecoute RX."));
    updateOled();
}

// ==================== Serveur Web (SPIFFS + API) ====================
static void serveStaticFile(const char *path, const char *mime) {
    if (!SPIFFS.exists(path)) {
        server.send(404, "text/plain", "Fichier absent de SPIFFS");
        return;
    }
    File f = SPIFFS.open(path, FILE_READ);
    server.streamFile(f, mime);
    f.close();
}

static void handleApiConfigGet() {
    String ip = wifiIsSta ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    String json = "{";
    json += "\"wifiMode\":" + String(cfg.wifiMode) + ",";
    json += "\"apSsid\":\"" + jsonEscape(cfg.apSsid) + "\",";
    json += "\"apPass\":\"" + jsonEscape(cfg.apPass) + "\",";
    json += "\"staSsid\":\"" + jsonEscape(cfg.staSsid) + "\",";
    json += "\"staPass\":\"" + jsonEscape(cfg.staPass) + "\",";
    json += "\"ip\":\"" + ip + "\",";
    json += "\"freqMhz\":" + String(cfg.freqMhz, 3) + ",";
    json += "\"bwKhz\":" + String(cfg.bwKhz, 1) + ",";
    json += "\"sf\":" + String(cfg.sf) + ",";
    json += "\"cr\":" + String(cfg.cr) + ",";
    json += "\"powerDbm\":" + String(cfg.powerDbm) + ",";
    json += "\"callsign\":\"" + jsonEscape(cfg.callsign) + "\",";
    json += "\"locator\":\"" + jsonEscape(cfg.locator) + "\",";
    json += "\"imgSize\":\"" + jsonEscape(cfg.imgSize) + "\",";
    json += "\"ssdvQuality\":" + String(cfg.ssdvQuality) + ",";
    json += "\"httpPostEnabled\":" + String(cfg.httpPostEnabled) + ",";
    json += "\"httpPostUrl\":\"" + jsonEscape(cfg.httpPostUrl) + "\"";
    json += "}";
    server.send(200, "application/json", json);
}

static void handleApiConfigPost() {
    bool wifiChanged = false;

    if (server.hasArg("wifiMode")) {
        uint8_t m = (uint8_t)server.arg("wifiMode").toInt();
        if (m != cfg.wifiMode) { cfg.wifiMode = m; wifiChanged = true; }
    }
    if (server.hasArg("apSsid")) {
        if (server.arg("apSsid") != cfg.apSsid) wifiChanged = true;
        strlcpy(cfg.apSsid, server.arg("apSsid").c_str(), sizeof(cfg.apSsid));
    }
    if (server.hasArg("apPass")) {
        if (server.arg("apPass") != cfg.apPass) wifiChanged = true;
        strlcpy(cfg.apPass, server.arg("apPass").c_str(), sizeof(cfg.apPass));
    }
    if (server.hasArg("staSsid")) {
        if (server.arg("staSsid") != cfg.staSsid) wifiChanged = true;
        strlcpy(cfg.staSsid, server.arg("staSsid").c_str(), sizeof(cfg.staSsid));
    }
    if (server.hasArg("staPass")) {
        if (server.arg("staPass") != cfg.staPass) wifiChanged = true;
        strlcpy(cfg.staPass, server.arg("staPass").c_str(), sizeof(cfg.staPass));
    }

    if (server.hasArg("freqMhz")) cfg.freqMhz = server.arg("freqMhz").toFloat();
    if (server.hasArg("bwKhz")) cfg.bwKhz = server.arg("bwKhz").toFloat();
    if (server.hasArg("sf")) cfg.sf = (uint8_t)constrain(server.arg("sf").toInt(), 7, 12);
    if (server.hasArg("cr")) cfg.cr = (uint8_t)constrain(server.arg("cr").toInt(), 5, 8);
    if (server.hasArg("powerDbm")) cfg.powerDbm = (uint8_t)constrain(server.arg("powerDbm").toInt(), 2, 17);

    if (server.hasArg("callsign")) {
        String cs = server.arg("callsign");
        cs.toUpperCase();
        strlcpy(cfg.callsign, cs.c_str(), sizeof(cfg.callsign));
    }
    if (server.hasArg("locator")) {
        String loc = server.arg("locator");
        loc.toUpperCase();
        strlcpy(cfg.locator, loc.c_str(), sizeof(cfg.locator));
    }
    if (server.hasArg("imgSize")) {
        strlcpy(cfg.imgSize, server.arg("imgSize").c_str(), sizeof(cfg.imgSize));
    }
    if (server.hasArg("ssdvQuality")) {
        cfg.ssdvQuality = (uint8_t)constrain(server.arg("ssdvQuality").toInt(), 0, 7);
    }
    if (server.hasArg("httpPostEnabled")) {
        cfg.httpPostEnabled = (uint8_t)(server.arg("httpPostEnabled").toInt() ? 1 : 0);
    }
    if (server.hasArg("httpPostUrl")) {
        String url = server.arg("httpPostUrl");
        url.trim();
        if (url.length() > 0 && !url.startsWith("http://") && !url.startsWith("https://")) {
            url = "http://" + url;
        }
        strlcpy(cfg.httpPostUrl, url.c_str(), sizeof(cfg.httpPostUrl));
    }

    saveConfig();
    if (!txActive) {
        radioReady = initRadio();
    }
    updateOled();

    server.send(200, "application/json", "{\"ok\":true}");

    if (wifiChanged) {
        delay(300);
        initWiFi();
    }
}

static void handleApiStatus() {
    String missing = "[";
    bool first = true;
    if (rxHasImage) {
        uint16_t limit = (rxHighestId < MAX_RX_PACKETS) ? rxHighestId : (MAX_RX_PACKETS - 1);
        for (uint16_t i = 0; i <= limit; i++) {
            if (!rxPresent[i]) {
                if (!first) missing += ",";
                missing += String(i);
                first = false;
            }
        }
    }
    missing += "]";

    String json = "{";
    json += "\"txActive\":" + String(txActive ? "true" : "false") + ",";
    json += "\"txSent\":" + String(txSentPackets) + ",";
    json += "\"txTotal\":" + String(txTotalPackets) + ",";
    json += "\"txError\":\"" + jsonEscape(txLastError.c_str()) + "\",";
    json += "\"rxHasImage\":" + String(rxHasImage ? "true" : "false") + ",";
    json += "\"rxImageId\":" + String(rxImageId) + ",";
    json += "\"rxCallsign\":\"" + jsonEscape(rxCallsign) + "\",";
    json += "\"rxWidth\":" + String(rxWidth) + ",";
    json += "\"rxHeight\":" + String(rxHeight) + ",";
    json += "\"rxCount\":" + String(rxCount) + ",";
    json += "\"rxHighest\":" + String(rxHighestId) + ",";
    json += "\"rxEoi\":" + String(rxEoi ? "true" : "false") + ",";
    json += "\"rxComplete\":" + String(rxComplete ? "true" : "false") + ",";
    json += "\"rxVersion\":" + String(rxVersion) + ",";
    json += "\"rxRssi\":" + String(rxLastRssi, 1) + ",";
    json += "\"rxSnr\":" + String(rxLastSnr, 1) + ",";
    json += "\"missing\":" + missing;
    json += "}";
    server.send(200, "application/json", json);
}

static void handleApiTxUploadData() {
    HTTPUpload &upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        txUploadOk = false;
        txUploadFile = SPIFFS.open(TX_JPG_PATH, FILE_WRITE);
        Serial.printf("[WEB] Reception upload JPEG: %s\r\n", upload.filename.c_str());
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (txUploadFile) {
            txUploadFile.write(upload.buf, upload.currentSize);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (txUploadFile) {
            txUploadFile.close();
            txUploadOk = (upload.totalSize > 0);
            Serial.printf("[WEB] Upload termine (%u octets)\r\n", (unsigned)upload.totalSize);
        }
    }
}

static void handleApiTxUploadDone() {
    if (txActive) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"Emission deja en cours\"}");
        return;
    }
    if (!txUploadOk) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"Echec upload JPEG\"}");
        return;
    }
    if (startSsdvTxFromSpiffs()) {
        server.send(200, "application/json",
                    "{\"ok\":true,\"packets\":" + String(txTotalPackets) + "}");
    } else {
        server.send(400, "application/json",
                    "{\"ok\":false,\"error\":\"" + jsonEscape(txLastError.c_str()) + "\"}");
    }
}

static void handleApiRxImage() {
    if (rxJpgBuf && rxJpgLen > 0) {
        server.sendHeader("Cache-Control", "no-store");
        server.send_P(200, "image/jpeg", (const char *)rxJpgBuf, rxJpgLen);
    } else if (SPIFFS.exists(RX_LAST_JPG_PATH)) {
        serveStaticFile(RX_LAST_JPG_PATH, "image/jpeg");
    } else {
        server.send(404, "text/plain", "Aucune image recue");
    }
}

static void handleApiRxReset() {
    resetRxState();
    rxFlag = false;
    if (!txActive) {
        radioReady = initRadio();
    }
    updateOled();
    Serial.println(F("[RX] Buffer efface et ecoute LoRa reinitialisee."));
    server.send(200, "application/json", "{\"ok\":true}");
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println(F("\r\n=== TTGO LoRa SSDV Web ==="));
    Serial.flush();

    Serial.println(F("[BOOT] 1. SPIFFS..."));
    Serial.flush();
    if (!SPIFFS.begin(true)) {
        Serial.println(F("[ERR] Montage SPIFFS echoue !"));
    }

    Serial.println(F("[BOOT] 2. Config & RAM..."));
    Serial.flush();
    loadConfig();
    rxPktBuf = (uint8_t *)malloc((size_t)MAX_RX_PACKETS * SSDV_PKT_SIZE);
    rxJpgBuf = (uint8_t *)malloc(RX_JPG_BUF_SIZE);
    if (!rxPktBuf || !rxJpgBuf) {
        Serial.println(F("[ERR] Allocation RAM RX echouee !"));
    }
    resetRxState();

    Serial.println(F("[BOOT] 3. OLED..."));
    Serial.flush();
    initOled();

    Serial.println(F("[BOOT] 4. WiFi..."));
    Serial.flush();
    initWiFi();

    Serial.println(F("[BOOT] 5. LoRa..."));
    Serial.flush();
    radioReady = initRadio();
    updateOled();

    Serial.println(F("[BOOT] 6. WebServer..."));
    Serial.flush();

    server.on("/", HTTP_GET, []() { serveStaticFile("/index.html", "text/html; charset=utf-8"); });
    server.on("/style.css", HTTP_GET, []() { serveStaticFile("/style.css", "text/css; charset=utf-8"); });
    server.on("/app.js", HTTP_GET, []() { serveStaticFile("/app.js", "application/javascript; charset=utf-8"); });

    server.on("/api/config", HTTP_GET, handleApiConfigGet);
    server.on("/api/config", HTTP_POST, handleApiConfigPost);
    server.on("/api/status", HTTP_GET, handleApiStatus);
    server.on("/api/tx", HTTP_POST, handleApiTxUploadDone, handleApiTxUploadData);
    server.on("/api/rx/image.jpg", HTTP_GET, handleApiRxImage);
    server.on("/api/rx/reset", HTTP_POST, handleApiRxReset);

    server.begin();
    Serial.println(F("[WEB] Serveur HTTP demarre sur le port 80."));
}

void loop() {
    server.handleClient();

    if (txActive) {
        stepTx();
    } else if (rxFlag) {
        rxFlag = false;
        handleRxPacket();
    }

    if (millis() - lastOledMs > 2000) {
        lastOledMs = millis();
        updateOled();
    }
}
