#include <stdlib.h>
#include <string.h>

#include "log_task.h"
#include "log_parser.h"


log_task_t *create_log_task(const char *input)
{
    // Validate input.
    if (input == NULL) {
        return NULL;
    }

    // Allocation 1: Allocate the task structure.
    log_task_t *task = malloc(sizeof(*task));

    if (task == NULL) {
        return NULL;
    }

    // Initialize the structure.
    task->buffer = NULL;
    task->record = (log_record_t){0};

    // Calculate the required buffer size.
    size_t input_length = strlen(input);

    // Allocation 2: Allocate the input buffer.
    task->buffer = malloc(input_length + 1);

    if (task->buffer == NULL) {
        destroy_log_task(task);
        return NULL;
    }

    // Copy the input, including its null terminator.
    memcpy(task->buffer, input, input_length + 1);

    // Parse the independently allocated buffer.
    if (parse_log_line(task->buffer, &task->record) != 0) {
        destroy_log_task(task);
        return NULL;
    }

    // Return ownership to the caller.
    return task;
}


void destroy_log_task(log_task_t *task)
{
    if (task == NULL) {
        return;
    }

    // Free allocation 2.
    free(task->buffer);

    // Free allocation 1.
    free(task);
}