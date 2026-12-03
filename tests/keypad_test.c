#include "core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct key_event events[80];
static int count;

static void capture(char key, enum key_action action)
{
    events[count++] = (struct key_event){.key = key, .action = action};
}

static void check_filter(void)
{
    struct keypad_filter f = {.debounce_ms = 30, .repeat_delay_ms = 300, .repeat_ms = 100};
    for (int index = 0; index < 16; ++index) {
        int64_t time = index * 800;
        uint16_t mask = 1u << index;
        int start = count;
        keypad_sample(&f, mask, time, capture);
        keypad_sample(&f, 0, time + 8, capture);
        keypad_sample(&f, mask, time + 13, capture);
        keypad_sample(&f, mask, time + 42, capture);
        assert(count == start);
        keypad_sample(&f, mask, time + 43, capture);
        assert(count == start + 1 && events[start].key == KEYPAD_KEYS[index] && events[start].action == KEY_PRESS);
        keypad_sample(&f, mask, time + 342, capture);
        assert(count == start + 1);
        keypad_sample(&f, mask, time + 343, capture);
        keypad_sample(&f, mask, time + 443, capture);
        int repeats = keypad_direction(KEYPAD_KEYS[index]) ? 2 : 0;
        assert(count == start + 1 + repeats);
        if (repeats) assert(events[start + 1].action == KEY_REPEAT && events[start + 2].action == KEY_REPEAT);
        keypad_sample(&f, 0, time + 500, capture);
        keypad_sample(&f, 0, time + 530, capture);
        assert(count == start + 2 + repeats && events[count - 1].action == KEY_RELEASE);
    }
    int start = count;
    keypad_sample(&f, 0x33, 13000, capture);
    keypad_sample(&f, 0x20, 13010, capture);
    keypad_sample(&f, 0x20, 13150, capture);
    assert(count == start);
    keypad_sample(&f, 0, 13200, capture);
    keypad_sample(&f, 0x20, 13250, capture);
    keypad_sample(&f, 0x20, 13281, capture);
    assert(count == start + 1 && events[start].key == '5');
}

int main(int argc, char **argv)
{
    check_filter();
    bool demo = argc == 1 || strcmp(argv[1], "disabled");
    core_start(30, 6, demo, 5000, 800);
    submit_keypad_status(KEYPAD_POLL);
    submit_keypad('0', KEY_PRESS);
    struct keypad_filter f = {.debounce_ms = 30, .repeat_delay_ms = 300, .repeat_ms = 100};
    keypad_sample(&f, 1, 10, submit_keypad);
    keypad_sample(&f, 1, 40, submit_keypad);
    static char reply[REPLY_SIZE];
    char state[] = "STATE";
    submit_event(NETWORK, state, reply);
    puts(reply);
    return 0;
}
