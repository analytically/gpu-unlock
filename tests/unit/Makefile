# SPDX-License-Identifier: GPL-2.0-only
# Host tests for the parts of the module that are not hardware I/O.
# SRC points at the module sources, so the same tests can run against a
# checkout of another branch.
SRC ?= ../../kernel/gpu_unlock
CC ?= cc
CFLAGS ?= -O1 -g -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter
# The module sources are kernel code: no -Wextra field-initialiser pedantry.
MODCFLAGS ?= -O1 -g -std=gnu11 -Wall -Werror -Wno-missing-field-initializers
BUILD := build
MODULES := layout_610 payload gfw_eval prep_610 vbios_610 recipes status

.PHONY: all check clean
all: $(BUILD)/test

$(BUILD)/test: $(BUILD)/test_gpu_unlock.o $(addprefix $(BUILD)/,$(addsuffix .o,$(MODULES)))
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_gpu_unlock.o: test_gpu_unlock.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(SRC) -c -o $@ $<

$(BUILD)/%.o: $(SRC)/%.c | $(BUILD)
	$(CC) $(MODCFLAGS) -I$(SRC) -c -o $@ $<

$(BUILD):
	mkdir -p $@

check: all
	./$(BUILD)/test
	python3 -m unittest discover -p 'test_*.py' -v

clean:
	rm -rf $(BUILD)
