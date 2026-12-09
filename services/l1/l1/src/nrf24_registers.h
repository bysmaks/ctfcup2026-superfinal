#ifndef NRF24_REGISTERS_H
#define NRF24_REGISTERS_H

enum {
    REG_CONFIG      = 0x00,
    REG_EN_AA       = 0x01,
    REG_EN_RXADDR   = 0x02,
    REG_SETUP_AW    = 0x03,
    REG_SETUP_RETR  = 0x04,
    REG_RF_CH       = 0x05,
    REG_RF_SETUP    = 0x06,
    REG_STATUS      = 0x07,
    REG_RX_ADDR_P0  = 0x0a,
    REG_TX_ADDR     = 0x10,
    REG_RX_PW_P0    = 0x11,
    REG_FIFO_STATUS = 0x17,
    REG_DYNPD       = 0x1c,
    REG_FEATURE     = 0x1d,
    CMD_W_REGISTER  = 0x20,
    CMD_FLUSH_TX    = 0xe1,
    CMD_FLUSH_RX    = 0xe2,
    CMD_W_TX_PAYLOAD = 0xa0,
    CMD_R_RX_PAYLOAD = 0x61,
};


#endif
