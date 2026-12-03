
#include "sms.h"
#include "secrets.h"
#include "wbus.h"

#include <Arduino.h>

// =====================================================
// SHARED MODEM INTERFACE
// =====================================================

extern HardwareSerial SerialAT;
extern String sendATCommand(const String &command, unsigned long timeout);

// =====================================================
// SMS SENDING
// =====================================================

static bool sendSMS(String number, String message)
{
    Serial.println("Sending SMS to: " + number);

    while (SerialAT.available())
        SerialAT.read();

    SerialAT.print("AT+CMGS=\"");
    SerialAT.print(number);
    SerialAT.println("\"");

    String response = "";
    unsigned long start = millis();

    while (millis() - start < 5000)
    {
        while (SerialAT.available())
        {
            char c = SerialAT.read();
            response += c;

            if (c == '>')
            {
                SerialAT.print(message);
                SerialAT.write(26);

                String result = sendATCommand("", 15000);

                Serial.println(result);

                return result.indexOf("+CMGS:") >= 0;
            }
        }

        delay(10);
    }

    Serial.println("SMS prompt timeout.");
    Serial.println(response);

    return false;
}

// =====================================================
// AUTHORIZATION
// =====================================================

static bool isAuthorizedNumber(String number)
{
    number.trim();

    for (int i = 0; i < AUTHORIZED_NUMBER_COUNT; i++)
    {
        if (number == AUTHORIZED_NUMBERS[i])
            return true;
    }

    return false;
}

// =====================================================
// STATUS REQUEST
// =====================================================

static String requestHeaterStatus()
{
    Serial.println("[SMS] Requesting heater status");

    wbusRequestStatus();

    unsigned long start = millis();

    // Allow time for the heater response
    while (millis() - start < 2500)
    {
        wbusProcess();
        delay(10);
    }

    String status = wbusGetStatus();

    if (wbusHasReceivedPacket())
    {
        status += "\nLast W-Bus packet:\n";
        status += wbusGetLastPacket();
    }
    else
    {
        status += "\nNo W-Bus packet received.";
    }

    return status;
}

// =====================================================
// SMS COMMAND PROCESSING
// =====================================================

static void processSMS(String sender, String message)
{
    sender.trim();
    message.trim();
    message.toUpperCase();

    Serial.println();
    Serial.println("SMS received");
    Serial.println("Sender: " + sender);
    Serial.println("Message: " + message);

    // -------------------------------------------------
    // AUTHORIZATION
    // -------------------------------------------------

    if (!isAuthorizedNumber(sender))
    {
        Serial.println("Unauthorized sender.");
        return;
    }

    Serial.println("Authorized sender.");

    // -------------------------------------------------
    // START
    // -------------------------------------------------

    if (message == "START")
    {
        bool ok = wbusStart(30);
        sendSMS(sender, ok
            ? "Webasto accepted START. Runtime: 30 minutes."
            : "START failed: no valid response from Webasto. Check W-Bus and heater state.");
        return;
    }

    if (message.startsWith("START "))
    {
        String value = message.substring(6);
        value.trim();

        int minutes = value.toInt();

        if (minutes < 1 || minutes > 255)
        {
            sendSMS(
                sender,
                "Invalid time.\nUse START 1-255.");

            return;
        }

        bool ok = wbusStart((uint8_t)minutes);
        sendSMS(sender, ok
            ? "Webasto accepted START. Runtime: " + String(minutes) + " minutes."
            : "START failed: no valid response from Webasto. Check W-Bus and heater state.");

        return;
    }

    // -------------------------------------------------
    // STOP
    // -------------------------------------------------

    if (message == "STOP")
    {
        bool ok = wbusStop();
        sendSMS(sender, ok
            ? "Webasto acknowledged STOP."
            : "STOP sent, but no valid response from Webasto.");

        return;
    }

    // -------------------------------------------------
    // STATUS
    // -------------------------------------------------

    if (message == "STATUS")
    {
        String status = requestHeaterStatus();

        sendSMS(sender, status);

        return;
    }

    // -------------------------------------------------
    // HELP
    // -------------------------------------------------

    if (message == "HELP")
    {
        sendSMS(
            sender,
            "Webasto commands:\n"
            "START - 30 min\n"
            "START 30 - 30 min\n"
            "START 60 - 60 min\n"
            "START X - X min\n"
            "STOP - stop heater\n"
            "STATUS - heater status\n"
            "HELP - commands");

        return;
    }

    // -------------------------------------------------
    // INVALID COMMAND
    // -------------------------------------------------

    sendSMS(sender, "Invalid command.\nSend HELP.");

    Serial.println("Invalid command.");
}

// =====================================================
// SMS INITIALIZATION
// =====================================================

void smsInit()
{
    Serial.println("Initializing SMS...");

    Serial.println(sendATCommand("AT+CMGF=1", 3000));

    Serial.println(
        sendATCommand("AT+CNMI=2,1,0,0,0", 3000));

    Serial.println("SMS module initialized.");
}

// =====================================================
// SMS READING
// =====================================================

void smsCheck()
{
    String response = sendATCommand(
        "AT+CMGL=\"REC UNREAD\"",
        5000);

    if (response.length() == 0)
        return;

    Serial.println("SMS list:");
    Serial.println(response);

    int position = 0;

    while (true)
    {
        int headerStart = response.indexOf("+CMGL:", position);

        if (headerStart < 0)
            break;

        int headerEnd = response.indexOf('\n', headerStart);

        if (headerEnd < 0)
            break;

        String header = response.substring(headerStart, headerEnd);
        header.trim();

        // -------------------------------------------------
        // SMS INDEX
        // -------------------------------------------------

        int colon = header.indexOf(':');
        int comma = header.indexOf(',', colon);

        if (colon < 0 || comma < 0)
        {
            position = headerEnd + 1;
            continue;
        }

        int smsIndex = header.substring(colon + 1, comma).toInt();

        // -------------------------------------------------
        // SENDER
        // -------------------------------------------------

        int firstQuote = header.indexOf('"');
        int secondQuote = header.indexOf('"', firstQuote + 1);
        int thirdQuote = header.indexOf('"', secondQuote + 1);
        int fourthQuote = header.indexOf('"', thirdQuote + 1);

        if (firstQuote < 0 ||
            secondQuote < 0 ||
            thirdQuote < 0 ||
            fourthQuote < 0)
        {
            position = headerEnd + 1;
            continue;
        }

        String sender = header.substring(
            thirdQuote + 1,
            fourthQuote);

        // -------------------------------------------------
        // BODY
        // -------------------------------------------------

        int bodyStart = headerEnd + 1;

        while (bodyStart < response.length() &&
               (response.charAt(bodyStart) == '\r' ||
                response.charAt(bodyStart) == '\n'))
        {
            bodyStart++;
        }

        int bodyEnd = response.indexOf('\n', bodyStart);

        if (bodyEnd < 0)
            bodyEnd = response.length();

        String message = response.substring(bodyStart, bodyEnd);
        message.trim();

        Serial.println("SMS index: " + String(smsIndex));
        Serial.println("Sender: " + sender);
        Serial.println("Body: " + message);

        // -------------------------------------------------
        // PROCESS
        // -------------------------------------------------

        processSMS(sender, message);

        // -------------------------------------------------
        // DELETE PROCESSED SMS
        // -------------------------------------------------

        sendATCommand(
            "AT+CMGD=" + String(smsIndex),
            3000);

        position = bodyEnd + 1;
    }
}
