CFLAGS ?= -O2 -Wall -Wextra
hud: hud.c
	$(CC) $(CFLAGS) -o $@ $< $(shell pkg-config --cflags --libs sdl3 sdl3-ttf) -lm
clean:
	rm -f hud
