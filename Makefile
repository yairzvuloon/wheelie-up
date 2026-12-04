CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
SDL_CFLAGS := $(shell pkg-config --cflags sdl3)
SDL_LIBS   := $(shell pkg-config --libs sdl3)

BIN := build/wheelieup
SRC := src/main.c src/sim.c src/art.c src/fx.c src/audio.c src/save.c

$(BIN): $(SRC) src/sim.h src/art.h src/fx.h src/audio.h src/save.h Makefile
	@mkdir -p build
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -o $@ $(SRC) $(SDL_LIBS) -lm

run: $(BIN)
	./$(BIN)

test: $(BIN)
	./$(BIN) --selftest

snapshot: $(BIN)
	./$(BIN) --snapshot build

# A double-clickable Mac app with SDL bundled inside (ad-hoc signed, for this Mac).
APP := build/Wheelie Up.app
SDL_LIBDIR := $(shell pkg-config --variable=libdir sdl3)

app: $(BIN) mac/Info.plist
	rm -rf "build/Wheelie Up.app" build/WheelieUp.iconset
	mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Frameworks" "$(APP)/Contents/Resources" build/WheelieUp.iconset
	cp mac/Info.plist "$(APP)/Contents/Info.plist"
	cp $(BIN) "$(APP)/Contents/MacOS/wheelieup"
	cp $(SDL_LIBDIR)/libSDL3.0.dylib "$(APP)/Contents/Frameworks/libSDL3.0.dylib"
	chmod u+w "$(APP)/Contents/Frameworks/libSDL3.0.dylib"
	install_name_tool -id @rpath/libSDL3.0.dylib "$(APP)/Contents/Frameworks/libSDL3.0.dylib"
	old=$$(otool -L $(BIN) | awk '/libSDL3/ {print $$1}'); \
	  install_name_tool -change "$$old" @rpath/libSDL3.0.dylib "$(APP)/Contents/MacOS/wheelieup"
	for p in $$(otool -l "$(APP)/Contents/MacOS/wheelieup" | awk '/LC_RPATH/ {getline; getline; print $$2}'); do \
	  install_name_tool -delete_rpath "$$p" "$(APP)/Contents/MacOS/wheelieup"; \
	done
	install_name_tool -add_rpath @executable_path/../Frameworks "$(APP)/Contents/MacOS/wheelieup"
	./$(BIN) --icon build/icon.bmp
	sips -s format png build/icon.bmp --out build/icon.png >/dev/null
	for s in 16 32 128 256 512; do \
	  sips -z $$s $$s build/icon.png --out build/WheelieUp.iconset/icon_$${s}x$${s}.png >/dev/null; \
	  d=$$((s * 2)); sips -z $$d $$d build/icon.png --out build/WheelieUp.iconset/icon_$${s}x$${s}@2x.png >/dev/null; \
	done
	iconutil -c icns build/WheelieUp.iconset -o "$(APP)/Contents/Resources/WheelieUp.icns"
	codesign --force --sign - "$(APP)/Contents/Frameworks/libSDL3.0.dylib"
	codesign --force --sign - "$(APP)"
	@echo "built $(APP)"

clean:
	rm -rf build

.PHONY: run test snapshot app clean
