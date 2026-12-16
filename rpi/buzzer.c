#define _POSIX_C_SOURCE 200809L
#include "buzzer.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef WITH_GPIO
#include <gpiod.h>
#ifdef GPIOD_V2
static struct gpiod_line_request *output;
#else
static struct gpiod_chip *device;
static struct gpiod_line *output;
#endif
#endif

#define GROUPS 12
#define SHORT_MS 200

struct tone {
    int64_t until;
    enum buzzer_kind kind;
    int id;
};

static pthread_t worker;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed;
static atomic_bool enabled;
static bool stopping, mock, active_low;
static unsigned line;
static int duration_ms;
static struct tone urgent[GROUPS];
static struct { int id, phase; unsigned group; int64_t until; } ambulance;
static const char *const kinds[] = {
    "gpio", "sos", "staff", "ambulance", "red", "observation", "assessment", "test"
};

static int64_t milliseconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void release_line(void)
{
#ifdef WITH_GPIO
#ifdef GPIOD_V2
    if (output) gpiod_line_request_release(output);
#else
    if (output) gpiod_line_release(output);
    if (device) gpiod_chip_close(device);
#endif
    output = NULL;
#endif
}

#ifdef WITH_GPIO
static int request_line(const char *path)
{
#ifdef GPIOD_V2
    struct gpiod_chip *chip = gpiod_chip_open(path);
    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *config = gpiod_line_config_new();
    if (chip && settings && config &&
        !gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_OUTPUT) &&
        !gpiod_line_settings_set_output_value(settings, active_low ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE) &&
        !gpiod_line_config_add_line_settings(config, &line, 1, settings))
        output = gpiod_chip_request_lines(chip, NULL, config);
    if (config) gpiod_line_config_free(config);
    if (settings) gpiod_line_settings_free(settings);
    if (chip) gpiod_chip_close(chip);
#else
    device = gpiod_chip_open(path);
    struct gpiod_line *candidate = device ? gpiod_chip_get_line(device, line) : NULL;
    if (candidate && !gpiod_line_request_output(candidate, "er-emergency-buzzer", active_low)) output = candidate;
#endif
    return output ? 0 : -1;
}
#endif

static int set_output(bool on, struct tone tone)
{
    bool high = on != active_low;
    if (mock) {
        fprintf(stderr, "Buzzer mock: %s kind=%s id=%d t_ms=%" PRId64 " level=%d\n",
                on ? "ON" : "OFF", kinds[tone.kind], tone.id, milliseconds(), high);
        return 0;
    }
#ifdef WITH_GPIO
#ifdef GPIOD_V2
    return gpiod_line_request_set_value(output, line, high ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE);
#else
    return gpiod_line_set_value(output, high);
#endif
#else
    return -1;
#endif
}

static const char *setting(const char *name, const char *fallback)
{
    const char *value = getenv(name);
    return value && *value ? value : fallback;
}

static bool number(const char *value, unsigned minimum, unsigned maximum, unsigned *out)
{
    if (*value < '0' || *value > '9') return false;
    char *end;
    errno = 0;
    unsigned long n = strtoul(value, &end, 10);
    if (errno || *end || n < minimum || n > maximum) return false;
    *out = (unsigned)n;
    return true;
}

#ifdef WITH_GPIO
static bool shares_chip(const char *a, const char *b)
{
    if (!*b) return false;
    if (!strcmp(a, b)) return true;
    struct stat first, second;
    return !stat(a, &first) && !stat(b, &second) &&
           S_ISCHR(first.st_mode) && S_ISCHR(second.st_mode) && first.st_rdev == second.st_rdev;
}

static bool includes_line(const char *value)
{
    for (const char *part = value; *part;) {
        char *end;
        unsigned long offset = strtoul(part, &end, 10);
        if (end == part || (*end && *end != ',')) return false;
        if (offset == line) return true;
        part = *end ? end + 1 : end;
    }
    return false;
}

static bool conflicts(const char *chip)
{
    const char *bell_chip = setting("ER_GPIO_CHIP", "");
    if (shares_chip(chip, bell_chip) && includes_line(setting("ER_GPIO_LINE", "17"))) return true;
    if (!strcmp(setting("ER_DEMO", "0"), "1") && !strcmp(setting("ER_KEYPAD_ENABLE", "0"), "1") &&
        shares_chip(chip, setting("ER_KEYPAD_CHIP", *bell_chip ? bell_chip : "/dev/gpiochip0")) &&
        (includes_line(setting("ER_KEYPAD_ROWS", "5,6,13,19")) ||
         includes_line(setting("ER_KEYPAD_COLS", "12,16,20,21")))) return true;
    return !strcmp(setting("ER_LED_MODE", "off"), "gpio") &&
           shares_chip(chip, setting("ER_LED_CHIP", "")) && includes_line(setting("ER_LED_LINES", ""));
}
#endif

static int setup(void)
{
    const char *mode = setting("ER_BUZZER_MODE", "off");
    if (!strcmp(mode, "off")) return 0;
    mock = !strcmp(mode, "mock");
    unsigned polarity, time;
    if ((!mock && strcmp(mode, "gpio")) ||
        !number(setting("ER_BUZZER_ACTIVE_LOW", "0"), 0, 1, &polarity) ||
        !number(setting("ER_BUZZER_DURATION_MS", "1000"), 1, 60000, &time) ||
        (!mock && !number(setting("ER_BUZZER_LINE", ""), 0, 100000, &line))) {
        fputs("Buzzer disabled: invalid mode, polarity, duration or GPIO line\n", stderr);
        return -1;
    }
    active_low = polarity != 0;
    duration_ms = (int)time;
    if (mock) return 1;
#ifdef WITH_GPIO
    const char *path = setting("ER_BUZZER_CHIP", "/dev/gpiochip0");
    if (conflicts(path)) {
        fputs("Buzzer disabled: GPIO overlaps with the keypad, bell or LED\n", stderr);
        return -1;
    }
    if (request_line(path)) {
        perror("Buzzer disabled: GPIO request");
        release_line();
        return -1;
    }
    return 1;
#else
    fputs("Buzzer disabled: GPIO mode requires make gpio\n", stderr);
    return -1;
#endif
}

