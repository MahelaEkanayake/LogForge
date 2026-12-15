CC = gcc

CPPFLAGS += -Iinclude

CFLAGS += -std=c11 -O2 -g \
          -Wall -Wextra -Wpedantic \
          -Wshadow -Wstrict-prototypes

THREAD_FLAGS = -pthread

SOURCES = $(wildcard src/*.c)
OBJECTS = $(patsubst src/%.c,build/%.o,$(SOURCES))

TARGET = build/logforge

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(THREAD_FLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -c $< -o $@

clean:
	rm -rf build
