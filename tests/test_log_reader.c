#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_reader.h"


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
           LOG_READER_TASK_CREATION_FAILED);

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
           LOG_READER_TASK_CREATION_FAILED);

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


static void test_invalid_reader_arguments(void)
{
    log_task_t *task = NULL;

    assert(log_reader_next(NULL, &task) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(log_reader_next(NULL, NULL) ==
           LOG_READER_INVALID_ARGUMENT);

    assert(log_reader_line_number(NULL) == 0);

    log_reader_close(NULL);

    printf("[PASS] Invalid reader arguments\n");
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
    test_invalid_reader_arguments();

    printf("\nAll log reader tests passed.\n");

    return 0;
}