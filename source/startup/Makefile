ROOT := $(abspath ../..)
REF := $(ROOT)/reference
BUILD := $(ROOT)/build/startup
IMAGES ?= $(BUILD)/images
CPPFLAGS += -I$(REF)/runtime -I$(REF)/runtime/khr -I$(REF)/settings -I.
CFLAGS ?= -O2 -g
GENOPT ?= -O0
FLAGS := -fwrapv -fno-strict-aliasing
LDLIBS := -lm -ldl -pthread
WINDOW_CFLAGS := $(shell pkg-config --cflags sdl2 x11 wayland-client)
WINDOW_LIBS := $(shell pkg-config --libs sdl2 x11 wayland-client)
LOADING := $(ROOT)/source/loading
LOADING_BUILD := $(ROOT)/build/loading
WEBP_ARCHIVE ?= $(shell $(CC) -print-file-name=libwebp.a)
WEBP_CFLAGS ?=
LOADING_O := $(addprefix $(BUILD)/loading/,view.o media.o status.o wayland_view.o)
LOADING_HEADERS := $(wildcard $(LOADING)/*.h)

DONOR := rt rt_fp cpu_profile hle_win32 hle_sys hle_fs hle_mod hle_thread hle_seh hle_exe hle_vmem hle_d3d9_cmd gearmass sm3_glsl hle_hb hle_input hle_al
DONOR_O := $(addprefix $(BUILD)/runtime/,$(addsuffix .o,$(DONOR))) $(BUILD)/runtime/hle_d3d9.o $(BUILD)/runtime/ini.o $(BUILD)/runtime/me1settings.o
DONOR_H := $(wildcard $(REF)/runtime/*.h) $(wildcard $(REF)/settings/*.h)
ADAPTED := $(addprefix $(BUILD)/runtime/,$(addsuffix .o,rt hle_vmem hle_fs hle_sys hle_win32 hle_exe hle_thread hle_seh hle_input))
GUEST_MODULES := me2 crt cpp pxcuda pxc pxcook pxl nxcook pxext umbra physxdevice
GENERATED := $(foreach m,$(GUEST_MODULES),$(wildcard $(IMAGES)/$(m)/*.c))
GAME_O := $(patsubst $(IMAGES)/%.c,$(BUILD)/guest/%.o,$(GENERATED))
MEDIA_MODULES := cudart nvtt binkw32
MEDIA_GENERATED := $(foreach m,$(MEDIA_MODULES),$(wildcard $(IMAGES)/$(m)/*.c))
MEDIA_O := $(patsubst $(IMAGES)/%.c,$(BUILD)/guest/%.o,$(MEDIA_GENERATED))
MEDIA_GAME ?= $(ROOT)/game
MEDIA_VERIFY := $(ROOT)/tests/startup/verify_media_compat.py
MEDIA_FIXTURES := $(ROOT)/tests/startup/fixtures
LOCAL := runner.c modules.c events.c shell_argv.c pe_resource.c power_info.c physx_probe.c native_window.c audio.c

.PHONY: all check-runner check-physxdevice generated-check media-compat media-generated-check media-fixtures check-media-compat
all: $(BUILD)/me2-runner

media-compat: $(BUILD)/me2-runner-media-compat

media-fixtures: $(BUILD)/test-task5-iat $(BUILD)/test-task5-attached

# Fresh overlay and outputs; read the ordinary generated images without changing them.
# An optional GAME_O override must be a complete matching set of existing base guest objects.
check-media-compat:
	@mkdir -p '$(BUILD)'
	+@set -eu; work=$$(mktemp -d '$(abspath $(BUILD))/media-check.XXXXXX'); \
	 echo "Task 5 verification: $$work"; \
	 python3 -B '$(MEDIA_VERIFY)' stage '$(abspath $(IMAGES))' "$$work/images" '$(abspath $(MEDIA_GAME))' $(GUEST_MODULES); \
	 $(MAKE) BUILD="$$work/build" LOADING_BUILD="$$work/loading" IMAGES="$$work/images" all media-compat media-fixtures; \
	 python3 -B '$(MEDIA_VERIFY)' run "$$work" "$$work/build" "$$work/images" '$(abspath $(MEDIA_GAME))' $(words $(GUEST_MODULES))

media-generated-check: generated-check
	@for mod in $(MEDIA_MODULES); do test -r '$(IMAGES)'/$$mod/module.c && test -r '$(IMAGES)'/$$mod/image.bin && test -r '$(IMAGES)'/$$mod/imports.json || { echo "Missing generated $$mod in $(IMAGES); run tools/startup/prepare_compat_dlls.py"; exit 1; }; done

generated-check:
	@for mod in $(GUEST_MODULES); do test -r '$(IMAGES)'/$$mod/module.c && test -r '$(IMAGES)'/$$mod/image.bin || { echo "Missing generated $$mod in $(IMAGES)"; exit 1; }; done

$(BUILD)/runtime/%.o: $(REF)/runtime/%.c $(DONOR_H)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) -c $< -o $@

$(ADAPTED): $(BUILD)/runtime/%.o: $(BUILD)/runtime/%.c $(DONOR_H) events.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) -c $< -o $@

$(BUILD)/runtime/hle_exe.o: user32_compat.inc imm32_compat.inc
$(BUILD)/runtime/hle_thread.o: winsock_events.inc winsock_compat.inc winsock_receive.inc ntdll_compat.inc compat_guest.h
$(BUILD)/runtime/hle_sys.o: system_dlls.inc compat_guest.h
$(BUILD)/runtime/rt.o: compat_guest.h
$(addprefix $(BUILD)/runtime/,$(addsuffix .o,hle_vmem hle_fs hle_win32 hle_exe hle_seh)): kernel_compat.inc compat_guest.h
$(BUILD)/runtime/hle_exe.o: system_compat.inc
$(BUILD)/runtime/hle_win32.o: console_compat.inc

$(ADAPTED:.o=.c): $(BUILD)/runtime/%.c: $(REF)/runtime/%.c adapt_runtime.py
	@mkdir -p $(@D)
	python3 adapt_runtime.py $< $@

$(BUILD)/runtime/hle_d3d9.c: $(REF)/runtime/hle_d3d9.c instrument_d3d.py
	@mkdir -p $(@D)
	python3 instrument_d3d.py $< $@

D3D_PRESENT_HEADERS := $(addprefix $(BUILD)/runtime/,hle_d3d9_gl.h hle_d3d9_vk.h)
$(D3D_PRESENT_HEADERS): $(BUILD)/runtime/%.h: $(REF)/runtime/%.h instrument_d3d.py
	@mkdir -p $(@D)
	python3 instrument_d3d.py $< $@

$(BUILD)/runtime/hle_d3d9.o: $(BUILD)/runtime/hle_d3d9.c $(D3D_PRESENT_HEADERS) $(DONOR_H) events.h native_window.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) -c $< -o $@

$(BUILD)/runtime/ini.o $(BUILD)/runtime/me1settings.o: $(BUILD)/runtime/%.o: $(REF)/settings/%.c $(DONOR_H)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) -c $< -o $@

$(BUILD)/guest/%.o: $(IMAGES)/%.c $(REF)/runtime/rt.h
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(GENOPT) $(FLAGS) -w -c $< -o $@

$(LOADING_BUILD)/korataki.h: $(ROOT)/source/style/korataki.otf
	$(MAKE) -C $(LOADING) BUILD=$(LOADING_BUILD) $@

$(BUILD)/loading/view.o: $(LOADING)/demo.c $(LOADING_HEADERS) $(LOADING_BUILD)/korataki.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(WINDOW_CFLAGS) -DME2_LOADING_VIEW_ONLY -I$(LOADING_BUILD) -I$(REF)/linux/third_party -c $< -o $@

$(BUILD)/loading/%.o: $(LOADING)/%.c $(LOADING_HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(WINDOW_CFLAGS) $(WEBP_CFLAGS) -c $< -o $@

$(BUILD)/test-runner: $(LOCAL) $(DONOR_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h $(ROOT)/tests/startup/compat_fixture.inc $(ROOT)/tests/startup/task3_fixture.inc $(ROOT)/tests/startup/task3_host_fixture.inc $(ROOT)/tests/startup/task3_recv_fixture.inc $(ROOT)/tests/startup/console_fixture.inc
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) -DSTARTUP_TEST $(LOCAL) $(DONOR_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -Wl,--wrap=gethostbyname_r,--wrap=gethostbyaddr_r,--wrap=recvmsg,--wrap=pthread_cond_wait,--wrap=SDL_SetRelativeMouseMode -o $@

$(BUILD)/me2-runner: $(LOCAL) $(DONOR_O) $(GAME_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h | generated-check
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) $(LOCAL) $(DONOR_O) $(GAME_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -o $@

$(BUILD)/me2-runner-media-compat: $(LOCAL) $(DONOR_O) $(GAME_O) $(MEDIA_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h | media-generated-check
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) -DSTARTUP_MEDIA_COMPAT $(LOCAL) $(DONOR_O) $(GAME_O) $(MEDIA_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -o $@

MEDIA_TEST_DEPS := $(LOCAL) $(DONOR_O) $(GAME_O) $(MEDIA_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h compat_guest.h
$(BUILD)/test-task5-iat: $(MEDIA_FIXTURES)/test_task5_iat.c $(MEDIA_FIXTURES)/task5_iat_rows.inc $(MEDIA_TEST_DEPS) | media-generated-check
$(BUILD)/test-task5-attached: $(MEDIA_FIXTURES)/test_task5_attached.c $(addprefix $(MEDIA_FIXTURES)/,test_nvtt_compat.c test_bink_pan.c nvtt_bink_guest.h) $(MEDIA_TEST_DEPS) | media-generated-check
$(BUILD)/test-task5-iat $(BUILD)/test-task5-attached:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) -DSTARTUP_MEDIA_COMPAT $< $(filter-out runner.c,$(LOCAL)) $(DONOR_O) $(GAME_O) $(MEDIA_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -o $@

.PHONY: check-ntdll
$(BUILD)/test-ntdll-guest $(BUILD)/test-ntdll-guest-media: $(MEDIA_FIXTURES)/test_ntdll_guest.c $(LOCAL) $(DONOR_O) $(GAME_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h compat_guest.h | generated-check
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) $(NTDLL_MEDIA_FLAGS) $< $(filter-out runner.c,$(LOCAL)) $(DONOR_O) $(GAME_O) $(NTDLL_MEDIA_OBJECTS) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -Wl,--wrap=pthread_cond_wait -o $@
$(BUILD)/test-ntdll-guest-media: NTDLL_MEDIA_FLAGS := -DSTARTUP_MEDIA_COMPAT
$(BUILD)/test-ntdll-guest-media: NTDLL_MEDIA_OBJECTS := $(MEDIA_O)
$(BUILD)/test-ntdll-guest-media: $(MEDIA_O) | media-generated-check

check-ntdll: $(BUILD)/test-ntdll-guest $(BUILD)/test-ntdll-guest-media
	@set -eu; docs=$$(mktemp -d '$(abspath $(BUILD))/ntdll-docs.XXXXXX'); \
	 trap 'rmdir "$$docs"' EXIT; \
	 for fixture in $^; do timeout 30s "$$fixture" '$(abspath $(IMAGES))' "$$docs"; done

.PHONY: check-audio
$(BUILD)/test-audio-guest: $(MEDIA_FIXTURES)/test_audio_guest.c $(LOCAL) audio.h $(DONOR_O) $(GAME_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h compat_guest.h | generated-check
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) $< $(filter-out runner.c,$(LOCAL)) $(DONOR_O) $(GAME_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -o $@

check-audio: $(BUILD)/test-audio-guest
	@set -eu; docs=$$(mktemp -d '$(abspath $(BUILD))/audio-docs.XXXXXX'); \
	 trap 'rmdir "$$docs"' EXIT; \
	 SDL_AUDIODRIVER=dummy timeout 60s '$<' '$(abspath $(IMAGES))' "$$docs"

check-runner: $(BUILD)/test-runner
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s $(ROOT)/tests/startup -p test_runner.py -v
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s $(ROOT)/tests/startup -p test_import_audit.py -v

$(BUILD)/test-physxdevice-guest: $(MEDIA_FIXTURES)/test_physxdevice_guest.c $(LOCAL) $(DONOR_O) $(GAME_O) $(LOADING_O) $(LOADING_HEADERS) modules.h events.h physx_probe.h native_window.h | generated-check
	$(CC) $(CPPFLAGS) $(CFLAGS) $(FLAGS) $(WINDOW_CFLAGS) -I$(LOADING) $< $(filter-out runner.c,$(LOCAL)) $(DONOR_O) $(GAME_O) $(LOADING_O) $(WEBP_ARCHIVE) $(LDLIBS) $(WINDOW_LIBS) -Wl,--wrap=rt_call -o $@

check-physxdevice: $(BUILD)/test-physxdevice-guest
	@set -eu; docs=$$(mktemp -d '$(abspath $(BUILD))/physxdevice-docs.XXXXXX'); \
	 trap 'rmdir "$$docs"' EXIT; \
	 timeout 30s '$<' '$(ROOT)/game' '$(abspath $(IMAGES))' "$$docs"
