#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_reader.h"


/*
 * Allocation and getline fault injection for reader error-path tests.
 * These wrappers are inactive unless a test explicitly arms them.
 */
static size_t wrapped_malloc_calls;
static size_t fail_on_wrapped_malloc_call;
static int fail_next_calloc;
static int fail_next_getline_with_enomem;

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size)
{
    wrapped_malloc_calls++;

    if (fail_on_wrapped_malloc_call != 0 &&
        wrapped_malloc_calls == fail_on_wrapped_malloc_call) {
        errno = ENOMEM;
        return NULL;
    }

    return __real_malloc(size);
}

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (fail_next_calloc) {
        fail_next_calloc = 0;
        errno = ENOMEM;
        return NULL;
    }

    return __real_calloc(count, size);
}

ssize_t __real_getline(char **lineptr, size_t *capacity, FILE *stream);
ssize_t __wrap_getline(char **lineptr, size_t *capacity, FILE *stream)
{
    if (fail_next_getline_with_enomem) {
        fail_next_getline_with_enomem = 0;
        errno = ENOMEM;
        return -1;
    }

    return __real_getline(lineptr, capacity, stream);
}


static int create_temp_file(
    char *path,
    size_t path_size,
    const char *contents,
    size_t length)
{
    const char template[] = "/tmp/logforge-reader-XXXXXX";

    if (path_size < sizeof(template)) {
        return -1;
    }

    memcpy(path, template, sizeof(template));

    int fd = mkstemp(path);

    if (fd == -1) {
        return -1;
    }

    FILE *file = fdopen(fd, "wb");

    if (file == NULL) {
        close(fd);
        unlink(path);
        return -1;
    }

    size_t written = fwrite(contents, 1, length, file);
    int close_status = fclose(file);

    if (written != length || close_status != 0) {
        unlink(path);
        return -1;
    }

    return 0;
}


static void test_open_invalid_arguments(void)
{
    log_reader_t *reader = NULL;

    assert(log_reader_open(NULL, &reader) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(reader == NULL);

    assert(log_reader_open("", &reader) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(reader == NULL);

    assert(log_reader_open("data/sample.log", NULL) ==
           LOG_READER_INVALID_ARGUMENT);

    printf("[PASS] Invalid open arguments\n");
}


static void test_open_nonexistent_file(void)
{
    char path[128];

    snprintf(
        path,
        sizeof(path),
        "/tmp/logforge-missing-%ld",
        (long)getpid()
    );

    unlink(path);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) ==
           LOG_READER_OPEN_FAILED);

    assert(reader == NULL);

    printf("[PASS] Nonexistent file handling\n");
}


static void test_empty_file(void)
{
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(path, sizeof(path), "", 0) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;

    assert(log_reader_next(reader, &task) == LOG_READER_EOF);

    assert(task == NULL);
    assert(log_reader_line_number(reader) == 0);

    /* EOF remains stable on subsequent reads. */
    assert(log_reader_next(reader, &task) == LOG_READER_EOF);
    assert(task == NULL);
    assert(log_reader_line_number(reader) == 0);

    log_reader_close(reader);
    unlink(path);

    printf("[PASS] Empty file handling\n");
}


static void test_valid_invalid_and_recovery(void)
{
    const char *contents =
        "2026-12-18T10:00:00Z|INFO|auth|First message\n"
        "this is an invalid record\n"
        "2026-12-18T10:00:02Z|ERROR|database|Third message";

    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *first_task = NULL;
    log_task_t *task = NULL;

    // Read the first valid record.
    assert(log_reader_next(reader, &first_task) == LOG_READER_OK);

    assert(first_task != NULL);

    assert(strcmp(
        first_task->record.message,
        "First message"
    ) == 0);

    assert(log_reader_line_number(reader) == 1);

    assert(log_reader_next(reader, &task) ==
           LOG_READER_INVALID_RECORD);

    assert(task == NULL);

    assert(log_reader_line_number(reader) == 2);

    // The first task must remain valid.
    assert(strcmp(
        first_task->record.message,
        "First message"
    ) == 0);

    // Continue reading after the invalid record.
    assert(log_reader_next(reader, &task) == LOG_READER_OK);

    assert(task != NULL);

    assert(strcmp(
        task->record.message,
        "Third message"
    ) == 0);

    assert(task->record.level == LOG_ERROR);

    assert(log_reader_line_number(reader) == 3);

    // Preserve ownership of the third task while checking EOF.
    log_task_t *eof_task = NULL;

    assert(log_reader_next(reader, &eof_task) == LOG_READER_EOF);

    assert(eof_task == NULL);

    // The first task still owns its independent buffer.
    assert(strcmp(
        first_task->record.message,
        "First message"
    ) == 0);

    // Release both successfully created tasks.
    destroy_log_task(first_task);
    destroy_log_task(task);

    // Release reader-owned resources.
    log_reader_close(reader);

    // Remove the temporary file.
    unlink(path);

    printf("[PASS] Valid records, invalid records and recovery\n");
}


