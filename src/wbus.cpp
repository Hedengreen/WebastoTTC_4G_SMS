#include "wbus.h"

// W-Bus implementation adapted to the transaction handling used by WTTC.
// ESP32 UART: 2400 baud, 8E1. The single-wire bus echoes transmitted bytes.

static constexpr uint32_t WBUS_BAUDRATE = 2400;
static constexpr uint32_t WBUS_ECHO_TIMEOUT_MS = 250;
static constexpr uint32_t WBUS_RESPONSE_TIMEOUT_MS = 700;
static constexpr uint32_t WBUS_BREAK_AFTER_MS = 10000;
static constexpr uint32_t WBUS_KEEPALIVE_INTERVAL_MS = 5000;

static HardwareSerial *bus = nullptr;
static int txPin = -1;
static int rxPinConfigured = -1;
static uint32_t lastComm = 0;
static uint32_t lastKeepAlive = 0;
static bool heaterSessionActive = false;
static bool keepAlivePending = false;
static String lastPacket;
static String lastStatus = "No W-Bus response yet";
static bool lastResponseValid = false;
static uint32_t totalBytesReceived = 0;

static uint8_t xorBytes(const uint8_t *data, size_t length)
{
    uint8_t value = 0;
    for (size_t i = 0; i < length; ++i) value ^= data[i];
    return value;
}

static String toHex(const uint8_t *data, size_t length)
{
    String result;
    char byteText[4];
    for (size_t i = 0; i < length; ++i)
    {
        snprintf(byteText, sizeof(byteText), "%02X", data[i]);
        if (i) result += ' ';
        result += byteText;
    }
    return result;
}

static void wakeBusIfNeeded()
{
    if (!bus || txPin < 0 || millis() - lastComm <= WBUS_BREAK_AFTER_MS) return;

    Serial.println("[WBUS] Bus wake-up break (50 ms LOW, 50 ms HIGH)");
    bus->end();
    pinMode(txPin, OUTPUT);
    digitalWrite(txPin, LOW);
    delay(50);
    digitalWrite(txPin, HIGH);
    delay(50);
    bus->begin(WBUS_BAUDRATE, SERIAL_8E1, rxPinConfigured, txPin);
}

// Sends one request, discards the local echo, then validates the heater reply.
// A valid reply is: 4F LL (CMD|80) DATA... XOR.
static bool transact(uint8_t command, const uint8_t *payload, uint8_t payloadLength,
                     uint8_t *responseData, uint8_t &responseLength)
{
    responseLength = 0;
    lastResponseValid = false;
    if (!bus || payloadLength > 28 || (payloadLength && !payload)) return false;

    wakeBusIfNeeded();

    uint8_t frame[40];
    frame[0] = 0xF4;
    frame[1] = payloadLength + 2;
    frame[2] = command;
    for (uint8_t i = 0; i < payloadLength; ++i) frame[3 + i] = payload[i];
    const uint8_t frameLength = payloadLength + 4;
    frame[frameLength - 1] = xorBytes(frame, frameLength - 1);

    while (bus->available()) { bus->read(); ++totalBytesReceived; }

    Serial.print("[WBUS TX] ");
    Serial.println(toHex(frame, frameLength));
    bus->write(frame, frameLength);
    bus->flush();

    // Every transmitted byte is echoed on the single-wire bus. Drain that echo.
    uint8_t echoCount = 0;
    uint32_t started = millis();
    while (echoCount < frameLength && millis() - started < WBUS_ECHO_TIMEOUT_MS)
    {
        if (bus->available()) { bus->read(); ++echoCount; ++totalBytesReceived; }
        else delay(1);
    }
    if (echoCount != frameLength)
    {
        Serial.printf("[WBUS] Incomplete local echo: %u/%u bytes\n", echoCount, frameLength);
    }

    // Wait for a response frame beginning with 0x4F. Ignore unrelated bytes.
    uint8_t reply[64];
    uint8_t replyLength = 0;
    int expectedLength = -1;
    started = millis();
    while (millis() - started < WBUS_RESPONSE_TIMEOUT_MS)
    {
        if (!bus->available()) { delay(1); continue; }
        const uint8_t value = (uint8_t)bus->read();
        ++totalBytesReceived;
        if (replyLength == 0 && value != 0x4F) continue;
        if (replyLength >= sizeof(reply)) break;
        reply[replyLength++] = value;
        if (replyLength == 2)
        {
            expectedLength = reply[1] + 2;
            if (expectedLength < 4 || expectedLength > (int)sizeof(reply)) break;
        }
        if (expectedLength > 0 && replyLength >= expectedLength) break;
    }

    lastComm = millis();
    lastPacket = replyLength ? toHex(reply, replyLength) : "(no heater response)";
    Serial.print("[WBUS RX] ");
    Serial.println(lastPacket);

    if (replyLength < 4 || expectedLength != replyLength ||
        reply[0] != 0x4F || reply[2] != (uint8_t)(command | 0x80) ||
        xorBytes(reply, replyLength - 1) != reply[replyLength - 1])
    {
        lastStatus = "No valid response for command 0x" + String(command, HEX);
        Serial.println("[WBUS] Response missing, incomplete, wrong command or bad checksum");
        return false;
    }

    responseLength = reply[1] - 2; // data bytes only
    if (responseLength && responseData) memcpy(responseData, reply + 3, responseLength);
    lastResponseValid = true;
    lastStatus = "Valid response: " + lastPacket;
    Serial.printf("[WBUS] Valid ACK for command 0x%02X, data bytes: %u\n", command, responseLength);
    return true;
}

