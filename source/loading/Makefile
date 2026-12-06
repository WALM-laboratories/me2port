ROOT := $(abspath ../..)
BUILD := $(ROOT)/build/loading
WEBP_ARCHIVE ?= $(shell $(CC) -print-file-name=libwebp.a)
WEBP_CFLAGS ?=
SDL_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL_LIBS := $(shell pkg-config --libs sdl2)
CFLAGS ?= -O2 -g -Wall -Wextra -Wpedantic

.DEFAULT_GOAL := all
.PHONY: all check check-demo check-media check-startup startup webp-check
all: $(BUILD)/me2-loading-demo
check: check-media check-demo
webp-check:
	@test -f '$(WEBP_ARCHIVE)' || { echo 'Specify WEBP_ARCHIVE=/absolute/path/libwebp.a and matching WEBP_CFLAGS'; exit 1; }

$(BUILD):
	mkdir -p $@

$(BUILD)/test_media: media.c media.h $(ROOT)/tests/loading/test_media.c | $(BUILD) webp-check
	$(CC) $(CFLAGS) -std=c11 -DMEDIA_TEST $(SDL_CFLAGS) $(WEBP_CFLAGS) -I. media.c $(ROOT)/tests/loading/test_media.c $(WEBP_ARCHIVE) $(SDL_LIBS) -lm -o $@

check-media: $(BUILD)/test_media
	@set -eu; tmp=$$(mktemp -d); trap 'rm -r "$$tmp"' EXIT; \
	 PYTHONDONTWRITEBYTECODE=1 python3 $(ROOT)/tests/loading/make_fixture.py "$$tmp/good"; \
	 python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]); p.with_name("bad.wpk").write_bytes(p.read_bytes()[:-1])' "$$tmp/good/loading.wpk"; \
	 SDL_AUDIODRIVER=dummy $(BUILD)/test_media "$$tmp/good/loading.wpk" "$$tmp/good/loading.wav" "$$tmp/good/bad.wpk"

$(BUILD)/korataki.h: $(ROOT)/source/style/korataki.otf | $(BUILD)
	python3 -c 'import pathlib,sys; p=pathlib.Path(sys.argv[1]).read_bytes(); print("static const unsigned char korataki[] = {"); [print(",".join(map(str,p[i:i+24]))+",") for i in range(0,len(p),24)]; print("};")' "$<" > "$@"

$(BUILD)/me2-loading-demo: demo.c view.h status.c status.h media.c media.h $(BUILD)/korataki.h | $(BUILD) webp-check
	$(CC) $(CFLAGS) -std=c11 $(SDL_CFLAGS) $(WEBP_CFLAGS) -I$(BUILD) -I$(ROOT)/reference/linux/third_party demo.c status.c media.c $(WEBP_ARCHIVE) $(SDL_LIBS) -lm -o $@

check-demo: $(BUILD)/me2-loading-demo
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s $(ROOT)/tests/loading -p test_demo.py -v

$(BUILD)/me2-loading-start: demo.c view.h status.c status.h media.c media.h ../startup/child.c ../startup/child.h $(BUILD)/korataki.h | $(BUILD) webp-check
	$(CC) $(CFLAGS) -std=c11 -DME2_STARTUP $(SDL_CFLAGS) $(WEBP_CFLAGS) -I. -I../startup -I$(BUILD) -I$(ROOT)/reference/linux/third_party demo.c status.c media.c ../startup/child.c $(WEBP_ARCHIVE) $(SDL_LIBS) -lm -o $@

startup: $(BUILD)/me2-loading-start

check-startup: $(BUILD)/me2-loading-start
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s $(ROOT)/tests/startup -p test_session.py -v
