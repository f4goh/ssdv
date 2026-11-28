#include "sx1278_rpi.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <vector>

// Registres SX1278 (mode LoRa)
static constexpr uint8_t REG_FIFO                 = 0x00;
static constexpr uint8_t REG_OP_MODE              = 0x01;
static constexpr uint8_t REG_FRF_MSB              = 0x06;
static constexpr uint8_t REG_FRF_MID              = 0x07;
static constexpr uint8_t REG_FRF_LSB              = 0x08;
static constexpr uint8_t REG_PA_CONFIG            = 0x09;
static constexpr uint8_t REG_OCP                  = 0x0B;
static constexpr uint8_t REG_LNA                  = 0x0C;
static constexpr uint8_t REG_FIFO_ADDR_PTR        = 0x0D;
static constexpr uint8_t REG_FIFO_TX_BASE_ADDR    = 0x0E;
static constexpr uint8_t REG_IRQ_FLAGS            = 0x12;
static constexpr uint8_t REG_MODEM_CONFIG_1       = 0x1D;
static constexpr uint8_t REG_MODEM_CONFIG_2       = 0x1E;
static constexpr uint8_t REG_PREAMBLE_MSB         = 0x20;
static constexpr uint8_t REG_PREAMBLE_LSB         = 0x21;
static constexpr uint8_t REG_PAYLOAD_LENGTH       = 0x22;
static constexpr uint8_t REG_MODEM_CONFIG_3       = 0x26;
static constexpr uint8_t REG_SYNC_WORD            = 0x39;
static constexpr uint8_t REG_DIO_MAPPING_1        = 0x40;
static constexpr uint8_t REG_VERSION              = 0x42;

static constexpr uint8_t MODE_LONG_RANGE_MODE     = 0x80;
static constexpr uint8_t MODE_SLEEP               = 0x00;
static constexpr uint8_t MODE_STDBY               = 0x01;
static constexpr uint8_t MODE_TX                  = 0x03;

static constexpr uint8_t IRQ_TX_DONE_MASK         = 0x08;

SX1278Rpi::SX1278Rpi(const char *spiDev, const char *gpioChip, uint32_t rstPin, uint32_t dio0Pin)
    : spiDev_(spiDev), gpioChip_(gpioChip), rstPin_(rstPin), dio0Pin_(dio0Pin),
      spiFd_(-1), chipFd_(-1), rstFd_(-1), dio0Fd_(-1) {}

SX1278Rpi::~SX1278Rpi() {
    if (rstFd_ >= 0) close(rstFd_);
    if (dio0Fd_ >= 0) close(dio0Fd_);
    if (chipFd_ >= 0) close(chipFd_);
    if (spiFd_ >= 0) close(spiFd_);
}

