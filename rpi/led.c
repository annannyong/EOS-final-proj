#define _POSIX_C_SOURCE 200809L
#include "core.h"
#include "led.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef WITH_GPIO
#include <gpiod.h>
#endif

static pthread_t worker;
static atomic_bool stopping;
static bool mock, active_low;
static unsigned offsets[3];

#ifdef WITH_GPIO
#ifdef GPIOD_V2
static struct gpiod_line_request *request;
#else
static struct gpiod_chip *device;
static struct gpiod_line_bulk lines;
static bool requested;
#endif
#endif

static void release_led(void)
{
#ifdef WITH_GPIO
#ifdef GPIOD_V2
    if (request) gpiod_line_request_release(request);
#else
    if (requested) gpiod_line_release_bulk(&lines);
    if (device) gpiod_chip_close(device);
#endif
#endif
}

#ifdef WITH_GPIO
static int request_led(const char *path)
{
#ifdef GPIOD_V2
    struct gpiod_chip *chip = gpiod_chip_open(path);
    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *config = gpiod_line_config_new();
    if (chip && settings && config &&
        !gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_OUTPUT) &&
        !gpiod_line_settings_set_output_value(settings, active_low ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE) &&
        !gpiod_line_config_add_line_settings(config, offsets, 3, settings))
        request = gpiod_chip_request_lines(chip, NULL, config);
    gpiod_line_config_free(config);
    gpiod_line_settings_free(settings);
    if (chip) gpiod_chip_close(chip);
    return request ? 0 : -1;
#else
    device = gpiod_chip_open(path);
    if (!device || gpiod_chip_get_lines(device, offsets, 3, &lines)) return -1;
    int off[3] = {active_low, active_low, active_low};
    if (gpiod_line_request_bulk_output(&lines, "er-congestion-led", off)) return -1;
    requested = true;
    return 0;
#endif
}
#endif

static int write_led(int level)
{
    if (mock) {
        fprintf(stderr, "LED mock: %s\n", (const char *[]){"OFF", "GREEN", "YELLOW", "RED"}[level + 1]);
        return 0;
    }
#ifdef WITH_GPIO
#ifdef GPIOD_V2
    enum gpiod_line_value values[3];
    for (int i = 0; i < 3; ++i) values[i] = ((i == level) != active_low) ?
        GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE;
    return gpiod_line_request_set_values(request, values);
#else
    int values[3];
    for (int i = 0; i < 3; ++i) values[i] = (i == level) != active_low;
    return gpiod_line_set_value_bulk(&lines, values);
#endif
#else
    return -1;
#endif
}

static int setup(void)
{
    const char *mode = getenv("ER_LED_MODE");
    if (!mode || !strcmp(mode, "off")) return 0;
    mock = !strcmp(mode, "mock");
    if (mock) return 1;
    const char *chip = getenv("ER_LED_CHIP"), *pins = getenv("ER_LED_LINES"), *polarity = getenv("ER_LED_ACTIVE_LOW");
    char extra;
    if (strcmp(mode, "gpio") || !chip || !*chip || !pins ||
        sscanf(pins, "%u,%u,%u%c", &offsets[0], &offsets[1], &offsets[2], &extra) != 3 ||
        offsets[0] > 100000 || offsets[1] > 100000 || offsets[2] > 100000 ||
        offsets[0] == offsets[1] || offsets[0] == offsets[2] || offsets[1] == offsets[2] ||
        (polarity && strcmp(polarity, "0") && strcmp(polarity, "1"))) {
        fputs("Invalid LED configuration: set mode, chip, distinct GREEN,YELLOW,RED offsets and polarity\n", stderr);
        return -1;
    }
    active_low = polarity && !strcmp(polarity, "1");
#ifdef WITH_GPIO
    if (request_led(chip)) {
        perror("LED GPIO request (check chip, permissions and keypad/bell line conflicts)");
        release_led();
        return -1;
    }
    return 1;
#else
    fputs("Physical LED requires make gpio\n", stderr);
    return -1;
#endif
}

static void *drive_led(void *unused)
{
    (void)unused;
    int previous = -1;
    const struct timespec delay = {.tv_nsec = 100000000};
    while (!atomic_load(&stopping)) {
        int current = core_led_level();
        if (current != previous && write_led(current)) {
            perror("LED GPIO write");
            break;
        }
        previous = current;
        nanosleep(&delay, NULL);
    }
    return NULL;
}

static void stop_led(void)
{
    atomic_store(&stopping, true);
    pthread_join(worker, NULL);
    if (write_led(-1)) perror("LED GPIO off");
    release_led();
}

int led_start(void)
{
    int enabled = setup();
    if (enabled <= 0) return enabled;
    if (pthread_create(&worker, NULL, drive_led, NULL)) {
        release_led();
        fputs("Unable to start LED worker\n", stderr);
        return -1;
    }
    atexit(stop_led);
    return 0;
}

static volatile sig_atomic_t test_stopped;

static void stop_test(int signal_number)
{
    (void)signal_number;
    test_stopped = 1;
}

int led_test(void)
{
    struct sigaction handler = {.sa_handler = stop_test};
    sigemptyset(&handler.sa_mask);
    sigaction(SIGINT, &handler, NULL);
    sigaction(SIGTERM, &handler, NULL);
    if (setup() <= 0) {
        fputs("LED test requires ER_LED_MODE=mock or gpio\n", stderr);
        return EXIT_FAILURE;
    }
    const struct timespec delay = {.tv_sec = 1};
    int result = EXIT_SUCCESS;
    for (int color = 0; color < 3 && !test_stopped; ++color) {
        if (write_led(color)) {
            perror("LED test write");
            result = EXIT_FAILURE;
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (write_led(-1)) result = EXIT_FAILURE;
    release_led();
    return result;
}
