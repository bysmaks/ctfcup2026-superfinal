#include "esp_timer.h"
#include "radio_link.h"
#include "radio_turn.h"
#include "turn_scheduler.h"

void turn_scheduler_receive(struct turn_scheduler *state, uint16_t turn,
                             uint8_t kind, int64_t now)
{
    if (state->waiting && kind == RADIO_TURN_END && turn == state->turn) {
        state->waiting = false;
        state->next_turn = now + RADIO_TURN_GUARD_US;
    }
}

void turn_scheduler_tick(struct turn_scheduler *state, int64_t now)
{
    if (state->waiting && now >= state->deadline) {
        state->waiting = false;
        ++state->timeouts;
        state->next_turn = now + RADIO_TURN_GUARD_US;
    }
}

bool turn_scheduler_ready(const struct turn_scheduler *state, int64_t now)
{
    return !state->waiting && now >= state->next_turn;
}

void turn_scheduler_grant(struct turn_scheduler *state)
{
    radio_link_send_control(++state->turn, RADIO_TURN_GRANT);
    /* При потере GRANT сработает прежний таймаут хода. */
    state->waiting = true;
    state->deadline = esp_timer_get_time() + RADIO_TURN_TIMEOUT_US;
}