static void test_crlf_handling(void)
{
    const char *contents =
        "2026-12-18T10:00:00Z|INFO|auth|CRLF message\r\n";

    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;

    assert(log_reader_next(reader, &task) == LOG_READER_OK);

    assert(strcmp(task->record.message, "CRLF message") == 0);

    destroy_log_task(task);

    log_reader_close(reader);
    unlink(path);

    printf("[PASS] CRLF handling\n");
}

static void test_embedded_null_byte(void)
{
    const char contents[] =
        "2026-12-18T10:00:00Z|INFO|auth|Visible\0Hidden\n"
        "2026-12-18T10:00:01Z|INFO|auth|Next valid record\n";

    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        sizeof(contents) - 1
    ) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;

    // The first record contains an embedded null byte.
    assert(log_reader_next(reader, &task) ==
           LOG_READER_INVALID_RECORD);

    assert(task == NULL);
    assert(log_reader_line_number(reader) == 1);

    // The reader must recover and process the next record.
    assert(log_reader_next(reader, &task) == LOG_READER_OK);

    assert(task != NULL);

    assert(strcmp(
        task->record.message,
        "Next valid record"
    ) == 0);

    assert(log_reader_line_number(reader) == 2);

    destroy_log_task(task);

    log_task_t *eof_task = NULL;

    assert(log_reader_next(reader, &eof_task) == LOG_READER_EOF);

    assert(eof_task == NULL);

    log_reader_close(reader);
    unlink(path);

    printf("[PASS] Embedded null-byte handling\n");
}


static void test_long_line(void)
{
    const char *prefix =
        "2026-12-18T10:00:00Z|INFO|testing|";

    const size_t message_length = 5000;
    const size_t prefix_length = strlen(prefix);

    size_t content_length = prefix_length + message_length;

    char *contents = malloc(content_length + 1);

    assert(contents != NULL);

    memcpy(contents, prefix, prefix_length);

    memset(contents + prefix_length, 'A', message_length);

    contents[content_length] = '\0';

    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        content_length
    ) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;

    /* Read the 5000-character record. */
    assert(log_reader_next(reader, &task) == LOG_READER_OK);

    assert(task != NULL);

    assert(strlen(task->record.message) == message_length);
    assert(task->record.message[0] == 'A');
    assert(task->record.message[message_length - 1] == 'A');

    /* Read again to verify EOF. */
    log_task_t *eof_task = NULL;

    assert(log_reader_next(reader, &eof_task) == LOG_READER_EOF);

    assert(eof_task == NULL);

    /* Release the successfully returned task. */
    destroy_log_task(task);

    log_reader_close(reader);
    unlink(path);

    free(contents);

    printf("[PASS] Long line handling\n");
}


static void test_output_pointer_contract(void)
{
    const char *contents =
        "2026-12-18T10:00:00Z|INFO|auth|Output pointer test\n";

    const char *valid_input =
        "2026-12-18T10:00:01Z|INFO|auth|Existing task";

    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path,
        sizeof(path),
        contents,
        strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;

    assert(log_reader_open(path, &reader) == LOG_READER_OK);
    assert(reader != NULL);

    /* Opening into an occupied output slot must not lose the reader. */
    log_reader_t *original_reader = reader;

    assert(log_reader_open(path, &reader) == LOG_READER_INVALID_ARGUMENT);
    assert(reader == original_reader);

    /* Reading into an occupied task slot must preserve that task. */
    log_task_t *existing_task = create_log_task(valid_input);

    assert(existing_task != NULL);

    log_task_t *task_out = existing_task;

    assert(log_reader_next(reader, &task_out) == LOG_READER_INVALID_ARGUMENT);
    assert(task_out == existing_task);
    assert(log_reader_line_number(reader) == 0);

    destroy_log_task(existing_task);
    task_out = NULL;

    /* The rejected call did not consume the first file line. */
    assert(log_reader_next(reader, &task_out) == LOG_READER_OK);
    assert(task_out != NULL);
    assert(strcmp(task_out->record.message, "Output pointer test") == 0);
    assert(log_reader_line_number(reader) == 1);

    destroy_log_task(task_out);
    log_reader_close(reader);
    unlink(path);

    printf("[PASS] Output pointer ownership contract\n");
}


