
#include "wbus.h"

// =====================================================
// CONFIGURATION
// =====================================================

#define WBUS_BAUDRATE 2400
#define WBUS_PACKET_TIMEOUT 30

// =====================================================
// STATE
// =====================================================

static HardwareSerial *wbusSerial = nullptr;

static uint8_t rxBuffer[260];
static uint16_t rxIndex = 0;
static unsigned long lastByteTime = 0;

static bool packetReceived = false;
static bool lastPacketValid = false;

static String lastPacket = "";

static uint8_t lastPacketData[260];
static uint16_t lastPacketLength = 0;

static uint8_t lastValidPacketData[260];
static uint16_t lastValidPacketLength = 0;

static uint32_t totalBytesReceived = 0;

static unsigned long lastStatusRequest = 0;
static unsigned long lastCommandTime = 0;

// =====================================================
// CHECKSUM
// =====================================================

static uint8_t calculateChecksum(const uint8_t *data, uint16_t length)
{
    uint8_t checksum = 0;

    for (uint16_t i = 0; i < length; i++)
        checksum ^= data[i];

    return checksum;
}

// =====================================================
// PACKET VALIDATION
// =====================================================

static bool validatePacket(const uint8_t *data, uint16_t length)
{
    if (length < 4)
        return false;

    if (data[0] != 0xF4 && data[0] != 0x4F)
        return false;

    if (data[1] + 2 != length)
        return false;

    return calculateChecksum(data, length - 1) == data[length - 1];
}

// =====================================================
// TRANSMIT
// =====================================================

static bool sendPacket(uint8_t command, const uint8_t *payload, uint8_t payloadLength)
{
    if (wbusSerial == nullptr)
        return false;

    uint8_t packet[32];

    if (payloadLength > 28)
        return false;

    packet[0] = 0xF4;
    packet[1] = payloadLength + 2;
    packet[2] = command;

    for (uint8_t i = 0; i < payloadLength; i++)
        packet[3 + i] = payload[i];

    packet[3 + payloadLength] =
        calculateChecksum(packet, 3 + payloadLength);

    uint8_t totalLength = payloadLength + 4;

    Serial.print("[WBUS TX] ");

    for (uint8_t i = 0; i < totalLength; i++)
    {
        Serial.printf("%02X ", packet[i]);
    }

    Serial.println();

    wbusSerial->write(packet, totalLength);
    wbusSerial->flush();

    lastCommandTime = millis();

    return true;
}

// =====================================================
// COMMANDS
// =====================================================

bool wbusStart(uint8_t minutes)
{
    if (minutes < 1)
        minutes = 1;

    if (minutes > 255)
        minutes = 255;

    Serial.printf("[WBUS] START %u minutes\n", minutes);

    return sendPacket(0x21, &minutes, 1);
}

bool wbusStop()
{
    Serial.println("[WBUS] STOP");

    return sendPacket(0x10, nullptr, 0);
}

bool wbusRequestStatus()
{
    uint8_t index = 0x07;

    Serial.println("[WBUS] Request operating status");

    lastStatusRequest = millis();

    return sendPacket(0x50, &index, 1);
}

bool wbusKeepAlive()
{
    Serial.println("[WBUS] Keep alive");

    return sendPacket(0x44, nullptr, 0);
}

// =====================================================
// PACKET PRINTING
// =====================================================

static void printPacket()
{
    if (rxIndex == 0)
        return;

    String hexString = "";

    for (uint16_t i = 0; i < rxIndex; i++)
    {
        if (rxBuffer[i] < 0x10)
            hexString += "0";

        hexString += String(rxBuffer[i], HEX);

        if (i < rxIndex - 1)
            hexString += " ";
    }

    hexString.toUpperCase();

    lastPacket = hexString;
    lastPacketLength = rxIndex;

    memcpy(lastPacketData, rxBuffer, rxIndex);

    packetReceived = true;

    Serial.print("[WBUS RX] ");
    Serial.println(hexString);

    if (lastPacketValid)
    {
        lastValidPacketLength = rxIndex;

        memcpy(
            lastValidPacketData,
            rxBuffer,
            rxIndex);

        Serial.println("[WBUS] Valid packet");

        if (rxIndex >= 3)
        {
            Serial.printf(
                "[WBUS] Response command: 0x%02X\n",
                rxBuffer[2]);
        }
    }
    else
    {
        Serial.println("[WBUS] Invalid packet");
    }

    rxIndex = 0;
}

