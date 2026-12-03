#define _POSIX_C_SOURCE 200809L
#include "core.h"

#include <errno.h>
#include <gpiod.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define SIDE 4

struct pin {
    unsigned offset;
#ifdef GPIOD_V2
    struct gpiod_line_request *line;
#else
    struct gpiod_line *line;
    bool requested;
#endif
};

static struct gpiod_chip *device;
static struct pin rows[SIDE], cols[SIDE];
static pthread_t scanner;
static atomic_bool stopping;
static bool edge_mode, external_pullups;
static struct keypad_filter filter;

static void clear_pin(struct pin *pin)
{
#ifdef GPIOD_V2
    if (pin->line) gpiod_line_request_release(pin->line);
    pin->line = NULL;
#else
    if (pin->requested) gpiod_line_release(pin->line);
    pin->requested = false;
#endif
}

#ifdef GPIOD_V2
static int pin_mode(struct pin *pin, bool drive, bool pullup, bool edge)
{
    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *config = gpiod_line_config_new();
    int result = -1;
    if (!settings || !config) goto cleanup;
    if (gpiod_line_settings_set_direction(settings, drive ? GPIOD_LINE_DIRECTION_OUTPUT : GPIOD_LINE_DIRECTION_INPUT) ||
        (drive && gpiod_line_settings_set_output_value(settings, GPIOD_LINE_VALUE_INACTIVE)) ||
        (pullup && gpiod_line_settings_set_bias(settings, GPIOD_LINE_BIAS_PULL_UP)) ||
        (edge && gpiod_line_settings_set_edge_detection(settings, GPIOD_LINE_EDGE_FALLING)) ||
        gpiod_line_config_add_line_settings(config, &pin->offset, 1, settings)) goto cleanup;
    if (pin->line) {
        result = gpiod_line_request_reconfigure_lines(pin->line, config);
        if (!result) goto cleanup;
        clear_pin(pin);
    }
    pin->line = gpiod_chip_request_lines(device, NULL, config);
    if (pin->line) result = 0;
cleanup:
    gpiod_line_config_free(config);
    gpiod_line_settings_free(settings);
    return result;
}

static int pin_value(const struct pin *pin)
{
    return gpiod_line_request_get_value(pin->line, pin->offset);
}

static int pin_fd(const struct pin *pin)
{
    return gpiod_line_request_get_fd(pin->line);
}

static int consume_edge(const struct pin *pin)
{
    struct gpiod_edge_event_buffer *buffer = gpiod_edge_event_buffer_new(16);
    if (!buffer) return -1;
    int result = gpiod_line_request_read_edge_events(pin->line, buffer, 16);
    gpiod_edge_event_buffer_free(buffer);
    return result < 0 ? -1 : 0;
}
#else
static int pin_mode(struct pin *pin, bool drive, bool pullup, bool edge)
{
    clear_pin(pin);
    pin->line = gpiod_chip_get_line(device, pin->offset);
    if (!pin->line) return -1;
    int result;
    int flags = pullup ? GPIOD_LINE_REQUEST_FLAG_BIAS_PULL_UP : 0;
    if (drive) result = gpiod_line_request_output(pin->line, "er-keypad-row", 0);
    else if (edge) result = gpiod_line_request_falling_edge_events_flags(pin->line, "er-keypad-column", flags);
    else result = gpiod_line_request_input_flags(pin->line, "er-keypad-column", flags);
    pin->requested = !result;
    return result;
}

static int pin_value(const struct pin *pin)
{
    return gpiod_line_get_value(pin->line);
}

static int pin_fd(const struct pin *pin)
{
    return gpiod_line_event_get_fd(pin->line);
}

static int consume_edge(const struct pin *pin)
{
    struct gpiod_line_event event;
    return gpiod_line_event_read(pin->line, &event);
}
#endif

static void close_pins(void)
{
    for (int i = 0; i < SIDE; ++i) {
        clear_pin(&rows[i]);
        clear_pin(&cols[i]);
    }
    if (device) gpiod_chip_close(device);
    device = NULL;
}

static int set_rows(bool drive)
{
    for (int i = 0; i < SIDE; ++i)
        if (pin_mode(&rows[i], drive, false, false)) return -1;
    return 0;
}

static int configure_columns(bool edge)
{
    for (int i = 0; i < SIDE; ++i)
        if (pin_mode(&cols[i], false, !external_pullups, edge)) return -1;
    return 0;
}

static int read_columns(void)
{
    int mask = 0;
    for (int i = 0; i < SIDE; ++i) {
        int value = pin_value(&cols[i]);
        if (value < 0) return -1;
        if (!value) mask |= 1 << i;
    }
    return mask;
}

static int matrix_scan(void)
{
    const struct timespec settle = {.tv_nsec = 350000};
    int matrix = 0;
    if (set_rows(false)) return -1;
    for (int row = 0; row < SIDE; ++row) {
        if (pin_mode(&rows[row], true, false, false)) return -1;
        nanosleep(&settle, NULL);
        int mask = read_columns();
        if (mask < 0 || pin_mode(&rows[row], false, false, false)) return -1;
        matrix |= mask << (SIDE * row);
    }
    return matrix;
}

