# Blood compiles the application, Clang links the native SDL host.
CC = clang
WINDOWS ?= $(if $(filter UCRT64,$(MSYSTEM)),1,0)
PACKAGES = sdl3 sdl3-ttf libavcodec libavformat libavutil libswresample libswscale poppler-glib cairo gio-2.0 libarchive
ifeq ($(WINDOWS),1)
BUILD ?= build-windows
EXE = .exe
LDLIBS += -fuse-ld=lld -mwindows $(BUILD)/ir/blood0.res -lsynchronization -lbcrypt -lws2_32 -lshell32 -lole32 -luuid -lpropsys -lucrt
else
BUILD ?= build
LDLIBS += -pthread
ifeq ($(shell uname),Darwin)
LDLIBS += -framework CoreServices -framework CoreFoundation
else
PACKAGES += gio-unix-2.0
LDLIBS += -ldl
endif
endif
ifneq ($(shell pkg-config --exists librsvg-2.0 && echo yes),)
PACKAGES += librsvg-2.0
CPPFLAGS += -DWB_SVG
endif
CPPFLAGS += -Isrc -I$(BUILD) $(shell pkg-config --cflags $(PACKAGES))
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -MMD -MP
LDLIBS += $(shell pkg-config --libs $(PACKAGES)) -lm
SOURCES := $(wildcard src/*/*.c)
OBJECTS := $(patsubst src/%.c,$(BUILD)/%.o,$(SOURCES))
CORE := $(wildcard src/*/*.blood)
ASSETS := $(patsubst %,$(BUILD)/%,$(wildcard assets/*) config.example.json)
APP := $(BUILD)/workbench$(EXE)
.PHONY: all run check clean
all: $(APP) $(ASSETS)
$(APP): $(OBJECTS) $(BUILD)/core.a
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

ifeq ($(WINDOWS),1)
# Blood 0.0.23 has no COFF staticlib target. Use its Windows LLVM IR and
# embedded manifest, keeping the same in-process C ABI as the Unix build.
$(BUILD)/core.a: $(CORE) package.blood package.lock scripts/windows/ir.mk
	@mkdir -p $(BUILD)
	blood build workbench $(BLOOD_FLAGS) --target x86_64-pc-windows-msvc --emit cdylib --emit-ir -o $(BUILD)/ir
	$(MAKE) -f scripts/windows/ir.mk BUILD=$(BUILD) CC="$(CC)" AR=llvm-ar
$(BUILD)/wb_core.h: scripts/windows/wb_core.h
	@mkdir -p $(@D)
	cp $< $@
.PHONY: portable
portable: all
	bash scripts/windows/runtime.sh "$(BUILD)"
else
$(BUILD)/core.a: $(CORE) package.blood package.lock
	@mkdir -p $(BUILD)
	blood build workbench $(BLOOD_FLAGS) --emit staticlib --emit-header $(BUILD)/wb_core.new.h -o $@
$(BUILD)/wb_core.h: $(BUILD)/core.a
	@cmp -s $(BUILD)/wb_core.new.h $@ || cp $(BUILD)/wb_core.new.h $@
endif
$(BUILD)/%.o: src/%.c $(BUILD)/wb_core.h
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(BUILD)/assets/%: assets/%
	@mkdir -p $(@D)
	cp $< $@
$(BUILD)/config.example.json: config.example.json
	@mkdir -p $(@D)
	cp $< $@
run: all
	$(APP)
check:
	blood test
	blood check
	blood lint
clean:
	@test "$(abspath $(BUILD))" = "$(CURDIR)/build" || test "$(abspath $(BUILD))" = "$(CURDIR)/build-windows" || { echo "Clean a custom BUILD directory manually"; exit 1; }
	rm -rf -- "$(abspath $(BUILD))"
-include $(OBJECTS:.o=.d)

ifeq ($(WINDOWS),0)
PREFIX ?= $(HOME)/.local
APP_ID := io.github.tris790.workbench2
.PHONY: install
install: all
	install -d "$(PREFIX)/bin" "$(PREFIX)/lib/workbench2/assets" "$(PREFIX)/share/applications" "$(PREFIX)/share/icons/hicolor/scalable/apps"
	install -m755 $(APP) "$(PREFIX)/lib/workbench2/workbench"
	install -m644 assets/* "$(PREFIX)/lib/workbench2/assets/"
	install -m644 config.example.json "$(PREFIX)/lib/workbench2/"
	ln -sfn ../lib/workbench2/workbench "$(PREFIX)/bin/workbench2"
	install -m644 packaging/$(APP_ID).svg "$(PREFIX)/share/icons/hicolor/scalable/apps/"
	sed 's|^Exec=workbench2 |Exec="$(PREFIX)/bin/workbench2" |' packaging/$(APP_ID).desktop > "$(PREFIX)/share/applications/$(APP_ID).desktop"
endif
