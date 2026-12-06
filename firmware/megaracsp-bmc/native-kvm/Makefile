CROSS_COMPILE ?= arm-linux-gnueabi-
CC := $(CROSS_COMPILE)gcc
HOST_CC ?= gcc
CFLAGS ?= -Os -std=c11 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror -Wshadow
LDFLAGS ?= -static
FIRMWARE_ROOT ?= ../partitions/50_root

BUILD_DIR := build
SERVER_DIR := server
PROGRAMS := ast2500-jpeg-capture iusb-hid-diag ami-kvm-server ami-power-helper
BINARIES := $(addprefix $(BUILD_DIR)/,$(PROGRAMS))

SERVER_SRCS := \
	$(SERVER_DIR)/util.c \
	$(SERVER_DIR)/hid_keymap.c \
	$(SERVER_DIR)/video.c \
	$(SERVER_DIR)/input_iusb.c \
	$(SERVER_DIR)/host_ctl.c \
	$(SERVER_DIR)/vmedia_scsi.c \
	$(SERVER_DIR)/vmedia_source.c \
	$(SERVER_DIR)/vmedia.c \
	$(SERVER_DIR)/ws.c \
	$(SERVER_DIR)/rfb.c \
	$(SERVER_DIR)/http_parse.c \
	$(SERVER_DIR)/http.c \
	$(SERVER_DIR)/main.c

SERVER_HDRS := \
	ami_abi.h \
	$(SERVER_DIR)/util.h \
	$(SERVER_DIR)/hid_keymap.h \
	$(SERVER_DIR)/video.h \
	$(SERVER_DIR)/input_iusb.h \
	$(SERVER_DIR)/host_ctl.h \
	$(SERVER_DIR)/vmedia_scsi.h \
	$(SERVER_DIR)/vmedia_source.h \
	$(SERVER_DIR)/vmedia.h \
	$(SERVER_DIR)/ws.h \
	$(SERVER_DIR)/rfb.h \
	$(SERVER_DIR)/http_parse.h \
	$(SERVER_DIR)/http.h

SERVER_OBJS := $(patsubst $(SERVER_DIR)/%.c,$(BUILD_DIR)/server/%.o,$(SERVER_SRCS))

.PHONY: all clean check test

all: $(BINARIES)

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/server:
	mkdir -p $@

$(BUILD_DIR)/ast2500-jpeg-capture: ast2500-jpeg-capture.c ami_abi.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ ast2500-jpeg-capture.c

$(BUILD_DIR)/iusb-hid-diag: iusb-hid-diag.c ami_abi.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ iusb-hid-diag.c

$(BUILD_DIR)/server/%.o: $(SERVER_DIR)/%.c $(SERVER_HDRS) | $(BUILD_DIR)/server
	$(CC) $(CFLAGS) -pthread -I. -I$(SERVER_DIR) -c -o $@ $<

$(BUILD_DIR)/ami-kvm-server: $(SERVER_OBJS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -pthread $(LDFLAGS) -o $@ $(SERVER_OBJS)

$(BUILD_DIR)/libipmi.so.3: libipmi-stub.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -fPIC -nostdlib -shared -Wl,-soname,libipmi.so.3 -o $@ libipmi-stub.c

$(BUILD_DIR)/ami-power-helper: ami-power-helper.c ami-power-helper-start.S $(BUILD_DIR)/libipmi.so.3 | $(BUILD_DIR)
	$(CC) $(CFLAGS) -fno-stack-protector -fno-builtin -fPIC -c -o $(BUILD_DIR)/ami-power-helper.o ami-power-helper.c
	$(CC) -fPIC -c -o $(BUILD_DIR)/ami-power-helper-start.o ami-power-helper-start.S
	$(CROSS_COMPILE)ld -o $@ -e _start -dynamic-linker /lib/ld-linux.so.3 \
		--allow-shlib-undefined -rpath /usr/local/lib:/usr/lib:/lib \
		-L$(BUILD_DIR) \
		$(BUILD_DIR)/ami-power-helper-start.o $(BUILD_DIR)/ami-power-helper.o -l:libipmi.so.3

test: | $(BUILD_DIR)
	$(HOST_CC) -O1 -g -std=c11 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror -Wshadow -pthread -fsanitize=address,undefined \
		-I$(SERVER_DIR) -o $(BUILD_DIR)/protocol_test \
		$(SERVER_DIR)/protocol_test.c \
		$(SERVER_DIR)/util.c \
		$(SERVER_DIR)/hid_keymap.c \
		$(SERVER_DIR)/http_parse.c \
		$(SERVER_DIR)/vmedia_scsi.c \
		$(SERVER_DIR)/vmedia_source.c \
		$(SERVER_DIR)/ws.c
	./$(BUILD_DIR)/protocol_test

check: $(BUILD_DIR)/ami-kvm-server $(BUILD_DIR)/ami-power-helper test
	file $(BUILD_DIR)/ami-kvm-server $(BUILD_DIR)/ami-power-helper
	sh -n run-ami-kvm-with-videocap.sh

clean:
	rm -rf $(BUILD_DIR)
