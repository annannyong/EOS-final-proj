#ifndef ER_CORE_H
#define ER_CORE_H

#include "keypad.h"

#include <stdbool.h>
#include <stdint.h>

#define LINE_SIZE 1024
#define REPLY_SIZE 1048576

enum event_type { NETWORK, BELL, DEMO_BELL, TIMER, KEYPAD_INPUT, KEYPAD_STATUS };

int core_led_level(void);
void core_start(int timeout_seconds, int walk_seconds, bool demo, int attack_cooldown, int attack_duration);
void submit_keypad(char key, enum key_action action);
void submit_keypad_status(enum keypad_status status);
void submit_event(enum event_type type, char *line, char *reply);
int gpio_start(const char *chip, unsigned line, unsigned debounce_ms);
#endif
