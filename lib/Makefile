# Build reusable proshivkaOS userland libraries as static archives.
CC ?= cc
AR ?= ar
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -ffreestanding -fno-stack-protector -fno-builtin
BUILD_DIR ?= ../build/userland-host/lib
INCLUDE_DIR ?= ../userland/include

CPPFLAGS += -I$(INCLUDE_DIR) -I.. -I../net -I../net/ssh

JSON_OBJ := $(BUILD_DIR)/json.o
INI_OBJ := $(BUILD_DIR)/ini.o
WEBSOCKET_OBJ := $(BUILD_DIR)/websocket.o
NET_OBJ := $(BUILD_DIR)/net.o
TLS_API_OBJ := $(BUILD_DIR)/tls_api.o
TLS_ENTROPY_OBJ := $(BUILD_DIR)/tls_entropy_user.o
TLS_ENGINE_OBJ := $(BUILD_DIR)/tls_engine.o
TLS_SHA2_OBJ := $(BUILD_DIR)/tls_sha2.o
TLS_ED25519_OBJ := $(BUILD_DIR)/tls_ed25519.o
TLS_CHACHAPOLY_OBJ := $(BUILD_DIR)/tls_chachapoly.o

.PHONY: all clean
all: $(BUILD_DIR)/libjson.a $(BUILD_DIR)/libini.a \
     $(BUILD_DIR)/libwebsocket.a $(BUILD_DIR)/libtls.a $(BUILD_DIR)/libnet.a

$(BUILD_DIR):
	mkdir -p $@

$(JSON_OBJ): libjson/json.c $(INCLUDE_DIR)/proshivkaos/json.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(INI_OBJ): libini/ini.c $(INCLUDE_DIR)/proshivkaos/ini.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(WEBSOCKET_OBJ): libwebsocket/websocket.c $(INCLUDE_DIR)/proshivkaos/websocket.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(NET_OBJ): libnet/net.c $(INCLUDE_DIR)/proshivkaos/net.h $(INCLUDE_DIR)/proshivkaos/syscall.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_API_OBJ): libtls/tls_api.c $(INCLUDE_DIR)/proshivkaos/tls.h ../net/tls.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_ENTROPY_OBJ): libtls/entropy_user.c ../net/entropy.h $(INCLUDE_DIR)/proshivkaos/syscall.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_ENGINE_OBJ): ../net/tls.c ../net/tls.h ../net/entropy.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_SHA2_OBJ): ../net/ssh/sha2.c ../net/ssh/sha2.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_ED25519_OBJ): ../net/ssh/ed25519.c ../net/ssh/ed25519.h ../net/ssh/sha2.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TLS_CHACHAPOLY_OBJ): ../net/ssh/chachapoly.c ../net/ssh/chachapoly.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/libjson.a: $(JSON_OBJ)
	$(AR) rcs $@ $^

$(BUILD_DIR)/libini.a: $(INI_OBJ)
	$(AR) rcs $@ $^

$(BUILD_DIR)/libwebsocket.a: $(WEBSOCKET_OBJ)
	$(AR) rcs $@ $^

$(BUILD_DIR)/libtls.a: $(TLS_API_OBJ) $(TLS_ENTROPY_OBJ) $(TLS_ENGINE_OBJ) $(TLS_SHA2_OBJ) $(TLS_ED25519_OBJ) $(TLS_CHACHAPOLY_OBJ)
	$(AR) rcs $@ $^

$(BUILD_DIR)/libnet.a: $(NET_OBJ)
	$(AR) rcs $@ $^

clean:
	rm -f $(JSON_OBJ) $(INI_OBJ) $(WEBSOCKET_OBJ) $(NET_OBJ) \
	      $(TLS_API_OBJ) $(TLS_ENTROPY_OBJ) $(TLS_ENGINE_OBJ) $(TLS_SHA2_OBJ) \
	      $(TLS_ED25519_OBJ) $(TLS_CHACHAPOLY_OBJ) \
	      $(BUILD_DIR)/libjson.a $(BUILD_DIR)/libini.a \
	      $(BUILD_DIR)/libwebsocket.a $(BUILD_DIR)/libtls.a $(BUILD_DIR)/libnet.a
