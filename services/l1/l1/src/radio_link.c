#include <string.h>
#include "nrf24_radio.h"
#include "radio_link.h"
#include "radio_fragment.h"
#include "radio_turn.h"

struct packet_source {
    uint16_t sequence, length;
    const uint8_t *packet;
};

static bool packet_frame(const void *context, uint8_t index, uint8_t frame[RADIO_FRAME_SIZE])
{
    const struct packet_source *source = context;
    return radio_fragment(frame, source->sequence, source->packet, source->length, index);
}

bool radio_link_send_packet(uint16_t sequence, const uint8_t *packet,
                            uint16_t length, uint16_t *completed)
{
    *completed = 0;
    if (!length || length > LINK_MTU)
        return false;
    const struct packet_source source = { sequence, length, packet };
    unsigned int fragments = (length + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE;
    return nrf24_send_frames(fragments, packet_frame, &source, completed);
}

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
