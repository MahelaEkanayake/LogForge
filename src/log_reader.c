#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "log_reader.h"


/*
 * Private reader structure.
 *
 * The reader owns:
 * 1. The opened FILE stream.
 * 2. The dynamically allocated getline buffer.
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
    log_reader_t **reader_out
)
{
    if (reader_out == NULL || path == NULL || path[0] == '\0') {
        return LOG_READER_INVALID_ARGUMENT;
    }

    /* Never overwrite a reader that the caller still owns. */
    if (*reader_out != NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    log_reader_t *reader = calloc(1, sizeof(*reader));

    if (reader == NULL) {
        return LOG_READER_NO_MEMORY;
    }

    reader->stream = fopen(path, "r");

    if (reader->stream == NULL) {
        free(reader);
        return LOG_READER_OPEN_FAILED;
    }

    *reader_out = reader;

    return LOG_READER_OK;
}


log_reader_status_t log_reader_next_line(
    log_reader_t *reader,
    const char **line_out
)
{
    if (reader == NULL || line_out == NULL || *line_out != NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    errno = 0;

    ssize_t length = getline(
        &reader->line_buffer,
        &reader->buffer_capacity,
        reader->stream
    );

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

    reader->line_number++;

    /* Inspect only bytes read from the file, excluding getline's terminator. */
    if (memchr(reader->line_buffer, '\0', (size_t)length) != NULL) {
        return LOG_READER_INVALID_RECORD;
    }

    if (length > 0 && reader->line_buffer[length - 1] == '\n') {
        reader->line_buffer[--length] = '\0';
        if (length > 0 && reader->line_buffer[length - 1] == '\r') {
            reader->line_buffer[--length] = '\0';
        }
    }

    *line_out = reader->line_buffer;
    return LOG_READER_OK;
}

static log_reader_status_t log_reader_next_internal(
    log_reader_t *reader,
    log_task_t **task_out,
    bool parse_record
)
{
    if (reader == NULL || task_out == NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    /* Never overwrite a task that the caller still owns. */
    if (*task_out != NULL) {
        return LOG_READER_INVALID_ARGUMENT;
    }

    const char *line = NULL;
    log_reader_status_t line_status = log_reader_next_line(reader, &line);
    if (line_status != LOG_READER_OK) {
        return line_status;
    }

    log_task_t *task = NULL;
    log_task_status_t task_status;

    if (parse_record) {
        task_status = create_log_task_with_status(line, &task);
    } else {
        task_status = create_raw_log_task_with_status(line, &task);
    }

    switch (task_status) {
        case LOG_TASK_OK:
            *task_out = task;
            return LOG_READER_OK;
        case LOG_TASK_INVALID_RECORD:
            return LOG_READER_INVALID_RECORD;
        case LOG_TASK_NO_MEMORY:
            return LOG_READER_NO_MEMORY;
        case LOG_TASK_INVALID_ARGUMENT:
        default:
            return LOG_READER_IO_ERROR;
    }
}

log_reader_status_t log_reader_next(
    log_reader_t *reader,
    log_task_t **task_out
)
{
    return log_reader_next_internal(reader, task_out, true);
}


log_reader_status_t log_reader_next_raw(
    log_reader_t *reader,
    log_task_t **task_out
)
{
    return log_reader_next_internal(reader, task_out, false);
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

    if (reader->stream != NULL) {
        fclose(reader->stream);
    }

    free(reader->line_buffer);
    free(reader);
}
