#define _POSIX_C_SOURCE 200809L
#include "core.h"

#include <gpiod.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

static pthread_t listener;
static unsigned debounce;

#ifdef GPIOD_V2
static struct gpiod_line_request *request;
static struct gpiod_edge_event_buffer *buffer;

static int read_edge(void)
{
    return gpiod_line_request_read_edge_events(request, buffer, 1) == 1 ? 0 : -1;
}

static int request_line(const char *path, unsigned offset)
{
    struct gpiod_chip *chip = gpiod_chip_open(path);
    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *lines = gpiod_line_config_new();
    struct gpiod_request_config *config = gpiod_request_config_new();
    if (chip && settings && lines && config) {
        gpiod_request_config_set_consumer(config, "er-command");
        if (!gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_INPUT) &&
            !gpiod_line_settings_set_edge_detection(settings, GPIOD_LINE_EDGE_FALLING) &&
            !gpiod_line_settings_set_bias(settings, GPIOD_LINE_BIAS_PULL_UP) &&
            !gpiod_line_config_add_line_settings(lines, &offset, 1, settings)) {
            request = gpiod_chip_request_lines(chip, config, lines);
        }
    }
    gpiod_request_config_free(config);
    gpiod_line_config_free(lines);
    gpiod_line_settings_free(settings);
    if (chip) gpiod_chip_close(chip);
    buffer = gpiod_edge_event_buffer_new(1);
    return request && buffer ? 0 : -1;
}
#else
static struct gpiod_chip *chip;
static struct gpiod_line *line;

static int read_edge(void)
{
    struct gpiod_line_event event;
    return gpiod_line_event_read(line, &event);
}

static int request_line(const char *path, unsigned offset)
{
    chip = gpiod_chip_open(path);
    if (!chip) return -1;
    line = gpiod_chip_get_line(chip, offset);
    if (!line) return -1;
    return gpiod_line_request_falling_edge_events_flags(line, "er-command",
                                                       GPIOD_LINE_REQUEST_FLAG_BIAS_PULL_UP);
}
#endif

static void *listen_edges(void *unused)
{
    (void)unused;
    int64_t last_edge = -(int64_t)debounce;
    while (!read_edge()) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        int64_t milliseconds = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
        bool stable = milliseconds - last_edge >= debounce;
        last_edge = milliseconds;
        if (stable) submit_event(BELL, NULL, NULL);
    }
    perror("GPIO edge read");
    return NULL;
}

int gpio_start(const char *path, unsigned offset, unsigned milliseconds)
{
    debounce = milliseconds;
    if (request_line(path, offset)) {
        perror("GPIO line request");
        return -1;
    }
    if (pthread_create(&listener, NULL, listen_edges, NULL)) {
        fputs("Unable to start GPIO listener\n", stderr);
        return -1;
    }
    return 0;
}
