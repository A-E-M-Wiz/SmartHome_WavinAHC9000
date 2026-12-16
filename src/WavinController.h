#include <inttypes.h>


class WavinController
{
  public:
    WavinController(bool swapSerialPins, uint16_t timeout_ms);
    bool readRegisters(uint8_t category, uint8_t page, uint8_t index, uint8_t count, uint16_t *reply);
    bool writeRegister(uint8_t category, uint8_t page, uint8_t index, uint16_t value);
    bool writeMaskedRegister(uint8_t category, uint8_t page, uint8_t index, uint16_t value, uint16_t mask);

    static const uint8_t CATEGORY_MAIN =        0x00;
    static const uint8_t CATEGORY_ELEMENTS =    0x01;
    static const uint8_t CATEGORY_PACKED_DATA = 0x02;
    static const uint8_t CATEGORY_CHANNELS =    0x03;
    static const uint8_t CATEGORY_RELAYS =      0x04;
    static const uint8_t CATEGORY_CLOCK =       0x05;
    static const uint8_t CATEGORY_SCHEDULES =   0x06;
    static const uint8_t CATEGORY_INFO =        0x07;

    static const uint8_t ELEMENTS_AIR_TEMPERATURE = 0x04;
    static const uint8_t ELEMENTS_BATTERY_STATUS  = 0x0A;
    static const uint8_t ELEMENTS_SYNC_GROUP      = 0x0B;

    static const uint8_t PACKED_DATA_MANUAL_TEMPERATURE = 0x00;
    static const uint8_t PACKED_DATA_STANDBY_TEMPERATURE = 0x04;
    static const uint8_t PACKED_DATA_CONFIGURATION = 0x07;
    static const uint8_t PACKED_DATA_CONFIGURATION_MODE_MASK = 0x07;
    static const uint8_t PACKED_DATA_CONFIGURATION_MODE_MANUAL = 0x00;
    static const uint8_t PACKED_DATA_CONFIGURATION_MODE_STANDBY = 0x01;

    static const uint8_t  NUMBER_OF_CHANNELS = 16;
    static const uint8_t  CHANNELS_TIMER_EVENT = 0x00;
    static const uint16_t CHANNELS_TIMER_EVENT_OUTP_ON_MASK = 0x0010;
    static const uint8_t  CHANNELS_PRIMARY_ELEMENT = 0x02;
    static const uint16_t CHANNELS_PRIMARY_ELEMENT_ELEMENT_MASK = 0x003f;
    static const uint16_t CHANNELS_PRIMARY_ELEMENT_ALL_TP_LOST_MASK = 0x0400;

    // Modbus statistics since start, published as diagnostics
    uint32_t timeoutCount = 0;        // no (complete) reply within the timeout
    uint32_t errorCount = 0;          // error reply from the controller, or CRC error
    uint8_t  lastExceptionCode = 0;   // exception code of the last error reply (0 = none yet)
    uint16_t maxReplyTime_ms = 0;     // longest time from request to complete reply

    // Details of timeouts, to find which requests are not answered
    uint32_t timeoutByCategory[8] = {0};  // timeouts per register category (CATEGORY_...)
    uint32_t partialTimeoutCount = 0;     // timeouts where some bytes were received, but not a valid reply
    uint8_t  lastTimeoutCategory = 0;
    uint8_t  lastTimeoutPage = 0;
    uint8_t  lastTimeoutIndex = 0;
    uint8_t  lastTimeoutFunction = 0;     // Modbus function code of the request
    uint8_t  lastTimeoutBytes = 0;        // bytes received before the timeout
    uint32_t retryCount = 0;              // requests sent again after no valid reply
    uint32_t retrySuccessCount = 0;       // retries that got a valid reply

  private:
    uint16_t recieveTimeout_ms;
    uint8_t requestCategory = 0;   // the request being answered, kept for timeout details
    uint8_t requestPage = 0;
    uint8_t requestIndex = 0;
    bool lastReplyWasError = false;  // the last reply was an error reply from the controller
    bool transaction(uint8_t *message, uint8_t length, uint16_t *reply, uint8_t replySize, uint8_t cmdtype);
    void transmit(uint8_t *data, uint8_t lenght);
    bool recieve(uint16_t *reply, uint8_t replySize, uint8_t cmdtype);   // replySize: registers that fit in reply
    unsigned int calculateCRC(unsigned char *frame, unsigned char bufferSize);

    const uint8_t MODBUS_DEVICE = 0x01;
    const uint8_t MODBUS_READ_REGISTER = 0x43;
    const uint8_t MODBUS_WRITE_REGISTER = 0x44;
    const uint8_t MODBUS_WRITE_MASKED_REGISTER = 0x45;
    
    // Largest page contains 22 registers of 2 bytes + 5 bytes header
    const uint8_t RECIEVE_BUFFER_SIZE =  22 * 2 + 5;
};
