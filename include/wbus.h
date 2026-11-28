
#ifndef WBUS_H
#define WBUS_H

#include <Arduino.h>

void wbusInit(HardwareSerial &serial, int rxPin, int txPin);
void wbusProcess();

bool wbusStart(uint8_t minutes = 30);
bool wbusStop();
bool wbusRequestStatus();
bool wbusKeepAlive();

bool wbusHasReceivedPacket();
String wbusGetLastPacket();
const uint8_t *wbusGetLastPacketData();
uint16_t wbusGetLastPacketLength();
bool wbusIsLastPacketValid();

const uint8_t *wbusGetLastValidPacketData();
uint16_t wbusGetLastValidPacketLength();

String wbusGetStatus();

void wbusTestTransmit();
void wbusPrintTrackedPackets();
void wbusPrintHistory();

#endif
