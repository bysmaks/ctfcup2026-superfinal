#ifndef TURN_SCHEDULER_H
#define TURN_SCHEDULER_H

#include <stdbool.h>
#include <stdint.h>

/* Текущий протокол одной пары: ESP выдаёт GRANT, Orange завершает ход END.
   Это выделение существующей логики, а не новый многопользовательский шедулер. */
struct turn_scheduler {
    bool waiting;
    uint16_t turn;
    int64_t deadline, next_turn;
    uint32_t timeouts;
    uint32_t grants, grant_failed, ends, ignored_ends;
    uint32_t last_grant_us, max_grant_us;
    uint16_t last_end;
};

void turn_scheduler_receive(struct turn_scheduler *state, uint16_t turn,
                             uint8_t kind, int64_t now);
void turn_scheduler_tick(struct turn_scheduler *state, int64_t now);
bool turn_scheduler_ready(const struct turn_scheduler *state, int64_t now);
void turn_scheduler_grant(struct turn_scheduler *state);

#endif
