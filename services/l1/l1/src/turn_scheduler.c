#include "esp_timer.h"
#include "radio_link.h"
#include "radio_turn.h"
#include "turn_scheduler.h"

void turn_scheduler_receive(struct turn_scheduler *state, uint16_t turn,
                             uint8_t kind, int64_t now)
{
    if (kind == RADIO_TURN_END) {
        ++state->ends;
        state->last_end = turn;
        if (!state->waiting || turn != state->turn)
            ++state->ignored_ends;
    }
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
    int64_t started = esp_timer_get_time();
    ++state->grants;
    if (!radio_link_send_control(++state->turn, RADIO_TURN_GRANT))
        ++state->grant_failed;
    int64_t finished = esp_timer_get_time();
    state->last_grant_us = (uint32_t)(finished - started);
    if (state->last_grant_us > state->max_grant_us)
        state->max_grant_us = state->last_grant_us;
    /* При потере GRANT сработает прежний таймаут хода. */
    state->waiting = true;
    state->deadline = finished + RADIO_TURN_TIMEOUT_US;
}
