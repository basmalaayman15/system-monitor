
CC      ?= gcc
CFLAGS  ?= -std=gnu11 -O2 -g -Wall -Wextra -Wpedantic -Wshadow
LDLIBS  := -lm
BUILD   := build

.PHONY: all test unit integration clean run gui

all: $(BUILD)/sysmon

$(BUILD)/sysmon: src/main.c src/procfs.c src/procfs.h src/anomaly.c src/anomaly.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/main.c src/procfs.c src/anomaly.c $(LDLIBS)

$(BUILD)/test_procfs: tests/test_procfs.c src/procfs.c src/procfs.h | $(BUILD)
	$(CC) $(CFLAGS) -Isrc -o $@ tests/test_procfs.c src/procfs.c $(LDLIBS)

$(BUILD)/test_anomaly: tests/test_anomaly.c src/anomaly.c src/anomaly.h | $(BUILD)
	$(CC) $(CFLAGS) -Isrc -o $@ tests/test_anomaly.c src/anomaly.c $(LDLIBS)

$(BUILD):
	mkdir -p $(BUILD)

unit: $(BUILD)/test_procfs $(BUILD)/test_anomaly
	./$(BUILD)/test_procfs
	./$(BUILD)/test_anomaly

integration: all
	python3 -m unittest discover -s tests -v

test: unit integration

run: all
	./$(BUILD)/sysmon

gui: all
	python3 gui/server.py

clean:
	rm -rf $(BUILD)
