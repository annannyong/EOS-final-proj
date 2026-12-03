#ifndef ER_KEYPAD_H
#define ER_KEYPAD_H

#include <stdbool.h>
#include <stdint.h>

#define KEYPAD_KEYS "123A456B789C*0#D"

enum key_action { KEY_PRESS, KEY_RELEASE, KEY_REPEAT };
enum key_source { KEY_PC, KEY_VIRTUAL, KEY_GPIO };
enum keypad_status { KEYPAD_DISABLED, KEYPAD_EDGE, KEYPAD_POLL, KEYPAD_ERROR };

struct key_event {
    char key;
    enum key_action action;
    enum key_source source;
    int64_t timestamp;
    uint64_t event_id;
};

struct keypad_filter {
    char raw, stable;
    bool blocked;
    int64_t changed, next_repeat;
    unsigned debounce_ms, repeat_delay_ms, repeat_ms;
};

typedef void (*keypad_emit)(char key, enum key_action action);
bool keypad_direction(char key);
void keypad_sample(struct keypad_filter *filter, uint16_t matrix, int64_t now, keypad_emit emit);
int keypad_start(const char *chip, const char *bell_chip, unsigned bell_line);
void keypad_stop(void);

#endif
