# Blood compiles the application, Clang links the native SDL host.
CC = clang
WINDOWS ?= $(if $(filter UCRT64,$(MSYSTEM)),1,0)
PACKAGES = sdl3 sdl3-ttf libavcodec libavformat libavutil libswresample libswscale poppler-glib cairo zlib pangocairo gio-2.0 libarchive
ifeq ($(WINDOWS),1)
BUILD ?= build-windows
EXE = .exe
RESOURCES := $(BUILD)/icon.res
LDLIBS += -fuse-ld=lld -mwindows $(BUILD)/ir/blood0.res -lsynchronization -lbcrypt -lws2_32 -lshell32 -luser32 -lgdi32 -lole32 -luuid -lpropsys -lucrt
else
BUILD ?= build
LDLIBS += -pthread
ifeq ($(shell uname),Darwin)
LDLIBS += -framework CoreServices -framework CoreFoundation -framework CoreGraphics -framework AppKit -lobjc
else
PACKAGES += gio-unix-2.0 wayland-client xcb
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
ASSETS := $(patsubst %,$(BUILD)/%,$(wildcard assets/*.ttf) assets/OFL.txt config.example.json)
APP := $(BUILD)/workbench$(EXE)
.PHONY: all run check clean
all: $(APP) $(ASSETS)
$(APP): $(OBJECTS) $(BUILD)/core.a $(RESOURCES)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

ifeq ($(WINDOWS),1)
all: $(BUILD)/workbench2.exe
$(BUILD)/workbench2.exe: scripts/windows/launcher.c
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -O2 -Wall -Wextra -fuse-ld=lld $< -ladvapi32 -o $@
ifeq ($(MSYSTEM),UCRT64)
all: $(BUILD)/.runtime
$(BUILD)/.runtime: $(APP) $(BUILD)/workbench2.exe scripts/windows/runtime.sh
	bash scripts/windows/runtime.sh "$(BUILD)" runtime
	touch "$@"
endif
$(BUILD)/icon.res: assets/packaging/workbench.rc assets/packaging/workbench.ico
	@mkdir -p $(@D)
	llvm-rc -fo $@ $<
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

.PHONY: install
install: all
ifeq ($(WINDOWS),1)
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$$(cygpath -aw scripts/windows/install.ps1)" "$$(cygpath -aw "$(BUILD)")"
else
	bash scripts/install-linux.sh "$(BUILD)" "$(PREFIX)"
endif

.PHONY: check-documents
check-documents: all $(BUILD)/test-canvas $(BUILD)/test-cursors
	$(BUILD)/test-canvas
	$(BUILD)/test-cursors
	python3 scripts/test-documents.py $(APP)
	python3 scripts/tests/markdown.py $(APP)

$(BUILD)/test-canvas: scripts/tests/canvas.c $(filter $(BUILD)/canvas/%,$(OBJECTS)) $(BUILD)/preview/inspect.o $(BUILD)/preview/media.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@
$(BUILD)/test-cursors: scripts/tests/cursors.c $(filter $(BUILD)/markdown/%,$(OBJECTS)) $(BUILD)/core/syntax.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@