bool SX1278Rpi::initSpi() {
    spiFd_ = open(spiDev_, O_RDWR);
    if (spiFd_ < 0) {
        std::perror("[ERR] Ouverture SPI");
        return false;
    }

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    uint32_t speed = 4000000; // 4 MHz (tres fiable sur fils dupont RA-02)

    if (ioctl(spiFd_, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(spiFd_, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(spiFd_, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        std::perror("[ERR] Configuration SPI");
        return false;
    }
    return true;
}

bool SX1278Rpi::initGpio() {
    chipFd_ = open(gpioChip_, O_RDONLY);
    if (chipFd_ < 0) {
        std::perror("[ERR] Ouverture gpiochip");
        return false;
    }

    // Ligne RST en sortie (valeur initiale = 1)
    struct gpiohandle_request reqRst;
    std::memset(&reqRst, 0, sizeof(reqRst));
    reqRst.lineoffsets[0] = rstPin_;
    reqRst.flags = GPIOHANDLE_REQUEST_OUTPUT;
    reqRst.default_values[0] = 1;
    reqRst.lines = 1;
    std::snprintf(reqRst.consumer_label, sizeof(reqRst.consumer_label), "sx1278_rst");

    if (ioctl(chipFd_, GPIO_GET_LINEHANDLE_IOCTL, &reqRst) < 0) {
        std::perror("[ERR] GPIO_GET_LINEHANDLE_IOCTL (RST)");
        return false;
    }
    rstFd_ = reqRst.fd;

    // Ligne DIO0 en entree
    struct gpiohandle_request reqDio;
    std::memset(&reqDio, 0, sizeof(reqDio));
    reqDio.lineoffsets[0] = dio0Pin_;
    reqDio.flags = GPIOHANDLE_REQUEST_INPUT;
    reqDio.lines = 1;
    std::snprintf(reqDio.consumer_label, sizeof(reqDio.consumer_label), "sx1278_dio0");

    if (ioctl(chipFd_, GPIO_GET_LINEHANDLE_IOCTL, &reqDio) < 0) {
        std::perror("[ERR] GPIO_GET_LINEHANDLE_IOCTL (DIO0)");
        return false;
    }
    dio0Fd_ = reqDio.fd;

    return true;
}

void SX1278Rpi::resetChip() {
    struct gpiohandle_data data;
    data.values[0] = 0;
    ioctl(rstFd_, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    data.values[0] = 1;
    ioctl(rstFd_, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

int SX1278Rpi::readDio0() {
    struct gpiohandle_data data;
    if (ioctl(dio0Fd_, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &data) < 0) {
        return -1;
    }
    return static_cast<int>(data.values[0]);
}

uint8_t SX1278Rpi::readReg(uint8_t addr) {
    uint8_t tx[2] = {static_cast<uint8_t>(addr & 0x7F), 0x00};
    uint8_t rx[2] = {0, 0};

    struct spi_ioc_transfer tr {};
    tr.tx_buf = reinterpret_cast<unsigned long>(tx);
    tr.rx_buf = reinterpret_cast<unsigned long>(rx);
    tr.len = 2;

    if (ioctl(spiFd_, SPI_IOC_MESSAGE(1), &tr) < 0) {
        std::perror("[ERR] SPI readReg");
        return 0;
    }
    return rx[1];
}

void SX1278Rpi::writeReg(uint8_t addr, uint8_t val) {
    uint8_t tx[2] = {static_cast<uint8_t>(addr | 0x80), val};
    uint8_t rx[2] = {0, 0};

    struct spi_ioc_transfer tr {};
    tr.tx_buf = reinterpret_cast<unsigned long>(tx);
    tr.rx_buf = reinterpret_cast<unsigned long>(rx);
    tr.len = 2;

    if (ioctl(spiFd_, SPI_IOC_MESSAGE(1), &tr) < 0) {
        std::perror("[ERR] SPI writeReg");
    }
}

void SX1278Rpi::writeFifo(const uint8_t *data, size_t len) {
    std::vector<uint8_t> tx(len + 1);
    tx[0] = REG_FIFO | 0x80;
    std::memcpy(&tx[1], data, len);

    struct spi_ioc_transfer tr {};
    tr.tx_buf = reinterpret_cast<unsigned long>(tx.data());
    tr.rx_buf = 0;
    tr.len = static_cast<uint32_t>(tx.size());

    if (ioctl(spiFd_, SPI_IOC_MESSAGE(1), &tr) < 0) {
        std::perror("[ERR] SPI writeFifo");
    }
}

bool SX1278Rpi::begin(double freqMhz, uint8_t sf, uint8_t cr, uint8_t syncWord, uint8_t txPowerDbm) {
    if (!initSpi() || !initGpio()) {
        return false;
    }

    resetChip();

    uint8_t version = readReg(REG_VERSION);
    if (version != 0x12) {
        std::fprintf(stderr, "[ERR] SX1278 non detecte (RegVersion=0x%02X, attendu 0x12)\n", version);
        return false;
    }
    std::printf("[LoRa] SX1278 detecte (version 0x%02X)\n", version);

    // Passage en Sleep puis activation du mode LoRa
    writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_SLEEP);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    // Frequence porteuse : FRF = (freq_Hz * 2^19) / 32e6
    uint64_t frf = static_cast<uint64_t>((freqMhz * 1e6 * 524288.0) / 32000000.0);
    writeReg(REG_FRF_MSB, static_cast<uint8_t>((frf >> 16) & 0xFF));
    writeReg(REG_FRF_MID, static_cast<uint8_t>((frf >> 8) & 0xFF));
    writeReg(REG_FRF_LSB, static_cast<uint8_t>(frf & 0xFF));

    // Base FIFO TX = 0x00
    writeReg(REG_FIFO_TX_BASE_ADDR, 0x00);

    // Puissance PA_BOOST (2..17 dBm)
    if (txPowerDbm < 2) txPowerDbm = 2;
    if (txPowerDbm > 17) txPowerDbm = 17;
    writeReg(REG_PA_CONFIG, 0x80 | 0x70 | (txPowerDbm - 2));
    writeReg(REG_OCP, 0x20 | 0x0F); // Protection surintensite ~120 mA
    writeReg(REG_LNA, 0x23);

    // ModemConfig1 : BW = 125 kHz (0x70), CR = 4/cr (cr=5 -> 0x02), Explicit Header (0x00)
    uint8_t crBits = static_cast<uint8_t>((cr - 4) << 1);
    writeReg(REG_MODEM_CONFIG_1, 0x70 | crBits);

    // ModemConfig2 : SF (ex: 8 -> 0x80) + CRC ON (0x04)
    if (sf < 6) sf = 6;
    if (sf > 12) sf = 12;
    writeReg(REG_MODEM_CONFIG_2, static_cast<uint8_t>((sf << 4) | 0x04));

    // ModemConfig3 : AgcAutoOn (0x04), LowDataRateOptimize si SF >= 11
    uint8_t mc3 = 0x04 | ((sf >= 11) ? 0x08 : 0x00);
    writeReg(REG_MODEM_CONFIG_3, mc3);

    // Preambule = 8 symboles
    writeReg(REG_PREAMBLE_MSB, 0x00);
    writeReg(REG_PREAMBLE_LSB, 0x08);

    // SyncWord
    writeReg(REG_SYNC_WORD, syncWord);

    // DIO0 -> TxDone (01 dans bits 7:6 = 0x40)
    writeReg(REG_DIO_MAPPING_1, 0x40);

    // Standby
    writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_STDBY);
    return true;
}

bool SX1278Rpi::transmitPacket(const uint8_t *data, size_t len, uint32_t timeoutMs) {
    if (len == 0 || len > 255) {
        return false;
    }

    writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_STDBY);
    writeReg(REG_IRQ_FLAGS, 0xFF);
    writeReg(REG_FIFO_ADDR_PTR, 0x00);
    writeFifo(data, len);
    writeReg(REG_PAYLOAD_LENGTH, static_cast<uint8_t>(len));

    // Lancer TX
    writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_TX);

    auto start = std::chrono::steady_clock::now();
    while (true) {
        if (readDio0() == 1 || (readReg(REG_IRQ_FLAGS) & IRQ_TX_DONE_MASK)) {
            writeReg(REG_IRQ_FLAGS, 0xFF);
            writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_STDBY);
            return true;
        }
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        if (elapsed >= static_cast<long long>(timeoutMs)) {
            std::fprintf(stderr, "[ERR] Timeout TX LoRa (%u ms)\n", timeoutMs);
            writeReg(REG_IRQ_FLAGS, 0xFF);
            writeReg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_STDBY);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
