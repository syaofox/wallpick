include config.mk

all: wallpick

wallpick: wallpick.c config.h stb_image.h
	${CC} ${CFLAGS} -o $@ $< ${LDFLAGS}

config.h:
	cp config.def.h $@

stb_image.h:
	curl -sL https://raw.githubusercontent.com/nothings/stb/master/stb_image.h -o $@

clean:
	rm -f wallpick config.h

install: all
	mkdir -p ${DESTDIR}${PREFIX}/bin
	cp -f wallpick ${DESTDIR}${PREFIX}/bin
	chmod 755 ${DESTDIR}${PREFIX}/bin/wallpick

uninstall:
	rm -f ${DESTDIR}${PREFIX}/bin/wallpick

dist: clean
	mkdir -p wallpick-${VERSION}
	cp -f LICENSE Makefile config.mk config.def.h wallpick.c stb_image.h wallpick-${VERSION}
	tar -cf wallpick-${VERSION}.tar wallpick-${VERSION}
	gzip wallpick-${VERSION}.tar
	rm -rf wallpick-${VERSION}

.PHONY: all clean install uninstall dist
