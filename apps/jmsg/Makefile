ROOT := $(abspath ../..)
ARCH ?= x86_64
# The top-level Makefile passes its selected ELF cross-compiler here.
APP_CC ?= x86_64-elf-gcc
APP_READELF ?= x86_64-elf-readelf
APP_NM ?= x86_64-elf-nm
HOST_CC ?= cc
OUT_DIR := $(ROOT)/build/userland-$(ARCH)/apps
LIB_DIR := $(ROOT)/build/userland-$(ARCH)/lib
TARGET := $(OUT_DIR)/jmsg.elf

APP_CFLAGS := -m64 -mcmodel=small -std=gnu11 -O2 -Wall -Wextra -Werror \
              -ffreestanding -fno-builtin -fno-stack-protector \
              -fno-pic -fno-pie -mno-red-zone -I$(ROOT)/userland/include
APP_LDFLAGS := -m64 -nostdlib -static -no-pie -Wl,--build-id=none \
               -Wl,-e,_start

SOURCES := cli.c client.c protocol.c support.c
OBJECTS := $(addprefix $(OUT_DIR)/,$(SOURCES:.c=.o)) $(OUT_DIR)/start.o
LIB_FILES := $(LIB_DIR)/libnet.a $(LIB_DIR)/libwebsocket.a \
             $(LIB_DIR)/libtls.a $(LIB_DIR)/libjson.a $(LIB_DIR)/libini.a
LIBS := -L$(LIB_DIR) -lnet -lwebsocket -ltls -ljson -lini

.PHONY: all clean check test
all: $(TARGET)

$(OUT_DIR):
	mkdir -p $@

$(OUT_DIR)/%.o: %.c | $(OUT_DIR)
	$(APP_CC) $(APP_CFLAGS) -c $< -o $@

$(OUT_DIR)/start.o: start.S | $(OUT_DIR)
	$(APP_CC) -m64 -fno-pic -fno-pie -c $< -o $@

$(TARGET): $(OBJECTS) $(LIB_FILES)
	$(APP_CC) $(APP_LDFLAGS) -o $@ $(OBJECTS) $(LIBS) -lgcc
	@echo "jmsg ELF: $@"

test: | $(OUT_DIR)
	$(HOST_CC) -std=gnu11 -O1 -g -Wall -Wextra -Werror -I$(ROOT)/userland/include \
	    tests/test_protocol.c protocol.c $(ROOT)/lib/libjson/json.c -o $(OUT_DIR)/test-protocol
	$(OUT_DIR)/test-protocol

check: $(TARGET)
	@$(APP_READELF) -h $(TARGET) | grep -q 'Type:.*EXEC'
	@$(APP_READELF) -l $(TARGET) | grep -q 'LOAD'
	@if $(APP_NM) -u $(TARGET) | grep -q .; then echo 'unresolved symbols remain' >&2; exit 1; fi
	@echo 'jmsg ELF link check: OK'

clean:
	rm -rf $(OUT_DIR)
