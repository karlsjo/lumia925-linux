# Lumia 925 programs in C. Built natively on the phone (gcc + the -dev packages from apk):
#   make -C /root/lumia-c && make -C /root/lumia-c install
# GUI apps use lumia-ui (lui.c): Xlib + XInput2 + Cairo + Pango + librsvg, no GTK (fast start).
CFLAGS ?= -O2 -Wall -Wno-unused-parameter
PREFIX ?= /usr/local
LUI_PKGS = x11 xi cairo-xlib pangocairo librsvg-2.0 gio-2.0 gdk-pixbuf-2.0
LUI_CFLAGS = $(shell pkg-config --cflags $(LUI_PKGS))
LUI_LIBS = $(shell pkg-config --libs $(LUI_PKGS))

PROGS = lumia-wifi lumia-switcher lumia-maximize lumia-emby lumia-volkeys lumia-autoscreen lumia-prio lumia-gauge lumia-powerkey lumia-touchd lumia-map

all: $(PROGS)

lui.o: lui.c lui.h
	$(CC) $(CFLAGS) $(LUI_CFLAGS) -c -o $@ lui.c

lumia-wifi: lumia-wifi.c lui.o lui.h
	$(CC) $(CFLAGS) $(LUI_CFLAGS) -o $@ lumia-wifi.c lui.o $(LUI_LIBS)

lumia-switcher: lumia-switcher.c lui.o lui.h
	$(CC) $(CFLAGS) $(LUI_CFLAGS) -o $@ lumia-switcher.c lui.o $(LUI_LIBS)

lumia-map: lumia-map.c lui.o lui.h
	$(CC) $(CFLAGS) $(LUI_CFLAGS) $(shell pkg-config --cflags libcurl) -o $@ lumia-map.c lui.o $(LUI_LIBS) $(shell pkg-config --libs libcurl) -lqrtr -lm

lumia-maximize: lumia-maximize.c
	$(CC) $(CFLAGS) -o $@ lumia-maximize.c $(shell pkg-config --libs x11)

lumia-emby: lumia-emby.c lui.o lui.h
	$(CC) $(CFLAGS) $(LUI_CFLAGS) $(shell pkg-config --cflags json-glib-1.0 libcurl) -o $@ lumia-emby.c lui.o $(LUI_LIBS) $(shell pkg-config --libs json-glib-1.0 libcurl)

lumia-volkeys: lumia-volkeys.c
	$(CC) $(CFLAGS) -o $@ lumia-volkeys.c $(shell pkg-config --libs alsa)

lumia-autoscreen: lumia-autoscreen.c
	$(CC) $(CFLAGS) -o $@ lumia-autoscreen.c $(shell pkg-config --libs x11 xscrnsaver)

lumia-prio: lumia-prio.c
	$(CC) $(CFLAGS) -o $@ lumia-prio.c $(shell pkg-config --libs x11)

lumia-gauge: lumia-gauge.c
	$(CC) $(CFLAGS) -o $@ lumia-gauge.c -lm

lumia-powerkey: lumia-powerkey.c
	$(CC) $(CFLAGS) -o $@ lumia-powerkey.c

lumia-touchd: lumia-touchd.c
	$(CC) $(CFLAGS) -o $@ lumia-touchd.c -lm

install: all
	install -m 755 $(PROGS) $(PREFIX)/bin/

clean:
	rm -f $(PROGS) *.o
