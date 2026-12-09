#ifndef LINK_CONFIG_H
#define LINK_CONFIG_H

#include <stdint.h>

#define LINK_BAUD 921600
#define LINK_MTU 1500
#define LINK_WINDOW 4
#define LINK_VERSION 2
#define RADIO_CHANNEL 42
#define RADIO_RATE_MBPS 2
#define RADIO_RETRY_SETUP 0x15
#define RADIO_TX_TIMEOUT_US 60000 
#define RADIO_FRAME_SIZE 32
#define RADIO_HEADER_SIZE 5
#define RADIO_DATA_SIZE (RADIO_FRAME_SIZE - RADIO_HEADER_SIZE)
static const uint8_t RADIO_ADDRESS[5] = { 'L', '1', 'U', 'D', 'P' };

#endif
