#ifndef ER_BUZZER_H
#define ER_BUZZER_H

#include <stdint.h>

enum buzzer_kind {
    BUZZER_GPIO, BUZZER_SOS, BUZZER_DEMO, BUZZER_AMBULANCE,
    BUZZER_RED, BUZZER_OBSERVATION, BUZZER_ASSESSMENT, BUZZER_TEST
};

#define BUZZER_LIVE 0u
#define BUZZER_SIMULATION 1u
#define BUZZER_SCENARIO(n) (BUZZER_SIMULATION + (unsigned)(n))
#define BUZZER_SIMULATION_MASK (~1u)

void buzzer_start(void);
void buzzer_submit(enum buzzer_kind kind, int id, unsigned group);
void buzzer_cancel(unsigned groups);
int buzzer_test(void);

#endif