static int wait_edge(int timeout)
{
    struct pollfd pollers[SIDE];
    for (int i = 0; i < SIDE; ++i)
        pollers[i] = (struct pollfd){.fd = pin_fd(&cols[i]), .events = POLLIN};
    int count = poll(pollers, SIDE, timeout);
    if (count < 0) return errno == EINTR ? 0 : -1;
    for (int i = 0; i < SIDE; ++i) {
        if (pollers[i].revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
        if ((pollers[i].revents & POLLIN) && consume_edge(&cols[i])) return -1;
    }
    return count;
}

static void *listen_matrix(void *unused)
{
    (void)unused;
    const struct timespec interval = {.tv_nsec = 10000000};
    bool idle = edge_mode;
    submit_keypad_status(edge_mode ? KEYPAD_EDGE : KEYPAD_POLL);
    while (!atomic_load(&stopping)) {
        if (idle) {
            int low = read_columns();
            if (low < 0) break;
            int event = wait_edge(low ? 0 : 100);
            if (event < 0) break;
            if (!low && !event) continue;
            /* Edge requests are active while idle. During scanning, input-only columns avoid
               filling their edge buffers with the falling edges generated by the driven rows. */
            if (configure_columns(false)) break;
            idle = false;
        }
        int matrix = matrix_scan();
        if (matrix < 0) break;
        struct timespec clock;
        clock_gettime(CLOCK_MONOTONIC, &clock);
        int64_t time = (int64_t)clock.tv_sec * 1000 + clock.tv_nsec / 1000000;
        keypad_sample(&filter, (uint16_t)matrix, time, submit_keypad);
        if (edge_mode && !matrix && !filter.stable) {
            if (configure_columns(true)) {
                if (configure_columns(false)) break;
                edge_mode = false;
                submit_keypad_status(KEYPAD_POLL);
            } else if (set_rows(true)) {
                break;
            } else {
                idle = true;
            }
        }
        if (!idle) nanosleep(&interval, NULL);
    }
    if (!atomic_load(&stopping)) {
        if (filter.stable) submit_keypad(filter.stable, KEY_RELEASE);
        submit_keypad_status(KEYPAD_ERROR);
        fputs("GPIO keypad stopped after a line read/configuration error\n", stderr);
    }
    return NULL;
}

static const char *setting(const char *name, const char *fallback)
{
    const char *value = getenv(name);
    return value && *value ? value : fallback;
}

static bool parse_lines(const char *spec, struct pin *pins)
{
    for (int i = 0; i < SIDE; ++i) {
        char *end;
        if (*spec < '0' || *spec > '9') return false;
        errno = 0;
        unsigned long value = strtoul(spec, &end, 10);
        if (errno || value > 100000 || *end != (i == SIDE - 1 ? '\0' : ',')) return false;
        pins[i].offset = (unsigned)value;
        if (i != SIDE - 1) spec = end + 1;
    }
    return true;
}

static unsigned milliseconds(const char *name, const char *fallback)
{
    const char *value = setting(name, fallback);
    char *end;
    errno = 0;
    unsigned long n = strtoul(value, &end, 10);
    return !errno && *value && !*end && n >= 10 && n <= 5000 ? (unsigned)n : 0;
}

static bool same_chip(const char *a, const char *b)
{
    struct stat first, second;
    return b && *b && (!strcmp(a, b) ||
        (!stat(a, &first) && !stat(b, &second) && S_ISCHR(first.st_mode) &&
         S_ISCHR(second.st_mode) && first.st_rdev == second.st_rdev));
}

static bool distinct_offsets(const char *chip, const char *bell_chip, unsigned bell_line)
{
    bool shared = same_chip(chip, bell_chip);
    const struct pin *pins[] = {&rows[0], &rows[1], &rows[2], &rows[3], &cols[0], &cols[1], &cols[2], &cols[3]};
    for (int i = 0; i < 2 * SIDE; ++i) {
        if (shared && pins[i]->offset == bell_line) return false;
        for (int j = 0; j < i; ++j)
            if (pins[i]->offset == pins[j]->offset) return false;
    }
    return true;
}

int keypad_start(const char *chip, const char *bell_chip, unsigned bell_line)
{
    filter.debounce_ms = milliseconds("ER_KEYPAD_DEBOUNCE_MS", "30");
    filter.repeat_delay_ms = milliseconds("ER_KEYPAD_REPEAT_DELAY_MS", "300");
    filter.repeat_ms = milliseconds("ER_KEYPAD_REPEAT_MS", "100");
    external_pullups = !strcmp(setting("ER_KEYPAD_EXTERNAL_PULLUPS", "0"), "1");
    if (!parse_lines(setting("ER_KEYPAD_ROWS", "5,6,13,19"), rows) ||
        !parse_lines(setting("ER_KEYPAD_COLS", "12,16,20,21"), cols) ||
        !distinct_offsets(chip, bell_chip, bell_line) ||
        !filter.debounce_ms || !filter.repeat_delay_ms || !filter.repeat_ms) {
        fputs("Invalid or conflicting GPIO keypad settings\n", stderr);
        return -1;
    }
    device = gpiod_chip_open(chip);
    edge_mode = strcmp(setting("ER_KEYPAD_POLL", "0"), "1") != 0;
    if (device && edge_mode && configure_columns(true)) edge_mode = false;
    if (!device || (!edge_mode && configure_columns(false)) || set_rows(edge_mode) ||
        pthread_create(&scanner, NULL, listen_matrix, NULL)) {
        fputs("Unable to start GPIO keypad. Check device, GPIO permissions, pull-ups and line offsets.\n", stderr);
        close_pins();
        return -1;
    }
    return 0;
}

void keypad_stop(void)
{
    atomic_store(&stopping, true);
    pthread_join(scanner, NULL);
    close_pins();
}
