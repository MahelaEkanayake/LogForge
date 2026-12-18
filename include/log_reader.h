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
    LOG_READER_TASK_CREATION_FAILED
} log_reader_status_t;


/*
 * Opens a log file.
 *
 * reader_out must point to a pointer initialized to NULL. The function
 * does not overwrite an existing reader owned by the caller.
 *
 * On success, stores a newly allocated reader in *reader_out. The caller
 * must eventually release it using log_reader_close().
 *
 * Returns:
 * LOG_READER_OK               File opened successfully.
 * LOG_READER_INVALID_ARGUMENT Invalid arguments or non-NULL output slot.
 * LOG_READER_OPEN_FAILED      File could not be opened.
 * LOG_READER_NO_MEMORY        Reader allocation failed.
 */
log_reader_status_t log_reader_open(
    const char *path,
    log_reader_t **reader_out
);


/*
 * Reads the next line and attempts to create a log task.
 *
 * task_out must point to a pointer initialized to NULL. It must not
 * currently own an undestroyed task. The function does not overwrite a
 * task that remains owned by the caller.
 *
 * On success, stores the task in *task_out. The caller owns the returned
 * task and must destroy it using destroy_log_task().
 *
 * A malformed line or task-creation failure consumes the current line.
 * The caller may request the next line afterward. The current task API
 * cannot distinguish malformed input from allocation failure during
 * task creation; both are reported as LOG_READER_TASK_CREATION_FAILED.
 * Embedded null bytes are rejected with the same status.
 *
 * Each reader instance is intended for use by one reading thread. Calls
 * operating on the same reader must not be made concurrently.
 *
 * Returns:
 * LOG_READER_OK                   Task created.
 * LOG_READER_EOF                  End of file reached.
 * LOG_READER_INVALID_ARGUMENT     Invalid arguments or non-NULL output slot.
 * LOG_READER_NO_MEMORY            getline() could not allocate/resize buffer.
 * LOG_READER_IO_ERROR             File reading failed.
 * LOG_READER_TASK_CREATION_FAILED Record rejected or task creation failed.
 */
log_reader_status_t log_reader_next(
    log_reader_t *reader,
    log_task_t **task_out
);


/* Returns the number of lines consumed, including failed records. */
size_t log_reader_line_number(const log_reader_t *reader);


/* Closes the file and releases all reader-owned resources. */
void log_reader_close(log_reader_t *reader);

#endif