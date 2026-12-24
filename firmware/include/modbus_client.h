#pragma once
#include <Arduino.h>
#include <HardwareSerial.h>
#include "types.h"

class ModbusRtuClient {
public:
    explicit ModbusRtuClient(HardwareSerial& serial);

    void begin(uint32_t baud, int rxPin, int txPin);

    ModbusError readHoldingRegisters(uint8_t slaveId,
                                     uint16_t startAddr,
                                     uint16_t count,
                                     uint16_t* outRegs,
                                     uint32_t timeoutMs,
                                     uint8_t* outException = nullptr,
                                     char* outRxHex = nullptr,
                                     size_t outRxHexSize = 0);

    static uint16_t calcCrc16(const uint8_t* data, size_t len);

private:
    HardwareSerial& serial_;
    static void formatHexPreview(const uint8_t* data, size_t len, char* dst, size_t dstSize);
};