static void test_reader_structure_allocation_failure(void)
{
    const char *contents =
        "2026-12-20T10:00:00Z|INFO|reader|Reader allocation test\n";
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;
    fail_next_calloc = 1;

    assert(log_reader_open(path, &reader) == LOG_READER_NO_MEMORY);
    assert(reader == NULL);
    assert(fail_next_calloc == 0);

    /* A subsequent open must still succeed after the injected failure. */
    assert(log_reader_open(path, &reader) == LOG_READER_OK);
    assert(reader != NULL);

    log_task_t *task = NULL;
    assert(log_reader_next(reader, &task) == LOG_READER_OK);
    assert(task != NULL);
    assert(strcmp(task->record.message, "Reader allocation test") == 0);

    destroy_log_task(task);
    log_reader_close(reader);
    assert(unlink(path) == 0);

    puts("[PASS] Reader structure allocation failure");
}


static void test_getline_allocation_failure(void)
{
    const char *contents =
        "2026-12-20T10:00:00Z|INFO|reader|Retry after getline ENOMEM\n";
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;
    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;
    fail_next_getline_with_enomem = 1;

    assert(log_reader_next(reader, &task) == LOG_READER_NO_MEMORY);
    assert(task == NULL);
    assert(log_reader_line_number(reader) == 0);
    assert(fail_next_getline_with_enomem == 0);

    /* The injected failure did not consume input; retry should work. */
    assert(log_reader_next(reader, &task) == LOG_READER_OK);
    assert(task != NULL);
    assert(strcmp(task->record.message, "Retry after getline ENOMEM") == 0);
    assert(log_reader_line_number(reader) == 1);

    destroy_log_task(task);
    log_reader_close(reader);
    assert(unlink(path) == 0);

    puts("[PASS] getline ENOMEM is reported and reader can retry");
}


static void run_reader_task_allocation_failure(void)
{
    const char *contents =
        "2026-12-20T10:00:00Z|INFO|reader|Task allocation test\n";
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, strlen(contents)
    ) == 0);

    log_reader_t *reader = NULL;
    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;
    wrapped_malloc_calls = 0;
    fail_on_wrapped_malloc_call = 1U;

    log_reader_status_t status = log_reader_next(reader, &task);

    /* Disable injection before cleanup or any later allocations. */
    fail_on_wrapped_malloc_call = 0;

    assert(status == LOG_READER_NO_MEMORY);
    assert(task == NULL);
    assert(wrapped_malloc_calls == 1U);
    assert(log_reader_line_number(reader) == 1);

    log_reader_close(reader);
    assert(unlink(path) == 0);
}


static void test_task_allocation_failure_from_reader(void)
{
    /* The task and its owned input copy are allocated together. */
    run_reader_task_allocation_failure();

    puts("[PASS] Reader maps combined task-and-buffer allocation failure");
}