void wbusInit(HardwareSerial &serial, int rxPin, int txPinArg)
{
    bus = &serial;
    txPin = txPinArg;
    rxPinConfigured = rxPin;
    bus->begin(WBUS_BAUDRATE, SERIAL_8E1, rxPin, txPin);
    lastComm = 0;
    lastKeepAlive = 0;
    heaterSessionActive = false;
    keepAlivePending = false;
    lastPacket = "";
    lastStatus = "W-Bus initialized; waiting for command";
    Serial.println("[WBUS] Initialized: 2400 baud, 8E1");
    Serial.printf("[WBUS] RX GPIO%d, TX GPIO%d\n", rxPin, txPin);
}

bool wbusStart(uint8_t minutes)
{
    if (minutes < 1) minutes = 1;
    Serial.printf("[WBUS] START %u minutes\n", minutes);
    uint8_t reply[32], replyLength = 0;
    for (uint8_t attempt = 1; attempt <= 3; ++attempt)
    {
        Serial.printf("[WBUS] START attempt %u/3\n", attempt);
        if (transact(0x21, &minutes, 1, reply, replyLength))
        {
            heaterSessionActive = true;
            keepAlivePending = true;
            lastKeepAlive = millis();
            return true;
        }
        if (attempt < 3) delay(300);
    }
    heaterSessionActive = false;
    keepAlivePending = false;
    return false;
}

bool wbusStop()
{
    Serial.println("[WBUS] STOP");
    uint8_t reply[32], replyLength = 0;
    bool ok = false;
    for (uint8_t attempt = 1; attempt <= 3 && !ok; ++attempt)
    {
        ok = transact(0x10, nullptr, 0, reply, replyLength);
        if (!ok && attempt < 3) delay(300);
    }
    if (ok)
    {
        heaterSessionActive = false;
        keepAlivePending = false;
    }
    return ok;
}

bool wbusRequestStatus()
{
    // Retain the existing project's operating-state register request.
    const uint8_t index = 0x07;
    uint8_t reply[32], replyLength = 0;
    Serial.println("[WBUS] Request operating status (0x50, index 0x07)");
    return transact(0x50, &index, 1, reply, replyLength);
}

bool wbusKeepAlive()
{
    // WTTC protocol: 0x44 with data bytes 0x21, 0x00.
    const uint8_t data[2] = {0x21, 0x00};
    uint8_t reply[32], replyLength = 0;
    const bool ok = transact(0x44, data, sizeof(data), reply, replyLength);
    if (ok && replyLength >= 1 && reply[0] == 0x01)
    {
        Serial.println("[WBUS] Heater reports it no longer has the ON command");
        heaterSessionActive = false;
        keepAlivePending = false;
    }
    return ok;
}

void wbusProcess()
{
    if (!bus || !heaterSessionActive || !keepAlivePending) return;
    if (millis() - lastKeepAlive < WBUS_KEEPALIVE_INTERVAL_MS) return;

    lastKeepAlive = millis();
    Serial.println("[WBUS] Periodic keep-alive");
    if (!wbusKeepAlive())
        Serial.println("[WBUS] Keep-alive was not acknowledged");
}

bool wbusHasReceivedPacket() { return lastPacket.length() > 0; }
String wbusGetLastPacket() { return lastPacket; }
const uint8_t *wbusGetLastPacketData() { return nullptr; }
uint16_t wbusGetLastPacketLength() { return 0; }
bool wbusIsLastPacketValid() { return lastResponseValid; }
const uint8_t *wbusGetLastValidPacketData() { return nullptr; }
uint16_t wbusGetLastValidPacketLength() { return 0; }

String wbusGetStatus()
{
    String status = "Webasto W-Bus\n";
    status += "Bytes received: " + String(totalBytesReceived) + "\n";
    status += "Last response: " + (lastPacket.length() ? lastPacket : String("none")) + "\n";
    status += "Response valid: ";
    status += lastResponseValid ? "YES\n" : "NO\n";
    status += "Heater session: ";
    status += heaterSessionActive ? "active\n" : "inactive\n";
    status += lastStatus;
    return status;
}

void wbusTestTransmit() { Serial.println("[WBUS] Test transmit disabled"); }
void wbusPrintTrackedPackets() {}
void wbusPrintHistory() {}
