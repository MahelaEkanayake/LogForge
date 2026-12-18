#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "log_reader.h"


/*
 * Private reader structure.
 *
 * The reader owns:
 * 1. The opened FILE stream.
 * 2. The dynamically allocated line buffer.
 * 3. Its line counter.
 */
struct log_reader {
    FILE *stream;

    char *line_buffer;
    size_t buffer_capacity;

    size_t line_number;
};


log_reader_status_t log_reader_open(
    const char *path,
    log_reader_t **reader_out)
{
    if (reader_out == NULL || path == NULL || path[0] == '\0') {
        return LOG_READER_INVALID_ARGUMENT;
    }

    /* Never overwrite a reader that the caller still owns. */
    if (*reader_out != NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    // Allocate the reader structure.
    log_reader_t *reader = calloc(1, sizeof(*reader));

    if (reader == NULL) {
        return LOG_READER_NO_MEMORY;
    }

    // Open the file in read-only text mode.
    reader->stream = fopen(path, "r");

    if (reader->stream == NULL) {
        free(reader);
        return LOG_READER_OPEN_FAILED;
    }

    // Return ownership of the reader to the caller.
    *reader_out = reader;

    return LOG_READER_OK;
}


log_reader_status_t log_reader_next(
    log_reader_t *reader,
    log_task_t **task_out)
{
    if (reader == NULL || task_out == NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    /* Never overwrite a task that the caller still owns. */
    if (*task_out != NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    errno = 0;

    // Read the next complete line.
    ssize_t length = getline(
        &reader->line_buffer,
        &reader->buffer_capacity,
        reader->stream
    );

    // Distinguish EOF from a reading error.
    if (length == -1) {

        if (errno == ENOMEM) {
            return LOG_READER_NO_MEMORY;
        }

        if (ferror(reader->stream)) {
            return LOG_READER_IO_ERROR;
        }

        if (feof(reader->stream)) {
            return LOG_READER_EOF;
        }

        return LOG_READER_IO_ERROR;
    }

    // Count every consumed line, including invalid records.
    reader->line_number++;

    /*
     * Reject embedded null bytes. getline() appends its own
     * terminator at line_buffer[length], so inspect only the
     * bytes returned by getline().
     */
    if (memchr(reader->line_buffer, '\0', (size_t)length) != NULL) {
        return LOG_READER_TASK_CREATION_FAILED;
    }

    /*
     * Remove the line ending.
     *
     * Handle:
     * LF:   \n
     * CRLF: \r\n
     */
    if (length > 0 &&
        reader->line_buffer[length - 1] == '\n') {

        reader->line_buffer[--length] = '\0';

        if (length > 0 &&
            reader->line_buffer[length - 1] == '\r') {

            reader->line_buffer[--length] = '\0';
        }
    }

    // Convert the input into an independently owned task.
    log_task_t *task = create_log_task(reader->line_buffer);

    if (task == NULL) {
        return LOG_READER_TASK_CREATION_FAILED;
    }

    *task_out = task;

    return LOG_READER_OK;
}


size_t log_reader_line_number(const log_reader_t *reader)
{
    if (reader == NULL) {
        return 0;
    }

    return reader->line_number;
}


void log_reader_close(log_reader_t *reader)
{
    if (reader == NULL) {
        return;
    }

    // Close the file.
    if (reader->stream != NULL) {
        fclose(reader->stream);
    }

    // Release the reusable getline() buffer.
    free(reader->line_buffer);

    // Release the reader structure.
    free(reader);
}