static void test_invalid_reader_arguments(void)
{
    log_task_t *task = NULL;

    assert(log_reader_next(NULL, &task) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(log_reader_next(NULL, NULL) ==
           LOG_READER_INVALID_ARGUMENT);
    assert(log_reader_next_raw(NULL, &task) ==
           LOG_READER_INVALID_ARGUMENT);
    assert(log_reader_next_raw(NULL, NULL) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(log_reader_line_number(NULL) == 0);

    log_reader_close(NULL);

    printf("[PASS] Invalid reader arguments\n");
}



static void test_raw_reader_defers_log_syntax_validation(void)
{
    const char contents[] =
        "2026-12-22T10:15:00Z|INFO|reader|Valid raw line\r\n"
        "this is malformed\n"
        "\n";
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, sizeof(contents) - 1U
    ) == 0);

    log_reader_t *reader = NULL;
    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;

    assert(log_reader_next_raw(reader, &task) == LOG_READER_OK);
    assert(task != NULL);
    assert(task->parsed == false);
    assert(strcmp(
        task->buffer,
        "2026-12-22T10:15:00Z|INFO|reader|Valid raw line"
    ) == 0);
    assert(parse_log_task_with_status(task) == LOG_TASK_OK);
    assert(strcmp(task->record.message, "Valid raw line") == 0);
    destroy_log_task(task);
    task = NULL;

    /* Malformed log syntax is returned as a raw task, not a reader error. */
    assert(log_reader_next_raw(reader, &task) == LOG_READER_OK);
    assert(task != NULL);
    assert(task->parsed == false);
    assert(strcmp(task->buffer, "this is malformed") == 0);
    assert(parse_log_task_with_status(task) == LOG_TASK_INVALID_RECORD);
    destroy_log_task(task);
    task = NULL;

    /* Empty lines are likewise deferred to the parser. */
    assert(log_reader_next_raw(reader, &task) == LOG_READER_OK);
    assert(task != NULL);
    assert(task->buffer[0] == '\0');
    assert(parse_log_task_with_status(task) == LOG_TASK_INVALID_RECORD);
    destroy_log_task(task);
    task = NULL;

    assert(log_reader_line_number(reader) == 3U);
    assert(log_reader_next_raw(reader, &task) == LOG_READER_EOF);
    assert(task == NULL);

    log_reader_close(reader);
    assert(unlink(path) == 0);
    puts("[PASS] Raw reader defers syntax validation and owns line buffers");
}


static void test_raw_reader_rejects_embedded_null(void)
{
    const char contents[] = {
        '2', '0', '2', '6', '|', 'I', 'N', 'F', 'O', '|',
        's', 'v', 'c', '|', 'A', '\0', 'B', '\n'
    };
    char path[] = "/tmp/logforge-reader-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, sizeof(contents)
    ) == 0);

    log_reader_t *reader = NULL;
    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    log_task_t *task = NULL;
    assert(log_reader_next_raw(reader, &task) == LOG_READER_INVALID_RECORD);
    assert(task == NULL);
    assert(log_reader_line_number(reader) == 1U);
    assert(log_reader_next_raw(reader, &task) == LOG_READER_EOF);

    log_reader_close(reader);
    assert(unlink(path) == 0);
    puts("[PASS] Raw reader rejects embedded null bytes");
}


static void test_borrowed_line_reader_api(void)
{
    const char contents[] =
        "2026-12-22T12:00:00Z|INFO|reader|First line\r\n"
        "second raw line\n";
    char path[] = "/tmp/logforge-reader-line-XXXXXX";

    assert(create_temp_file(
        path, sizeof(path), contents, sizeof(contents) - 1U
    ) == 0);

    log_reader_t *reader = NULL;
    assert(log_reader_open(path, &reader) == LOG_READER_OK);

    const char *line = NULL;
    assert(log_reader_next_line(reader, &line) == LOG_READER_OK);
    assert(line != NULL);
    assert(strcmp(
        line,
        "2026-12-22T12:00:00Z|INFO|reader|First line"
    ) == 0);

    /* The next read reuses the reader-owned buffer. */
    line = NULL;
    assert(log_reader_next_line(reader, &line) == LOG_READER_OK);
    assert(line != NULL);
    assert(strcmp(line, "second raw line") == 0);

    assert(log_reader_line_number(reader) == 2U);
    line = NULL;
    assert(log_reader_next_line(reader, &line) == LOG_READER_EOF);
    assert(line == NULL);

    log_reader_close(reader);
    assert(unlink(path) == 0);
    puts("[PASS] Borrowed line reader API and buffer lifetime");
}

int main(void)
{
    test_open_invalid_arguments();
    test_open_nonexistent_file();
    test_empty_file();
    test_valid_invalid_and_recovery();
    test_embedded_null_byte();
    test_crlf_handling();
    test_long_line();
    test_output_pointer_contract();
    test_reader_structure_allocation_failure();
    test_getline_allocation_failure();
    test_task_allocation_failure_from_reader();
    test_raw_reader_defers_log_syntax_validation();
    test_raw_reader_rejects_embedded_null();
    test_borrowed_line_reader_api();
    test_invalid_reader_arguments();

    printf("\nAll log reader tests passed.\n");

    return 0;
}