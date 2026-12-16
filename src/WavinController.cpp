#include <ESP8266WiFi.h>
#include "WavinController.h"


WavinController::WavinController(bool swapSerialPins, uint16_t timeout_ms)
{
  recieveTimeout_ms = timeout_ms;

  Serial.begin(38400);

  if(swapSerialPins)
  {
    Serial.swap();
  }
}


unsigned int WavinController::calculateCRC(uint8_t *frame, uint8_t bufferSize)
{
  uint16_t temp = 0xFFFF;
  bool flag;

  for (uint8_t i = 0; i < bufferSize; i++)
  {
    temp = temp ^ frame[i];
    for (uint8_t j = 1; j <= 8; j++)
    {
      flag = temp & 0x0001;
      temp >>= 1;
      if (flag)
      {
        temp ^= 0xA001;
      }
    }
  }

  return temp;
}


bool WavinController::recieve(uint16_t *reply, uint8_t cmdtype)
{
  uint8_t buffer[RECIEVE_BUFFER_SIZE];
  uint8_t n = 0;
  unsigned long start_time = millis();

  while (millis() - start_time < recieveTimeout_ms)
  {
    while (Serial.available() && n<RECIEVE_BUFFER_SIZE)
    {
      buffer[n] = Serial.read();
      n++;

      // Error reply: function code with the high bit set (e.g. 0xC3 for 0x43), then one
      // exception code and the CRC, 5 bytes in all (see the Wavin Modbus description, chapter 4).
      // Without this check the error reply is not recognised, and we wait for the full timeout.
      if (n == 5 &&
        buffer[0] == MODBUS_DEVICE &&
        buffer[1] == (cmdtype | 0x80) &&
        calculateCRC(buffer, n) == 0)
      {
        lastExceptionCode = buffer[2];
        errorCount++;
        return false;
      }

      if (n > 5 &&
        buffer[0] == MODBUS_DEVICE &&
        buffer[1] == cmdtype &&
        buffer[2] + 5 == n)
      {
        // Complete package
        uint16_t crc = calculateCRC(buffer, n);
        if (crc != 0)
        {
          errorCount++;
          return false;
        }

        unsigned long replyTime = millis() - start_time;
        if (replyTime > maxReplyTime_ms) maxReplyTime_ms = replyTime;

        // CRC ok, copy to reply buffer
        for (int j = 0; j < buffer[2] / 2; j++)
        {
          reply[j] = (buffer[3 + j * 2] << 8) + buffer[4 + j * 2];
        }
        return true;
      }
    }
  }
  timeoutCount++;
  if (requestCategory < 8) timeoutByCategory[requestCategory]++;
  if (n > 0) partialTimeoutCount++;
  lastTimeoutCategory = requestCategory;
  lastTimeoutPage = requestPage;
  lastTimeoutIndex = requestIndex;
  lastTimeoutFunction = cmdtype;
  lastTimeoutBytes = n;
  return false;
}


void WavinController::transmit(uint8_t *data, uint8_t lenght)
{
  // Empty recieve buffer before sending
  while (Serial.read() != -1);

  Serial.write(data, lenght);

  Serial.flush(); // Wait for data to be sent
  delayMicroseconds(250); // Wait for last char to be transmitted
}


bool WavinController::readRegisters(uint8_t category, uint8_t page, uint8_t index, uint8_t count, uint16_t *reply)
{
  uint8_t message[8];

  message[0] = MODBUS_DEVICE;
  message[1] = MODBUS_READ_REGISTER;
  message[2] = category;
  message[3] = index;
  message[4] = page;
  message[5] = count;

  uint16_t crc = calculateCRC(message, 6);

  message[6] = crc & 0xFF;
  message[7] = crc >> 8;

  requestCategory = category;
  requestPage = page;
  requestIndex = index;
  transmit(message, 8);

  return recieve(reply, MODBUS_READ_REGISTER);
}


bool WavinController::writeRegister(uint8_t category, uint8_t page, uint8_t index, uint16_t value)
{
  uint8_t message[10];

  message[0] = MODBUS_DEVICE;
  message[1] = MODBUS_WRITE_REGISTER;
  message[2] = category;
  message[3] = index;
  message[4] = page;
  message[5] = 1;
  message[6] = value >> 8;
  message[7] = value & 0xFF;

  uint16_t crc = calculateCRC(message, 8);

  message[8] = crc & 0xFF;
  message[9] = crc >> 8;

  requestCategory = category;
  requestPage = page;
  requestIndex = index;
  transmit(message, 10);

  uint16_t reply[1];
  return recieve(reply, MODBUS_WRITE_REGISTER); // Recieve reply but ignore it. Asume it's ok
}

bool WavinController::writeMaskedRegister(uint8_t category, uint8_t page, uint8_t index, uint16_t value, uint16_t mask)
{
  uint8_t message[12];

  message[0] = MODBUS_DEVICE;
  message[1] = MODBUS_WRITE_MASKED_REGISTER;
  message[2] = category;
  message[3] = index;
  message[4] = page;
  message[5] = 1;
  message[6] = value >> 8;
  message[7] = value & 0xFF;
  message[8] = mask >> 8;
  message[9] = mask & 0xFF;

  uint16_t crc = calculateCRC(message, 10);

  message[10] = crc & 0xFF;
  message[11] = crc >> 8;

  requestCategory = category;
  requestPage = page;
  requestIndex = index;
  transmit(message, 12);

  uint16_t reply[1];
  return recieve(reply, MODBUS_WRITE_MASKED_REGISTER); // Recieve reply but ignore it. Asume it's ok
}
