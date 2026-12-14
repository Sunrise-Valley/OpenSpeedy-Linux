VERSION := $(strip $(shell cat VERSION 2>/dev/null || echo 0.6.2))
APP_ID := io.github.sunrisevalley.OpenSpeedyLinux

CC ?= gcc
CFLAGS ?= -Wall -Wextra -O2 -fPIC -std=c11
CPPFLAGS = -D_GNU_SOURCE -Iinclude
LDLIBS = -lrt -ldl -lpthread -lm

SRC_DIR = src
INC_DIR = include
BUILD_DIR = build
TEST_DIR = tests

TESTS = $(BUILD_DIR)/test_sleep $(BUILD_DIR)/test_time \
        $(BUILD_DIR)/test_hooks $(BUILD_DIR)/test_dynamic

.PHONY: all clean test install release appimage portable

all: $(BUILD_DIR)/libopenspeedy.so $(BUILD_DIR)/speedctl $(TESTS)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# libopenspeedy.so — LD_PRELOAD library
$(BUILD_DIR)/libopenspeedy.so: $(SRC_DIR)/libopenspeedy.c $(INC_DIR)/openspeedy.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -shared -o $@ $< $(LDLIBS)

# speedctl — CLI controller
$(BUILD_DIR)/speedctl: $(SRC_DIR)/speedctl.c $(INC_DIR)/openspeedy.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDLIBS)

# Test programs
$(BUILD_DIR)/test_sleep: $(TEST_DIR)/test_sleep.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDLIBS)

$(BUILD_DIR)/test_time: $(TEST_DIR)/test_time.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDLIBS)

$(BUILD_DIR)/test_hooks: $(TEST_DIR)/test_hooks.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDLIBS)

$(BUILD_DIR)/test_dynamic: $(TEST_DIR)/test_dynamic.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDLIBS)

test: all
	@bash $(TEST_DIR)/run_tests.sh

clean:
	rm -rf $(BUILD_DIR)

# Install to system (needs sudo or INSTALL_DIR override)
install: all
	INSTALL_DIR="$${INSTALL_DIR:-/usr/local}" VERSION="$(VERSION)" bash gui/install.sh

# Build release tarball
RELEASE_NAME = openspeedy-linux-v$(VERSION)
release: all
	@rm -rf /tmp/openspeedy-release
	@mkdir -p /tmp/openspeedy-release/$(RELEASE_NAME)
	@cp $(BUILD_DIR)/libopenspeedy.so $(BUILD_DIR)/speedctl \
	    gui/openspeedy-gui gui/openspeedy gui/$(APP_ID).desktop \
	    gui/icons/$(APP_ID).svg gui/icons/$(APP_ID).png \
	    VERSION README.md LICENSE \
	    /tmp/openspeedy-release/$(RELEASE_NAME)/
	@mkdir -p /tmp/openspeedy-release/$(RELEASE_NAME)/docs/screenshots
	@cp docs/Hooked-Functions.md docs/Logging.md \
	    /tmp/openspeedy-release/$(RELEASE_NAME)/docs/
	@cp docs/screenshots/*.png \
	    /tmp/openspeedy-release/$(RELEASE_NAME)/docs/screenshots/
	@chmod +x /tmp/openspeedy-release/$(RELEASE_NAME)/openspeedy-gui
	@chmod +x /tmp/openspeedy-release/$(RELEASE_NAME)/openspeedy
	@cd /tmp/openspeedy-release && tar czf $(RELEASE_NAME).tar.gz $(RELEASE_NAME)/
	@echo "Release: /tmp/openspeedy-release/$(RELEASE_NAME).tar.gz"
	@ls -lh /tmp/openspeedy-release/$(RELEASE_NAME).tar.gz

# Build portable single-file executable (AppImage)
appimage: all
	bash packaging/build-appimage.sh

portable: appimage
