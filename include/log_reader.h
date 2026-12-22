#ifndef LOGFORGE_LOG_READER_H
#define LOGFORGE_LOG_READER_H

#include <stddef.h>

#include "log_task.h"

typedef struct log_reader log_reader_t;

typedef enum {
    LOG_READER_OK = 0,
    LOG_READER_EOF,
    LOG_READER_INVALID_ARGUMENT,
    LOG_READER_OPEN_FAILED,
    LOG_READER_NO_MEMORY,
    LOG_READER_IO_ERROR,
    LOG_READER_INVALID_RECORD,

    /* Compatibility alias for the previous ambiguous status. */
    LOG_READER_TASK_CREATION_FAILED = LOG_READER_INVALID_RECORD
} log_reader_status_t;

/*
 * Opens a log file.
 *
 * reader_out must point to a pointer initialized to NULL.
 *
 * Returns:
 *   LOG_READER_OK
 *   LOG_READER_INVALID_ARGUMENT
 *   LOG_READER_OPEN_FAILED
 *   LOG_READER_NO_MEMORY
 */
log_reader_status_t log_reader_open(
    const char *path,
    log_reader_t **reader_out
);

/*
 * Reads the next input line without constructing a task.
 *
 * line_out must point to a NULL pointer. On success, it receives a borrowed
 * pointer to the reader's internal line buffer. The pointer remains valid
 * only until the next log_reader_next_line(), log_reader_next(), or
 * log_reader_next_raw() call on this reader. LF/CRLF is removed and embedded
 * NUL bytes are rejected as invalid records. This API lets callers copy the
 * line into externally managed storage such as a reusable task pool.
 */
log_reader_status_t log_reader_next_line(
    log_reader_t *reader,
    const char **line_out
);

/*
 * Reads the next line and attempts to create a log task.
 *
 * task_out must point to NULL.
 *
 * On success, ownership of the returned task transfers to the caller.
 *
 * A malformed record consumes the current line and returns
 * LOG_READER_INVALID_RECORD. The caller can request the next line.
 *
 * Memory allocation failures return LOG_READER_NO_MEMORY.
 * Embedded null bytes are rejected as invalid records.
 *
 * Returns:
 *   LOG_READER_OK
 *   LOG_READER_EOF
 *   LOG_READER_INVALID_ARGUMENT
 *   LOG_READER_NO_MEMORY
 *   LOG_READER_IO_ERROR
 *   LOG_READER_INVALID_RECORD
 *
 * Each reader instance is intended for use by one reading thread.
 * Concurrent calls on the same reader are not supported.
 */
log_reader_status_t log_reader_next(
    log_reader_t *reader,
    log_task_t **task_out
);

/*
 * Reads the next line and creates a raw task without parsing its log syntax.
 *
 * Line-ending removal, embedded-NUL rejection, line counting, allocation
 * handling, and task ownership match log_reader_next(). A syntactically
 * malformed line is returned as LOG_READER_OK; the caller can parse it later
 * with parse_log_task_with_status(), for example on a worker thread.
 *
 * task_out must point to NULL. On success, ownership transfers to the caller.
 * Each returned task owns an independent copy of the line, so the reader can
 * safely reuse its getline buffer on the next call.
 */
log_reader_status_t log_reader_next_raw(
    log_reader_t *reader,
    log_task_t **task_out
);

/* Returns the number of consumed lines, including invalid records. */
size_t log_reader_line_number(const log_reader_t *reader);

/* Closes the file and releases reader-owned resources. */
void log_reader_close(log_reader_t *reader);

#endif
