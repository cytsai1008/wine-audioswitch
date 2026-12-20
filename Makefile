PLUGINS = $(HOME)/Library/Application Support/notproton/plugins
CFLAGS = -O2 -Wall -Wextra -mmacosx-version-min=12.0
FRAMEWORKS = -framework AudioToolbox -framework CoreAudio

wine-audioswitch.dylib: wine-audioswitch.c
	clang $(CFLAGS) -arch arm64 -arch x86_64 -dynamiclib -o $@ $< $(FRAMEWORKS)
	codesign --force --sign - $@

# A stand-in for Wine: test/winecoreaudio.so opens units the way Wine does.
test: wine-audioswitch.dylib
	clang $(CFLAGS) -arch arm64 -arch x86_64 -bundle -o test/winecoreaudio.so test/fakewine.c $(FRAMEWORKS)
	clang $(CFLAGS) -arch arm64 -arch x86_64 -o test/run test/run.c $(FRAMEWORKS)
	WINE_AUDIOSWITCH_DEBUG=1 test/run ./wine-audioswitch.dylib test/winecoreaudio.so
	WINE_AUDIOSWITCH_DEBUG=1 arch -x86_64 test/run ./wine-audioswitch.dylib test/winecoreaudio.so

install: wine-audioswitch.dylib
	mkdir -p "$(PLUGINS)"
	cp wine-audioswitch.dylib wine-audioswitch.conf "$(PLUGINS)/"

clean:
	rm -f wine-audioswitch.dylib test/winecoreaudio.so test/run

.PHONY: test install clean
