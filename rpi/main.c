#define _POSIX_C_SOURCE 200809L
#include "core.h"
#include "led.h"
#include "buzzer.h"

#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static pthread_t thread;
static sem_t client_slots;
static const char *core_key;
static volatile sig_atomic_t listener_fd = -1;

static void stop_listener(int signal_number)
{
    (void)signal_number;
    int fd = listener_fd;
    listener_fd = -1;
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
}

static void *clock_loop(void *unused)
{
    (void)unused;
    const struct timespec interval = { .tv_nsec = 250000000 };
    for (;;) {
        nanosleep(&interval, NULL);
        submit_event(TIMER, NULL, NULL);
    }
    return NULL;
}

static const char *setting(const char *name, const char *fallback)
{
    const char *value = getenv(name);
    return value && *value ? value : fallback;
}

static int number(const char *value, int minimum, int maximum)
{
    char *end;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (errno || !*value || *end || n < minimum || n > maximum) {
        fprintf(stderr, "Invalid numeric setting: %s\n", value);
        exit(EXIT_FAILURE);
    }
    return (int)n;
}

static int open_listener(const char *host, const char *port)
{
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM };
    struct addrinfo *addresses;
    int error = getaddrinfo(host, port, &hints, &addresses);
    if (error) {
        fprintf(stderr, "%s\n", gai_strerror(error));
        return -1;
    }
    int listener = -1;
    for (struct addrinfo *address = addresses; address; address = address->ai_next) {
        listener = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (listener < 0) continue;
        int enabled = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
        if (!bind(listener, address->ai_addr, address->ai_addrlen) && !listen(listener, 32)) break;
        close(listener);
        listener = -1;
    }
    freeaddrinfo(addresses);
    return listener;
}

static bool authorized(char **line)
{
    if (!*core_key) return true;
    char *separator = strchr(*line, '\t');
    size_t length = strlen(core_key);
    if (!separator || (size_t)(separator - *line) != length) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < length; ++i)
        difference |= (unsigned char)(*line)[i] ^ (unsigned char)core_key[i];
    *line = separator + 1;
    return difference == 0;
}

static void send_reply(int fd, char *reply)
{
    size_t length = strlen(reply);
    reply[length++] = '\n';
    for (size_t sent = 0; sent < length;) {
        ssize_t count = send(fd, reply + sent, length - sent, 0);
        if (count <= 0) return;
        sent += (size_t)count;
    }
}

static void serve_client(int fd)
{
    const struct timeval deadline = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &deadline, sizeof(deadline));
    FILE *client = fdopen(fd, "r");
    if (!client) {
        close(fd);
        return;
    }
    char line[LINE_SIZE];
    if (fgets(line, sizeof(line), client)) {
        size_t end = strcspn(line, "\r\n");
        bool complete = line[end] != '\0';
        line[end] = '\0';
        char *command = line;
        char reply[REPLY_SIZE + 1];
        if (!complete) strcpy(reply, "{\"error\":\"invalid\"}");
        else if (!authorized(&command)) strcpy(reply, "{\"error\":\"key\"}");
        else if (!strcmp(command, "BELL")) submit_event(DEMO_BELL, NULL, reply);
        else submit_event(NETWORK, command, reply);
        send_reply(fd, reply);
    }
    fclose(client);
}

static void *client_loop(void *argument)
{
    int fd = *(int *)argument;
    free(argument);
    serve_client(fd);
    sem_post(&client_slots);
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--led-test")) return led_test();
    if (argc == 2 && !strcmp(argv[1], "--buzzer-test")) return buzzer_test();
    if (argc != 1) { fputs("Usage: er-core [--led-test | --buzzer-test]\n", stderr); return EXIT_FAILURE; }
    const char *host = setting("ER_BIND", "127.0.0.1");
    const char *port = setting("ER_CORE_PORT", "7100");
    const char *chip = getenv("ER_GPIO_CHIP");
    int timeout = number(setting("ER_ACK_TIMEOUT", "30"), 1, 3600);
    int walk_seconds = number(setting("ER_DEMO_WALK_SECONDS", "6"), 1, 30);
    core_key = setting("ER_CORE_KEY", "");
    size_t key_length = strlen(core_key);
    bool loopback = !strcmp(host, "127.0.0.1") || !strcmp(host, "::1") || !strcmp(host, "localhost");
    if ((key_length || !loopback) && (key_length < 32 || key_length > 128 ||
        strspn(core_key, "0123456789abcdefABCDEF") != key_length)) {
        fputs("ER_CORE_KEY must contain 32–128 hexadecimal characters for a LAN listener\n", stderr);
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN);
    int listener = open_listener(host, port);
    if (listener < 0) {
        perror("listen");
        return EXIT_FAILURE;
    }
    listener_fd = listener;
    struct sigaction stop = {.sa_handler = stop_listener};
    sigemptyset(&stop.sa_mask);
    sigaction(SIGINT, &stop, NULL);
    sigaction(SIGTERM, &stop, NULL);
    bool demo = !strcmp(setting("ER_DEMO", "0"), "1");
    int cooldown = number(setting("ER_REAPER_COOLDOWN_MS", "5000"), 1000, 60000);
    int duration = number(setting("ER_REAPER_ATTACK_MS", "800"), 600, 1000);
    core_start(timeout, walk_seconds, demo, cooldown, duration);
    if (sem_init(&client_slots, 0, 32)) return EXIT_FAILURE;
    if (pthread_create(&thread, NULL, clock_loop, NULL)) return EXIT_FAILURE;
    if (chip && *chip) {
#ifdef WITH_GPIO
        unsigned line = number(setting("ER_GPIO_LINE", "17"), 0, 100000);
        unsigned debounce = number(setting("ER_GPIO_DEBOUNCE_MS", "150"), 1, 10000);
        if (gpio_start(chip, line, debounce)) return EXIT_FAILURE;
#else
        fputs("ER_GPIO_CHIP requires make gpio\n", stderr);
        return EXIT_FAILURE;
#endif
    }
    if (demo && !strcmp(setting("ER_KEYPAD_ENABLE", "0"), "1")) {
#ifdef WITH_GPIO
        const char *keypad_chip = setting("ER_KEYPAD_CHIP", chip && *chip ? chip : "/dev/gpiochip0");
        unsigned bell_line = chip && *chip ? number(setting("ER_GPIO_LINE", "17"), 0, 100000) : 0;
        if (keypad_start(keypad_chip, chip, bell_line)) submit_keypad_status(KEYPAD_ERROR);
        else atexit(keypad_stop);
#else
        submit_keypad_status(KEYPAD_ERROR);
#endif
    }
    if (led_start()) return EXIT_FAILURE;
    buzzer_start();
    printf("ER Core listening on %s:%s, ack timeout %ds\n", host, port, timeout);
    fflush(stdout);
    while (listener_fd >= 0) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            if (listener_fd < 0) break;
            if (errno == EINTR) continue;
            perror("accept");
            return EXIT_FAILURE;
        }
        if (sem_trywait(&client_slots)) {
            close(fd);
            continue;
        }
        int *client = malloc(sizeof(*client));
        if (!client) {
            sem_post(&client_slots);
            close(fd);
            continue;
        }
        *client = fd;
        pthread_t worker;
        if (pthread_create(&worker, NULL, client_loop, client)) {
            sem_post(&client_slots);
            free(client);
            close(fd);
        } else {
            pthread_detach(worker);
        }
    }
    return EXIT_SUCCESS;
}
