#define _POSIX_C_SOURCE 200809L
#include "core.h"
#include "buzzer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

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


static char reply[REPLY_SIZE];

static void core_request(const char *request)
{
    char command[LINE_SIZE];
    snprintf(command, sizeof(command), "%s", request);
    submit_event(NETWORK, command, reply);
    assert(!strstr(reply, "\"error\""));
}

static void gpio_press_one(struct keypad_filter *filter, int64_t time)
{
    keypad_sample(filter, 1, time, submit_keypad);
    keypad_sample(filter, 1, time + 30, submit_keypad);
    keypad_sample(filter, 0, time + 60, submit_keypad);
    keypad_sample(filter, 0, time + 90, submit_keypad);
}

static void check_presentation(void)
{
    char instance[64], command[LINE_SIZE];
    core_request("STATE");
    assert(sscanf(reply, "{\"instance\":\"%63[0-9-]", instance) == 1);
    snprintf(command, sizeof(command), "PRESENTATION\treset_all\t0\t0\t0\t42\tnone\t%s", instance);
    core_request(command);
    struct keypad_filter filter = {.debounce_ms = 30, .repeat_delay_ms = 300, .repeat_ms = 100};
    gpio_press_one(&filter, 10);
    core_request("STATE");
    assert(strstr(reply, "\"reaper_revealed\":false"));
    snprintf(command, sizeof(command), "PRESENTATION\tselect\t1\t1\t9\t42\tnone\t%s", instance);
    core_request(command);
    core_request("STATE");
    assert(strstr(reply, "\"reaper_revealed\":false"));
    gpio_press_one(&filter, 500);
    submit_event(BELL, NULL, NULL);
}

static void check_reset(void)
{
    char instance[64], command[LINE_SIZE];
    check_presentation();
    core_request("STATE");
    assert(sscanf(reply, "{\"instance\":\"%63[0-9-]", instance) == 1);
    snprintf(command, sizeof(command), "PRESENTATION\tsystem_reset\t9\t1\t0\t42\tconfirm\t%s", instance);
    core_request(command);
    core_request("STATE");
    assert(strstr(reply, "\"reaper_revealed\":false"));
    assert(!strstr(reply, instance));
    assert(sscanf(reply, "{\"instance\":\"%63[0-9-]", instance) == 1);
    snprintf(command, sizeof(command), "PRESENTATION\tprepare\t0\t2\t5\t42\tnone\t%s", instance);
    core_request(command);
    submit_keypad('0', KEY_PRESS);
    submit_keypad('B', KEY_PRESS);
    submit_event(BELL, NULL, NULL);
}

int main(int argc, char **argv)
{
    check_filter();
    bool demo = argc == 1 || strcmp(argv[1], "disabled");
    core_start(30, 6, demo, 5000, 800);
    submit_keypad_status(KEYPAD_POLL);
    buzzer_start();
    if (argc > 1 && !strcmp(argv[1], "bell")) {
        submit_event(BELL, NULL, NULL);
        const struct timespec worker_time = {.tv_nsec = 60000000};
        nanosleep(&worker_time, NULL);
        core_request("STATE");
        puts(reply);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "presentation")) {
        check_presentation();
        core_request("STATE");
        puts(reply);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "reset")) {
        check_reset();
        core_request("STATE");
        puts(reply);
        return 0;
    }
    submit_keypad('0', KEY_PRESS);
    struct keypad_filter f = {.debounce_ms = 30, .repeat_delay_ms = 300, .repeat_ms = 100};
    keypad_sample(&f, 1, 10, submit_keypad);
    keypad_sample(&f, 1, 40, submit_keypad);
    core_request("STATE");
    puts(reply);
    return 0;
}
