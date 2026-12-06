#ifndef ER_CONGESTION_H
#define ER_CONGESTION_H
#include <stdbool.h>
#include <stdint.h>

enum congestion_level { GREEN, YELLOW, RED };
struct congestion {
    enum congestion_level level, pending;
    int64_t since, changed;
};
static inline void congestion_update(struct congestion *state, int count, bool critical, int64_t clock,
                       int yellow, int red, int up_ms, int down_ms)
{
    enum congestion_level next = critical || count >= red ? RED : count >= yellow ? YELLOW : GREEN;
    if (next != state->pending) {
        state->pending = next;
        state->since = clock;
    }
    if (next != state->level &&
        (critical || clock - state->since >= (next > state->level ? up_ms : down_ms))) {
        state->level = next;
        state->changed = clock;
    }
}
#endif
