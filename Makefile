CC = gcc

CPPFLAGS += -Iinclude

CFLAGS += -std=c11 -O2 -g \
          -Wall -Wextra -Wpedantic \
          -Wshadow -Wstrict-prototypes

THREAD_FLAGS = -pthread

SOURCES = $(wildcard src/*.c)
HEADERS = $(wildcard include/*.h)
OBJECTS = $(patsubst src/%.c,build/%.o,$(SOURCES))

TARGET = build/logforge
TEST_DIR = build/tests

TEST_CFLAGS = $(CFLAGS) -Werror -UNDEBUG
SANITIZER_FLAGS = -O1 -fsanitize=address,undefined \
                  -fno-omit-frame-pointer

TEST_BINARIES = \
    $(TEST_DIR)/test_log_parser \
    $(TEST_DIR)/test_log_task \
    $(TEST_DIR)/test_log_reader

SANITIZER_BINARIES = \
    $(TEST_DIR)/test_log_parser_san \
    $(TEST_DIR)/test_log_task_san \
    $(TEST_DIR)/test_log_reader_san

.PHONY: all clean test test-sanitize

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(THREAD_FLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -c $< -o $@

$(TEST_DIR):
	@mkdir -p $@

$(TEST_DIR)/test_log_parser: src/log_parser.c tests/test_log_parser.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_task: src/log_parser.c src/log_task.c tests/test_log_task.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_reader: src/log_parser.c src/log_task.c src/log_reader.c tests/test_log_reader.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_parser_san: src/log_parser.c tests/test_log_parser.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_task_san: src/log_parser.c src/log_task.c tests/test_log_task.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

$(TEST_DIR)/test_log_reader_san: src/log_parser.c src/log_task.c src/log_reader.c tests/test_log_reader.c $(HEADERS) | $(TEST_DIR)
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(SANITIZER_FLAGS) $(THREAD_FLAGS) $(filter %.c,$^) -o $@

test: $(TEST_BINARIES)
	@echo "========== PARSER TESTS =========="
	@./$(TEST_DIR)/test_log_parser
	@echo
	@echo "========== TASK TESTS =========="
	@./$(TEST_DIR)/test_log_task
	@echo
	@echo "========== READER TESTS =========="
	@./$(TEST_DIR)/test_log_reader
	@echo
	@echo "All LogForge tests passed."

test-sanitize: $(SANITIZER_BINARIES)
	@echo "========== PARSER SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
	 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	 ./$(TEST_DIR)/test_log_parser_san
	@echo
	@echo "========== TASK SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
	 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	 ./$(TEST_DIR)/test_log_task_san
	@echo
	@echo "========== READER SANITIZER TESTS =========="
	@ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
	 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	 ./$(TEST_DIR)/test_log_reader_san
	@echo
	@echo "All sanitizer tests passed."

clean:
	rm -rf build
