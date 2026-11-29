
#define TINY_GSM_MODEM_SIM7600

#include <Arduino.h>
#include <TinyGsmClient.h>

#include "heater.h"
#include "sms.h"
#include "wbus.h"
#include "secrets.h"

// =====================================================
// HARDWARE - LilyGO A7670G
// =====================================================

#define MODEM_RX_PIN 27
#define MODEM_TX_PIN 26

#define MODEM_DTR_PIN 25
#define MODEM_PWRKEY_PIN 4
#define MODEM_POWERON_PIN 12
#define MODEM_RESET_PIN 5

#define MODEM_RESET_LEVEL HIGH

HardwareSerial SerialAT(1);
TinyGsm modem(SerialAT);

#define WBUS_RX_PIN 21
#define WBUS_TX_PIN 22

HardwareSerial SerialWBus(2);

// =====================================================
// SETTINGS
// =====================================================

#define MODEM_START_ATTEMPTS 3
#define MODEM_NETWORK_ATTEMPTS 3

static bool modemReady = false;
static bool networkReady = false;

static unsigned long lastModemRecoveryAttempt = 0;
static const unsigned long MODEM_RECOVERY_INTERVAL = 60000UL;

// =====================================================
// SERIAL COMMAND BUFFER
// =====================================================

static String serialCommand = "";

// =====================================================
// MODEM POWER SEQUENCE
// =====================================================

void modemPowerOn()
{
    pinMode(MODEM_POWERON_PIN, OUTPUT);
    digitalWrite(MODEM_POWERON_PIN, HIGH);

    pinMode(MODEM_RESET_PIN, OUTPUT);
    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);
    delay(100);

    digitalWrite(MODEM_RESET_PIN, MODEM_RESET_LEVEL);
    delay(2600);

    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);

    pinMode(MODEM_DTR_PIN, OUTPUT);
    digitalWrite(MODEM_DTR_PIN, LOW);

    pinMode(MODEM_PWRKEY_PIN, OUTPUT);
    digitalWrite(MODEM_PWRKEY_PIN, LOW);
    delay(100);

    digitalWrite(MODEM_PWRKEY_PIN, HIGH);
    delay(100);

    digitalWrite(MODEM_PWRKEY_PIN, LOW);
}

// =====================================================
// MODEM RESET
// =====================================================

void modemHardwareReset()
{
    Serial.println("[MODEM] Hardware reset");

    pinMode(MODEM_RESET_PIN, OUTPUT);

    digitalWrite(MODEM_RESET_PIN, MODEM_RESET_LEVEL);
    delay(100);

    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);
    delay(3000);

    while (SerialAT.available())
    {
        SerialAT.read();
    }
}

// =====================================================
// AT COMMAND HELPERS
// =====================================================

String readModemResponse(unsigned long timeout = 3000)
{
    String response;
    unsigned long start = millis();

    while (millis() - start < timeout)
    {
        while (SerialAT.available())
        {
            response += (char)SerialAT.read();
        }

        delay(10);
    }

    return response;
}

String sendATCommand(const String &command, unsigned long timeout = 3000)
{
    while (SerialAT.available())
    {
        SerialAT.read();
    }

    SerialAT.println(command);

    return readModemResponse(timeout);
}

// =====================================================
// MODEM INITIALIZATION
// =====================================================

bool initializeModem()
{
    Serial.println("[MODEM] Initializing modem...");

    if (!modem.init())
    {
        Serial.println("[MODEM] modem.init() failed");
        return false;
    }

    if (!modem.testAT(1000))
    {
        Serial.println("[MODEM] AT communication failed");
        return false;
    }

    String info = modem.getModemInfo();

    if (info.length() == 0)
    {
        Serial.println("[MODEM] Could not read modem information");
        return false;
    }

    Serial.println("[MODEM] Initialized successfully");
    Serial.println(info);

    return true;
}

// =====================================================
// MODEM START WITH RETRIES
// =====================================================

bool modemStartWithRetries()
{
    for (int attempt = 1; attempt <= MODEM_START_ATTEMPTS; attempt++)
    {
        Serial.println();
        Serial.printf("[MODEM] Start attempt %d/%d\n",
                      attempt,
                      MODEM_START_ATTEMPTS);

        if (attempt == 1)
        {
            modemPowerOn();
            delay(4000);
        }
        else
        {
            modemHardwareReset();
        }

        if (initializeModem())
        {
            return true;
        }

        Serial.println("[MODEM] Attempt failed");

        delay(2000);
    }

    Serial.println("[MODEM] All start attempts failed");

    return false;
}

// =====================================================
// NETWORK REGISTRATION
// =====================================================

