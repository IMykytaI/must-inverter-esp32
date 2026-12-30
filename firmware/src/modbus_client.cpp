#include "modbus_client.h"

ModbusRtuClient::ModbusRtuClient(HardwareSerial &serial) : serial_(serial) {}

void ModbusRtuClient::begin(uint32_t baud, int rxPin, int txPin)
{
    rxPin_ = rxPin;
    txPin_ = txPin;
    baud_ = baud;
    serial_.setRxBufferSize(512);
    serial_.begin(baud, SERIAL_8N1, rxPin, txPin);
}

void ModbusRtuClient::setBaudRate(uint32_t baud)
{
    if (baud == baud_ || rxPin_ < 0 || txPin_ < 0)
    {
        return;
    }
    serial_.flush();
    serial_.end();
    vTaskDelay(pdMS_TO_TICKS(10));
    serial_.setRxBufferSize(512);
    serial_.begin(baud, SERIAL_8N1, rxPin_, txPin_);
    baud_ = baud;
}

uint16_t ModbusRtuClient::calcCrc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i)
    {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; ++bit)
        {
            if (crc & 0x0001)
            {
                crc = (crc >> 1) ^ 0xA001;
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

void ModbusRtuClient::formatHexPreview(const uint8_t *data, size_t len, char *dst, size_t dstSize)
{
    if (!dst || dstSize == 0)
        return;
    dst[0] = '\0';
    size_t pos = 0;
    size_t maxBytes = (len > 16) ? 16 : len;
    for (size_t i = 0; i < maxBytes && (pos + 3) < dstSize; ++i)
    {
        pos += snprintf(dst + pos, dstSize - pos, "%02X ", data[i]);
    }
    if (len > maxBytes && (pos + 3) < dstSize)
    {
        snprintf(dst + pos, dstSize - pos, "...");
    }
}

bool ModbusRtuClient::findValidFrame(const uint8_t *buf,
                                     size_t len,
                                     uint8_t slaveId,
                                     uint16_t count,
                                     size_t &outOffset,
                                     bool &outIsException)
{
    const size_t expectedDataBytes = static_cast<size_t>(count) * 2;
    const size_t expectedLen = 5 + expectedDataBytes;

    for (size_t off = 0; off + 5 <= len; ++off)
    {
        if (buf[off] != slaveId)
        {
            continue;
        }

        const uint8_t fn = buf[off + 1];

        // 1. Звичайна відповідь FC 0x03
        if (fn == 0x03 && buf[off + 2] == expectedDataBytes && (off + expectedLen) <= len)
        {
            const uint16_t rxCrc = static_cast<uint16_t>(buf[off + expectedLen - 2]) |
                                   (static_cast<uint16_t>(buf[off + expectedLen - 1]) << 8);
            if (rxCrc == calcCrc16(buf + off, expectedLen - 2))
            {
                outOffset = off;
                outIsException = false;
                return true;
            }
        }

        // 2. Modbus Exception (5 байт: [id][0x83][code][crcLo][crcHi])
        if (fn == (0x03 | 0x80))
        {
            const uint16_t rxCrc = static_cast<uint16_t>(buf[off + 3]) |
                                   (static_cast<uint16_t>(buf[off + 4]) << 8);
            if (rxCrc == calcCrc16(buf + off, 3))
            {
                outOffset = off;
                outIsException = true;
                return true;
            }
        }
    }
    return false;
}

ModbusError ModbusRtuClient::readHoldingRegisters(uint8_t slaveId,
                                                  uint16_t startAddr,
                                                  uint16_t count,
                                                  uint16_t *outRegs,
                                                  uint32_t timeoutMs,
                                                  uint8_t *outException,
                                                  char *outRxHex,
                                                  size_t outRxHexSize)
{
    if (!outRegs || count == 0 || count > 64)
    {
        return ModbusError::InvalidArg;
    }

    // 1. Очистити залишки сміття в RX буфері перед передачею
    while (serial_.available())
    {
        serial_.read();
    }

    // 2. Сформувати запит FC 0x03 (Read Holding Registers)
    uint8_t txBuf[8];
    txBuf[0] = slaveId;
    txBuf[1] = 0x03;
    txBuf[2] = static_cast<uint8_t>(startAddr >> 8);
    txBuf[3] = static_cast<uint8_t>(startAddr & 0xFF);
    txBuf[4] = static_cast<uint8_t>(count >> 8);
    txBuf[5] = static_cast<uint8_t>(count & 0xFF);
    const uint16_t txCrc = calcCrc16(txBuf, 6);
    txBuf[6] = static_cast<uint8_t>(txCrc & 0xFF);        // CRC Lo
    txBuf[7] = static_cast<uint8_t>((txCrc >> 8) & 0xFF); // CRC Hi

    serial_.write(txBuf, sizeof(txBuf));
    serial_.flush();

    // 3. Прийом із sliding-window пошуком валідного CRC-фрейму повз TX-ехо/глітчі
    constexpr size_t MAX_RX_LEN = 240;
    uint8_t rxBuf[MAX_RX_LEN];
    size_t rxLen = 0;
    size_t frameOffset = 0;
    bool isException = false;
    bool found = false;

    const uint32_t startMs = millis();
    while ((millis() - startMs) < timeoutMs)
    {
        bool gotBytes = false;
        while (serial_.available() && rxLen < MAX_RX_LEN)
        {
            rxBuf[rxLen++] = static_cast<uint8_t>(serial_.read());
            gotBytes = true;
        }

        if (gotBytes && rxLen >= 5)
        {
            if (findValidFrame(rxBuf, rxLen, slaveId, count, frameOffset, isException))
            {
                found = true;
                break;
            }
        }

        if (rxLen >= MAX_RX_LEN)
        {
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }

    if (found)
    {
        if (outRxHex && outRxHexSize > 0)
        {
            if (frameOffset > 0)
            {
                const int written = snprintf(outRxHex, outRxHexSize, "(+%ue) ",
                                             static_cast<unsigned>(frameOffset));
                if (written > 0 && static_cast<size_t>(written) < outRxHexSize)
                {
                    formatHexPreview(rxBuf + frameOffset, rxLen - frameOffset,
                                     outRxHex + written, outRxHexSize - static_cast<size_t>(written));
                }
            }
            else
            {
                formatHexPreview(rxBuf, rxLen, outRxHex, outRxHexSize);
            }
        }

        if (isException)
        {
            if (outException)
                *outException = rxBuf[frameOffset + 2];
            return ModbusError::Exception;
        }

        for (uint16_t i = 0; i < count; ++i)
        {
            outRegs[i] = (static_cast<uint16_t>(rxBuf[frameOffset + 3 + i * 2]) << 8) |
                         static_cast<uint16_t>(rxBuf[frameOffset + 4 + i * 2]);
        }
        return ModbusError::Ok;
    }

    // Діагностика помилки, якщо валідного фрейму так і не дочекалися
    formatHexPreview(rxBuf, rxLen, outRxHex, outRxHexSize);

    if (rxLen == 0)
    {
        return ModbusError::Timeout;
    }
    if (rxLen < 5)
    {
        return ModbusError::FrameTooShort;
    }

    for (size_t i = 0; i + 2 <= rxLen; ++i)
    {
        if (rxBuf[i] == slaveId && (rxBuf[i + 1] == 0x03 || rxBuf[i + 1] == (0x03 | 0x80)))
        {
            return ModbusError::CrcMismatch;
        }
    }

    return ModbusError::SlaveMismatch;
}