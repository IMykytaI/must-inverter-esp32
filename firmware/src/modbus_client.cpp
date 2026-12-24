#include "modbus_client.h"

ModbusRtuClient::ModbusRtuClient(HardwareSerial& serial) : serial_(serial) {}

void ModbusRtuClient::begin(uint32_t baud, int rxPin, int txPin) {
    serial_.setRxBufferSize(256);
    serial_.begin(baud, SERIAL_8N1, rxPin, txPin);
}

uint16_t ModbusRtuClient::calcCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; ++bit) {
            if (crc & 0x0001) {
                crc = (crc >> 1) ^ 0xA001;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

void ModbusRtuClient::formatHexPreview(const uint8_t* data, size_t len, char* dst, size_t dstSize) {
    if (!dst || dstSize == 0) return;
    dst[0] = '\0';
    size_t pos = 0;
    size_t maxBytes = (len > 16) ? 16 : len;
    for (size_t i = 0; i < maxBytes && (pos + 3) < dstSize; ++i) {
        pos += snprintf(dst + pos, dstSize - pos, "%02X ", data[i]);
    }
    if (len > maxBytes && (pos + 3) < dstSize) {
        snprintf(dst + pos, dstSize - pos, "...");
    }
}

ModbusError ModbusRtuClient::readHoldingRegisters(uint8_t slaveId,
                                                  uint16_t startAddr,
                                                  uint16_t count,
                                                  uint16_t* outRegs,
                                                  uint32_t timeoutMs,
                                                  uint8_t* outException,
                                                  char* outRxHex,
                                                  size_t outRxHexSize) {
    if (!outRegs || count == 0 || count > 64) {
        return ModbusError::InvalidArg;
    }

    // 1. Очистити залишки сміття в RX буфері
    while (serial_.available()) {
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
    serial_.flush(); // Чекаємо завершення фізичної передачі байтів

    // 3. Прийом відповіді з контролем таймауту та паузи між фреймами
    constexpr size_t MAX_RX_LEN = 160;
    uint8_t rxBuf[MAX_RX_LEN];
    const size_t expectedLen = 5 + (count * 2);
    size_t rxLen = 0;

    const uint32_t startMs = millis();
    uint32_t lastByteMs = startMs;

    while ((millis() - startMs) < timeoutMs) {
        while (serial_.available() && rxLen < MAX_RX_LEN) {
            rxBuf[rxLen++] = static_cast<uint8_t>(serial_.read());
            lastByteMs = millis();
            if (rxLen >= expectedLen) break;
        }
        if (rxLen >= expectedLen) break;
        // Якщо вже почали приймати і лінія замовкла > 20 мс — фрейм завершився
        if (rxLen > 0 && (millis() - lastByteMs) > 20) break;

        vTaskDelay(pdMS_TO_TICKS(2));
    }

    formatHexPreview(rxBuf, rxLen, outRxHex, outRxHexSize);

    if (rxLen == 0) {
        return ModbusError::Timeout;
    }
    if (rxLen < 5) {
        return ModbusError::FrameTooShort;
    }
    if (rxBuf[0] != slaveId) {
        return ModbusError::SlaveMismatch;
    }

    // Перевірка CRC прийнятого кадру
    const uint16_t rxCrc = static_cast<uint16_t>(rxBuf[rxLen - 2]) |
                           (static_cast<uint16_t>(rxBuf[rxLen - 1]) << 8);
    if (rxCrc != calcCrc16(rxBuf, rxLen - 2)) {
        return ModbusError::CrcMismatch;
    }

    // Обробка Modbus Exception (функція | 0x80)
    if (rxBuf[1] == (0x03 | 0x80)) {
        if (outException) *outException = rxBuf[2];
        return ModbusError::Exception;
    }

    if (rxBuf[1] != 0x03) {
        return ModbusError::FunctionMismatch;
    }
    if (rxLen != expectedLen || rxBuf[2] != (count * 2)) {
        return ModbusError::FrameTooShort;
    }

    for (uint16_t i = 0; i < count; ++i) {
        outRegs[i] = (static_cast<uint16_t>(rxBuf[3 + i * 2]) << 8) |
                      static_cast<uint16_t>(rxBuf[4 + i * 2]);
    }

    return ModbusError::Ok;
}