// =====================================================
// INITIALIZATION
// =====================================================

void wbusInit(HardwareSerial &serial, int rxPin, int txPin)
{
    wbusSerial = &serial;

    wbusSerial->begin(
        WBUS_BAUDRATE,
        SERIAL_8E1,
        rxPin,
        txPin);

    rxIndex = 0;

    packetReceived = false;
    lastPacketValid = false;

    lastPacket = "";
    lastPacketLength = 0;
    lastValidPacketLength = 0;

    totalBytesReceived = 0;

    Serial.println();
    Serial.println("================================");
    Serial.println("Webasto W-Bus initialized");
    Serial.println("Baudrate: 2400");
    Serial.println("Format: 8E1");
    Serial.printf("RX: GPIO%d\n", rxPin);
    Serial.printf("TX: GPIO%d\n", txPin);
    Serial.println("================================");
}

// =====================================================
// RECEIVE PROCESSING
// =====================================================

void wbusProcess()
{
    if (wbusSerial == nullptr)
        return;

    while (wbusSerial->available() > 0)
    {
        int incoming = wbusSerial->read();

        if (incoming < 0)
            break;

        uint8_t b = (uint8_t)incoming;

        totalBytesReceived++;

        // Header detection
        if (rxIndex == 0)
        {
            if (b != 0xF4 && b != 0x4F)
                continue;

            rxBuffer[rxIndex++] = b;
            lastByteTime = millis();

            continue;
        }

        // Buffer protection
        if (rxIndex >= sizeof(rxBuffer))
        {
            rxIndex = 0;
            continue;
        }

        rxBuffer[rxIndex++] = b;
        lastByteTime = millis();

        // Length validation
        if (rxIndex == 2)
        {
            uint16_t expectedLength = rxBuffer[1] + 2;

            if (expectedLength < 4 ||
                expectedLength > sizeof(rxBuffer))
            {
                rxIndex = 0;
                continue;
            }
        }

        // Complete packet
        if (rxIndex >= 2)
        {
            uint16_t expectedLength = rxBuffer[1] + 2;

            if (rxIndex == expectedLength)
            {
                lastPacketValid = validatePacket(
                    rxBuffer,
                    rxIndex);

                printPacket();
            }
        }
    }

    // Timeout
    if (rxIndex > 0 &&
        millis() - lastByteTime >= WBUS_PACKET_TIMEOUT)
    {
        Serial.println("[WBUS] Packet timeout");
        rxIndex = 0;
    }
}

// =====================================================
// PACKET ACCESS
// =====================================================

bool wbusHasReceivedPacket()
{
    return packetReceived;
}

String wbusGetLastPacket()
{
    return lastPacket;
}

const uint8_t *wbusGetLastPacketData()
{
    return lastPacketData;
}

uint16_t wbusGetLastPacketLength()
{
    return lastPacketLength;
}

bool wbusIsLastPacketValid()
{
    return lastPacketValid;
}

const uint8_t *wbusGetLastValidPacketData()
{
    return lastValidPacketData;
}

uint16_t wbusGetLastValidPacketLength()
{
    return lastValidPacketLength;
}

// =====================================================
// STATUS
// =====================================================

String wbusGetStatus()
{
    String status = "Webasto W-Bus\n";

    status += "Bytes received: ";
    status += String(totalBytesReceived);
    status += "\n";

    if (packetReceived)
    {
        status += "Last packet: ";
        status += lastPacket;
        status += "\n";

        status += "Packet valid: ";
        status += lastPacketValid ? "YES" : "NO";
        status += "\n";
    }
    else
    {
        status += "No packet received\n";
    }

    return status;
}

// =====================================================
// LEGACY FUNCTIONS
// =====================================================

void wbusTestTransmit()
{
    // Disabled
}

void wbusPrintTrackedPackets()
{
    // Disabled
}

void wbusPrintHistory()
{
    // Disabled
}
