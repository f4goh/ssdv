#ifndef SX1278_RPI_HPP
#define SX1278_RPI_HPP

#include <cstdint>
#include <cstddef>

/**
 * Pilote SX1278 (RA-02) pour Raspberry Pi Zero via /dev/spidev0.0 et /dev/gpiochip0.
 *
 * Affectation GPIO (numérotation BCM) :
 *   - SCK  : GPIO 11 (SPI0 SCLK, pin physique 23)
 *   - MOSI : GPIO 10 (SPI0 MOSI, pin physique 19)
 *   - MISO : GPIO 9  (SPI0 MISO, pin physique 21)
 *   - CS   : GPIO 8  (SPI0 CE0,  pin physique 24)
 *   - RST  : GPIO 0  (ID_SD,     pin physique 27)
 *   - DIO0 : GPIO 22 (IRQ,       pin physique 15)
 */
class SX1278Rpi {
public:
    SX1278Rpi(const char *spiDev = "/dev/spidev0.0",
              const char *gpioChip = "/dev/gpiochip0",
              uint32_t rstPin = 0,
              uint32_t dio0Pin = 22);
    ~SX1278Rpi();

    bool begin(double freqMhz = 434.650,
               uint8_t sf = 8,
               uint8_t cr = 5,
               uint8_t syncWord = 0x12,
               uint8_t txPowerDbm = 17);

    bool transmitPacket(const uint8_t *data, size_t len, uint32_t timeoutMs = 5000);

private:
    const char *spiDev_;
    const char *gpioChip_;
    uint32_t rstPin_;
    uint32_t dio0Pin_;

    int spiFd_;
    int chipFd_;
    int rstFd_;
    int dio0Fd_;

    bool initSpi();
    bool initGpio();
    void resetChip();
    int readDio0();

    uint8_t readReg(uint8_t addr);
    void writeReg(uint8_t addr, uint8_t val);
    void writeFifo(const uint8_t *data, size_t len);
};

#endif // SX1278_RPI_HPP