static struct tone latest_urgent(void)
{
    struct tone next = {0};
    for (unsigned i = 0; i < GROUPS; ++i)
        if (urgent[i].until >= next.until && urgent[i].until) next = urgent[i];
    return next;
}

void buzzer_submit(enum buzzer_kind kind, int id, unsigned group)
{
    if (!atomic_load(&enabled) || group >= GROUPS) return;
    pthread_mutex_lock(&mutex);
    int64_t now = milliseconds();
    if (kind != BUZZER_AMBULANCE) {
        urgent[group] = (struct tone){now + duration_ms, kind, id};
        ambulance.phase = 0;
    } else if (latest_urgent().until <= now && !ambulance.phase) {
        ambulance.id = id;
        ambulance.group = group;
        ambulance.phase = 1;
        ambulance.until = now + SHORT_MS;
    }
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&mutex);
}

void buzzer_cancel(unsigned groups)
{
    if (!atomic_load(&enabled)) return;
    pthread_mutex_lock(&mutex);
    for (unsigned i = 0; i < GROUPS; ++i)
        if (groups & (1u << i)) urgent[i] = (struct tone){0};
    if (groups & (1u << ambulance.group)) ambulance.phase = 0;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&mutex);
}

static void *drive(void *unused)
{
    (void)unused;
    bool on = false;
    struct tone previous = {.kind = BUZZER_TEST};
    pthread_mutex_lock(&mutex);
    while (!stopping) {
        int64_t now = milliseconds();
        struct tone next = latest_urgent();
        bool wanted = next.until > now;
        if (!wanted) next.until = 0;
        if (!wanted && ambulance.phase) {
            if (now >= ambulance.until) {
                if (++ambulance.phase == 4) ambulance.phase = 0;
                else ambulance.until = now + SHORT_MS;
            }
            if (ambulance.phase) {
                next = (struct tone){ambulance.until, BUZZER_AMBULANCE, ambulance.id};
                wanted = ambulance.phase != 2;
            }
        }
        if (on != wanted) {
            if (wanted) previous = next;
            pthread_mutex_unlock(&mutex);
            if (set_output(wanted, wanted ? next : previous)) {
                perror("Buzzer disabled: GPIO write");
                atomic_store(&enabled, false);
                set_output(false, previous);
                return NULL;
            }
            on = wanted;
            pthread_mutex_lock(&mutex);
            continue;
        }
        if (wanted) previous = next;
        if (next.until) {
            struct timespec deadline = {.tv_sec = next.until / 1000, .tv_nsec = next.until % 1000 * 1000000};
            pthread_cond_timedwait(&changed, &mutex, &deadline);
        } else {
            pthread_cond_wait(&changed, &mutex);
        }
    }
    pthread_mutex_unlock(&mutex);
    if (on && set_output(false, previous)) perror("Buzzer GPIO off");
    return NULL;
}

static void stop(void)
{
    pthread_mutex_lock(&mutex);
    atomic_store(&enabled, false);
    stopping = true;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&mutex);
    pthread_join(worker, NULL);
    release_line();
}

void buzzer_start(void)
{
    if (setup() <= 0) return;
    pthread_condattr_t attr;
    int error = pthread_condattr_init(&attr);
    if (!error) {
        error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
        if (!error) error = pthread_cond_init(&changed, &attr);
        pthread_condattr_destroy(&attr);
    }
    if (error || pthread_create(&worker, NULL, drive, NULL)) {
        fputs("Buzzer disabled: could not start worker\n", stderr);
        release_line();
        return;
    }
    atomic_store(&enabled, true);
    atexit(stop);
}

static volatile sig_atomic_t test_stopping;

static void stop_test(int signal_number)
{
    (void)signal_number;
    test_stopping = 1;
}

static void test_wait(int ms)
{
    struct timespec delay = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    while (!test_stopping && nanosleep(&delay, &delay) && errno == EINTR) {}
}

int buzzer_test(void)
{
    struct sigaction handler = {.sa_handler = stop_test};
    sigemptyset(&handler.sa_mask);
    sigaction(SIGINT, &handler, NULL);
    sigaction(SIGTERM, &handler, NULL);
    if (setup() <= 0) {
        fputs("Buzzer test requires ER_BUZZER_MODE=mock or gpio\n", stderr);
        return EXIT_FAILURE;
    }
    int result = EXIT_SUCCESS;
    for (int pulse = 0; pulse < 3 && !test_stopping; ++pulse) {
        struct tone tone = {.kind = pulse ? BUZZER_AMBULANCE : BUZZER_TEST, .id = pulse ? 2 : 1};
        int error = set_output(true, tone);
        if (!error) test_wait(pulse ? SHORT_MS : duration_ms);
        if (set_output(false, tone) || error) {
            perror("Buzzer test GPIO write");
            result = EXIT_FAILURE;
            break;
        }
        if (pulse < 2) test_wait(SHORT_MS);
    }
    release_line();
    return result;
}
