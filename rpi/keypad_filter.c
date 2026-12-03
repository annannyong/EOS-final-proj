#include "keypad.h"

bool keypad_direction(char key)
{
    return key == '2' || key == '4' || key == '6' || key == '8';
}

void keypad_sample(struct keypad_filter *f, uint16_t matrix, int64_t now, keypad_emit emit)
{
    char raw = 0;
    if (!matrix) f->blocked = false;
    else if (matrix & (matrix - 1)) f->blocked = true;
    if (matrix && !f->blocked) {
        for (int i = 0; i < 16; ++i)
            if (matrix == (1u << i)) raw = KEYPAD_KEYS[i];
    }
    if (raw != f->raw) {
        f->raw = raw;
        f->changed = now;
    }
    if (raw != f->stable && now - f->changed >= f->debounce_ms) {
        if (f->stable) emit(f->stable, KEY_RELEASE);
        f->stable = raw;
        if (raw) emit(raw, KEY_PRESS);
        f->next_repeat = now + f->repeat_delay_ms;
    } else if (raw && raw == f->stable && keypad_direction(raw) && now >= f->next_repeat) {
        emit(raw, KEY_REPEAT);
        f->next_repeat = now + f->repeat_ms;
    }
}
