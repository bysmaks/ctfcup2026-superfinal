#include <assert.h>
#include <stdio.h>
#include "turn_scheduler.h"
#include "radio_turn.h"

static int64_t now;
static uint16_t granted;

int64_t esp_timer_get_time(void) { return now; }
bool radio_link_send_control(uint16_t turn, uint8_t kind)
{
    assert(kind == RADIO_TURN_GRANT);
    granted = turn;
    now += 100;
    return false;
}

int main(void)
{
    struct turn_scheduler state = {0};
    assert(turn_scheduler_ready(&state, now));
    turn_scheduler_grant(&state);
    assert(granted == 1 && state.waiting);
    assert(state.grants == 1 && state.grant_failed == 1);
    assert(state.last_grant_us == 100 && state.max_grant_us == 100);
    assert(state.deadline == now + RADIO_TURN_TIMEOUT_US);
    turn_scheduler_receive(&state, 2, RADIO_TURN_END, now);
    assert(state.waiting);
    assert(state.ends == 1 && state.ignored_ends == 1 && state.last_end == 2);
    turn_scheduler_tick(&state, state.deadline - 1);
    assert(state.waiting && state.timeouts == 0);
    now = state.deadline;
    turn_scheduler_tick(&state, now);
    assert(!state.waiting && state.timeouts == 1);
    assert(!turn_scheduler_ready(&state, now));
    now += RADIO_TURN_GUARD_US;
    assert(turn_scheduler_ready(&state, now));
    turn_scheduler_grant(&state);
    assert(granted == 2);
    turn_scheduler_receive(&state, granted, RADIO_TURN_END, now);
    assert(!state.waiting && state.timeouts == 1);
    assert(state.ends == 2 && state.ignored_ends == 1 && state.last_end == granted);
    assert(!turn_scheduler_ready(&state, now));
    assert(turn_scheduler_ready(&state, now + RADIO_TURN_GUARD_US));
    state.turn = 65535;
    now += RADIO_TURN_GUARD_US;
    turn_scheduler_grant(&state);
    assert(granted == 0);
    puts("TURN deadlines, stale END and counter wrap: OK");
}
