#include <stdlib.h>
#include <string.h>

#include "log_task.h"
#include "log_parser.h"


log_task_status_t create_raw_log_task_with_status(
    const char *input,
    log_task_t **task_out
)
{
    if (input == NULL || task_out == NULL) {
        return LOG_TASK_INVALID_ARGUMENT;
    }

    /* Never overwrite a task that is already owned by the caller. */
    if (*task_out != NULL) {
        return LOG_TASK_INVALID_ARGUMENT;
    }

    log_task_t *task = malloc(sizeof(*task));
    if (task == NULL) {
        return LOG_TASK_NO_MEMORY;
    }

    task->buffer = NULL;
    task->record = (log_record_t){0};
    task->parsed = false;

    size_t input_length = strlen(input);
    task->buffer = malloc(input_length + 1U);

    if (task->buffer == NULL) {
        destroy_log_task(task);
        return LOG_TASK_NO_MEMORY;
    }

    memcpy(task->buffer, input, input_length + 1U);
    *task_out = task;
    return LOG_TASK_OK;
}


log_task_status_t parse_log_task_with_status(log_task_t *task)
{
    if (task == NULL || task->buffer == NULL) {
        return LOG_TASK_INVALID_ARGUMENT;
    }

    if (task->parsed) {
        return LOG_TASK_OK;
    }

    if (parse_log_line(task->buffer, &task->record) != 0) {
        task->record = (log_record_t){0};
        return LOG_TASK_INVALID_RECORD;
    }

    task->parsed = true;
    return LOG_TASK_OK;
}


log_task_status_t create_log_task_with_status(
    const char *input,
    log_task_t **task_out
)
{
    log_task_status_t status = create_raw_log_task_with_status(
        input,
        task_out
    );

    if (status != LOG_TASK_OK) {
        return status;
    }

    status = parse_log_task_with_status(*task_out);
    if (status != LOG_TASK_OK) {
        destroy_log_task(*task_out);
        *task_out = NULL;
        return status;
    }

    return LOG_TASK_OK;
}


log_task_t *create_log_task(const char *input)
{
    log_task_t *task = NULL;

    log_task_status_t status =
        create_log_task_with_status(input, &task);

    if (status != LOG_TASK_OK) {
        return NULL;
    }

    return task;
}


void destroy_log_task(log_task_t *task)
{
    if (task == NULL) {
        return;
    }

    free(task->buffer);
    free(task);
}
