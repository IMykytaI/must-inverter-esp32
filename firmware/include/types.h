#pragma once
#include <Arduino.h>

enum class ModbusError : uint8_t {
    Ok = 0,
    Timeout,
    FrameTooShort,
    SlaveMismatch,
    FunctionMismatch,
    CrcMismatch,
    Exception,
    InvalidArg
};

inline const char* modbusErrorToStr(ModbusError err) {
    switch (err) {
        case ModbusError::Ok:               return "OK";
        case ModbusError::Timeout:          return "Timeout (no reply)";
        case ModbusError::FrameTooShort:    return "Frame too short";
        case ModbusError::SlaveMismatch:    return "Slave ID mismatch";
        case ModbusError::FunctionMismatch: return "Function mismatch";
        case ModbusError::CrcMismatch:      return "CRC mismatch";
        case ModbusError::Exception:        return "Modbus exception";
        case ModbusError::InvalidArg:       return "Invalid arg";
        default:                            return "Unknown";
    }
}

inline const char* workStateToStr(uint16_t state) {
    switch (state) {
        case 0: return "PowerOn";
        case 1: return "SelfTest";
        case 2: return "OffGrid (Battery)";
        case 3: return "Grid-Tie";
        case 4: return "ByPass (Grid)";
        case 5: return "Stop";
        case 6: return "Grid Charging";
        default: return "Unknown";
    }
}

struct InverterTelemetry {
    bool valid = false;
    uint32_t lastSuccessMs = 0;

    // Блок 25201..25235 (35 регістрів)
    uint16_t workState = 0;
    float batteryVoltage = 0.0f;    // 25205 (x0.1 V)
    float inverterVoltage = 0.0f;   // 25206 (x0.1 V)
    float gridVoltage = 0.0f;       // 25207 (x0.1 V)
    float busVoltage = 0.0f;        // 25208 (x0.1 V)
    float inverterCurrent = 0.0f;   // 25210 (x0.1 A)
    float gridCurrent = 0.0f;       // 25211 (x0.1 A)
    int16_t inverterPowerW = 0;     // 25213 (signed W)
    int16_t gridPowerW = 0;         // 25214 (signed W)
    int16_t loadPowerW = 0;         // 25215 (signed W)
    uint16_t loadPercent = 0;       // 25216 (%)
    int16_t acRadiatorTempC = 0;    // 25233 (C)
    int16_t transformerTempC = 0;   // 25234 (C)
    int16_t dcRadiatorTempC = 0;    // 25235 (C)

    // Блок 25273..25274 (2 регістри)
    int16_t batteryPowerW = 0;      // 25273 (signed W)
    int16_t batteryCurrentRaw = 0;  // 25274 (signed, перевір масштаб по LCD!)

    // Діагностика
    uint32_t okCount = 0;
    uint32_t errCount = 0;
    ModbusError lastError = ModbusError::Timeout;
    uint8_t lastExceptionCode = 0;
    char lastRxHex[64] = {0};

    // Сирі регістри для вкладки Raw Debug
    static constexpr uint16_t MAIN_START  = 25201;
    static constexpr uint16_t MAIN_COUNT  = 35;
    static constexpr uint16_t BATT_START  = 25273;
    static constexpr uint16_t BATT_COUNT  = 2;     // 25273..25274
    static constexpr uint16_t BMS_START   = 113;
    static constexpr uint16_t BMS_COUNT   = 2;     // 113 (SOC %), 114 (SOH %)
    static constexpr uint16_t CHG_START   = 15209;
    static constexpr uint16_t CHG_COUNT   = 2;     // 15209 (Radiator), 15210 (External)
    static constexpr uint16_t FAULT_START = 25261;
    static constexpr uint16_t FAULT_COUNT = 6;     // 25261..25263 Error, 25265..25266 Warning

    uint16_t rawMain[MAIN_COUNT]   = {0};
    uint16_t rawBatt[BATT_COUNT]   = {0};
    uint16_t rawBms[BMS_COUNT]     = {0};
    uint16_t rawChg[CHG_COUNT]     = {0};
    uint16_t rawFault[FAULT_COUNT] = {0};

    bool     bmsValid         = false;
    int16_t  bmsSoc           = -1;    // 0..100 %, -1 = немає даних
    int16_t  bmsSoh           = -1;    // 0..100 %, -1 = немає даних
    uint32_t lastBmsSuccessMs = 0;

    bool     chgTempValid     = false;
    int16_t  chgRadiatorTempC = 0;     // 15209
    int16_t  chgExternalTempC = 0;     // 15210

    bool     faultValid       = false;
    uint16_t errorMask[3]     = {0};   // 25261..25263
    uint16_t warningMask[2]   = {0};   // 25265..25266
};