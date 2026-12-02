#ifndef ER_CORE_H
#define ER_CORE_H

#include <stdbool.h>
#include <stdint.h>

#define LINE_SIZE 1024
#define REPLY_SIZE 1048576

enum event_type { NETWORK, BELL, DEMO_BELL, TIMER };

void core_start(int timeout_seconds, int walk_seconds);
void submit_event(enum event_type type, char *line, char *reply);
int gpio_start(const char *chip, unsigned line, unsigned debounce_ms);
#endif