bool registerNetworkWithRetries()
{
    for (int attempt = 1; attempt <= MODEM_NETWORK_ATTEMPTS; attempt++)
    {
        Serial.printf("[MODEM] Network attempt %d/%d\n",
                      attempt,
                      MODEM_NETWORK_ATTEMPTS);

        if (modem.waitForNetwork(60000L))
        {
            Serial.println("[MODEM] Network registered");
            return true;
        }

        Serial.println("[MODEM] Network registration failed");

        delay(5000);
    }

    return false;
}

// =====================================================
// SERIAL COMMAND HANDLER
// =====================================================

void processSerialCommands()
{
    while (Serial.available())
    {
        char c = Serial.read();

        if (c == '\r' || c == '\n')
        {
            serialCommand.trim();
            serialCommand.toUpperCase();

            if (serialCommand.length() > 0)
            {
                Serial.println();

                if (serialCommand == "H")
                {
                    wbusPrintHistory();
                }
                else if (serialCommand == "T")
                {
                    wbusPrintTrackedPackets();
                }
                else if (serialCommand == "S")
                {
                    Serial.println(wbusGetStatus());
                }
                else
                {
                    Serial.println("Unknown command.");
                    Serial.println("Commands:");
                    Serial.println("H = Packet history");
                    Serial.println("T = Tracked packets");
                    Serial.println("S = W-Bus status");
                }

                serialCommand = "";

                Serial.println();
                Serial.println("Ready for command.");
            }
        }
        else
        {
            if (serialCommand.length() < 32)
            {
                serialCommand += c;
            }
        }
    }
}

// =====================================================
// SETUP
// =====================================================

void setup()
{
    Serial.begin(115200);
    delay(1000);

    Serial.println();
    Serial.println("==============================");
    Serial.println("Webasto SMS Controller");
    Serial.println("==============================");

    // -------------------------------------------------
    // UART
    // -------------------------------------------------

    SerialAT.begin(
        115200,
        SERIAL_8N1,
        MODEM_RX_PIN,
        MODEM_TX_PIN);

    // -------------------------------------------------
    // MODEM START
    // -------------------------------------------------

    modemReady = modemStartWithRetries();

    // -------------------------------------------------
    // NETWORK
    // -------------------------------------------------

    if (modemReady)
    {
        Serial.println("[MODEM] Waiting for network...");

        networkReady = registerNetworkWithRetries();

        if (networkReady)
        {
            smsInit();
        }
        else
        {
            Serial.println("[MODEM] Network unavailable");
        }
    }
    else
    {
        Serial.println("[MODEM] Startup failed");
    }

    // -------------------------------------------------
    // W-BUS INITIALIZATION
    // -------------------------------------------------

    Serial.println();
    Serial.println("Wbus initialization...");

    wbusInit(SerialWBus, WBUS_RX_PIN, WBUS_TX_PIN);

    wbusTestTransmit();

    Serial.println("Wbus initialized.");

    // -------------------------------------------------
    // READY
    // -------------------------------------------------

    Serial.println();
    Serial.println("System startup complete.");

    if (modemReady && networkReady)
    {
        Serial.println("SMS controller ready.");
    }
    else
    {
        Serial.println("SMS unavailable - modem recovery enabled.");
    }

    Serial.println("Heater control disabled.");
    Serial.println("W-Bus passive monitoring.");

    Serial.println();
    Serial.println("Serial commands:");
    Serial.println("H = Packet history");
    Serial.println("T = Tracked packets");
    Serial.println("S = W-Bus status");
}

// =====================================================
// LOOP
// =====================================================

void loop()
{
    // -------------------------------------------------
    // SMS
    // -------------------------------------------------

    if (modemReady && networkReady)
    {
        smsCheck();
    }

    // -------------------------------------------------
    // W-BUS
    // -------------------------------------------------

    wbusProcess();

    // -------------------------------------------------
    // SERIAL
    // -------------------------------------------------

    processSerialCommands();

    // -------------------------------------------------
    // MODEM RECOVERY
    // -------------------------------------------------

    if (!modemReady || !networkReady)
    {
        if (millis() - lastModemRecoveryAttempt >= MODEM_RECOVERY_INTERVAL)
        {
            lastModemRecoveryAttempt = millis();

            Serial.println();
            Serial.println("[MODEM] Recovery attempt");

            modemReady = modemStartWithRetries();

            if (modemReady)
            {
                networkReady = registerNetworkWithRetries();

                if (networkReady)
                {
                    smsInit();
                    Serial.println("[MODEM] Recovery successful");
                }
            }
        }
    }

    delay(10);
}
