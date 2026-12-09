#include <string.h>
#include "nrf24_radio.h"
#include "radio_link.h"
#include "radio_turn.h"

static bool control_frame(const void *context, uint8_t index, uint8_t frame[RADIO_FRAME_SIZE])
{
    (void)index;
    memcpy(frame, context, RADIO_FRAME_SIZE);
    return true;
}

bool radio_link_send_control(uint16_t turn, uint8_t kind)
{
    uint8_t frame[RADIO_FRAME_SIZE];
    uint16_t completed;
    radio_turn_frame(frame, turn, kind);
    return nrf24_send_frames(1, control_frame, frame, &completed);
}
