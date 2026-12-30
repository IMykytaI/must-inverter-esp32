#pragma once
#include <Arduino.h>
#include <HardwareSerial.h>
#include "types.h"

class ModbusRtuClient
{
public:
    explicit ModbusRtuClient(HardwareSerial &serial);

    void begin(uint32_t baud, int rxPin, int txPin);
    void setBaudRate(uint32_t baud);
    uint32_t getBaudRate() const { return baud_; }

    ModbusError readHoldingRegisters(uint8_t slaveId,
                                     uint16_t startAddr,
                                     uint16_t count,
                                     uint16_t *outRegs,
                                     uint32_t timeoutMs,
                                     uint8_t *outException = nullptr,
                                     char *outRxHex = nullptr,
                                     size_t outRxHexSize = 0);

    static uint16_t calcCrc16(const uint8_t *data, size_t len);

private:
    HardwareSerial &serial_;
    int rxPin_ = -1;
    int txPin_ = -1;
    uint32_t baud_ = 0;

    static bool findValidFrame(const uint8_t *buf,
                               size_t len,
                               uint8_t slaveId,
                               uint16_t count,
                               size_t &outOffset,
                               bool &outIsException);

    static void formatHexPreview(const uint8_t *data, size_t len, char *dst, size_t dstSize);
};