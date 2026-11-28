#include "wbus.h"

// =====================================================
// W-BUS CONFIGURATION
// =====================================================

#define WBUS_BAUDRATE 2400
#define WBUS_PACKET_TIMEOUT 30

// =====================================================
// INTERNAL STATE
// =====================================================

static HardwareSerial* wbusSerial = nullptr;

static uint8_t rxBuffer[260];
static uint16_t rxIndex = 0;

static unsigned long lastByteTime = 0;

static bool packetReceived = false;
static String lastPacket = "";

// =====================================================
// INITIALIZATION
// =====================================================

void wbusInit(HardwareSerial& serial, int rxPin, int txPin)
{
    wbusSerial = &serial;

    wbusSerial->begin(
        WBUS_BAUDRATE,
        SERIAL_8E1,
        rxPin,
        txPin
    );

    rxIndex = 0;
    lastByteTime = 0;
    packetReceived = false;
    lastPacket = "";

    Serial.println("W-Bus UART initialized.");
    Serial.println("Baudrate: 2400");
    Serial.println("Format: 8E1");
    Serial.println("Passive raw receiver enabled.");
}

// =====================================================
// PACKET OUTPUT
// =====================================================

static void printPacket()
{
    if (rxIndex == 0)
        return;

    Serial.print("W-Bus frame candidate: ");

    String hexString = "";

    for (uint16_t i = 0; i < rxIndex; i++)
    {
        if (rxBuffer[i] < 16)
            hexString += "0";

        hexString += String(rxBuffer[i], HEX);

        if (i < rxIndex - 1)
            hexString += " ";
    }

    hexString.toUpperCase();

    Serial.println(hexString);

    lastPacket = hexString;
    packetReceived = true;

    rxIndex = 0;
}

// =====================================================
// RECEIVE PROCESSING
// =====================================================

void wbusProcess()
{
    if (wbusSerial == nullptr)
        return;

    while (wbusSerial->available())
    {
        uint8_t b = wbusSerial->read();

        if (rxIndex < sizeof(rxBuffer))
        {
            rxBuffer[rxIndex++] = b;
        }
        else
        {
            Serial.println("W-Bus RX buffer overflow.");
            rxIndex = 0;
        }

        lastByteTime = millis();
    }

    // Print candidate after an inter-byte timeout
    if (rxIndex > 0 &&
        millis() - lastByteTime >= WBUS_PACKET_TIMEOUT)
    {
        printPacket();
    }
}

// =====================================================
// STATUS
// =====================================================

bool wbusHasReceivedPacket()
{
    return packetReceived;
}

String wbusGetLastPacket()
{
    return lastPacket;
}

String wbusGetStatus()
{
    if (packetReceived)
        return "Received frame candidate: " + lastPacket;

    return "No frame received.";
}


void wbusTestTransmit()
{
    if (wbusSerial == nullptr) return;

    static unsigned long lastTest = 0;
    static unsigned long counter = 0;

    if (millis() - lastTest >= 1000)
    {
        lastTest = millis();
        counter++;

        uint8_t pattern[64];

        for (int i = 0; i < sizeof(pattern); i++)
        {
            pattern[i] = 0x55;
        }

        Serial.print("[WBUS TX #");
        Serial.print(counter);
        Serial.println("] Sending 64 bytes of 0x55");

        wbusSerial->write(pattern, sizeof(pattern));
        wbusSerial->flush();
    }
}