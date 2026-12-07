QCC      ?= qcc -Vgcc_ntox86_64
CFLAGS   := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -I qnx/common
BUILD_DIR := build

TARGETS := $(BUILD_DIR)/sentinel_node $(BUILD_DIR)/protocol_layout

.PHONY: all clean

all: $(TARGETS)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/sentinel_node: qnx/common/sentinel_node.c qnx/common/sentinel_protocol.h qnx/common/sentinel_trace.h | $(BUILD_DIR)
	$(QCC) $(CFLAGS) -o $@ qnx/common/sentinel_node.c

$(BUILD_DIR)/protocol_layout: tests/protocol_layout.c qnx/common/sentinel_protocol.h | $(BUILD_DIR)
	$(QCC) $(CFLAGS) -o $@ tests/protocol_layout.c

clean:
	rm -f $(TARGETS)
