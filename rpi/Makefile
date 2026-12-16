CC ?= cc
CFLAGS ?= -O2
WARNINGS = -std=c11 -Wall -Wextra -Wpedantic -Werror -pthread
SOURCES = main.c scheduler.c keypad_filter.c led.c buzzer.c
HEADERS = core.h keypad.h congestion.h led.h buzzer.h

.PHONY: all gpio clean
all: er-core

er-core: $(SOURCES) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(SOURCES) $(LDFLAGS) -lm -o $@

gpio: er-core-gpio

er-core-gpio: $(SOURCES) gpio.c keypad.c $(HEADERS)
	@pkg-config --exists libgpiod || { echo 'libgpiod development package is required'; exit 1; }
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -DWITH_GPIO `pkg-config --atleast-version=2 libgpiod && echo -DGPIOD_V2` `pkg-config --cflags libgpiod` $(SOURCES) gpio.c keypad.c $(LDFLAGS) `pkg-config --libs libgpiod` -lm -o $@

clean:
	rm -f er-core er-core-gpio
