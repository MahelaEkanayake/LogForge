#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "log_task.h"


static void test_valid_task(void)
{
    char input[] =
        "2026-12-17 17:20:00|ERROR|storage|Disk almost full";

    log_task_t *task = create_log_task(input);

    assert(task != NULL);

    assert(strcmp(task->record.timestamp,
                  "2026-12-17 17:20:00") == 0);

    assert(task->record.level == LOG_ERROR);

    assert(strcmp(task->record.service, "storage") == 0);

    assert(strcmp(task->record.message,
                  "Disk almost full") == 0);

    /*
     * Modify the original input.
     * The independently allocated task buffer
     * should remain unchanged.
     */
    memset(input, 'X', strlen(input));

    assert(strcmp(task->record.message,
                  "Disk almost full") == 0);

    destroy_log_task(task);

    printf("[PASS] Valid task creation and ownership\n");
}


static void test_invalid_tasks(void)
{
    const char *invalid_inputs[] = {
        "invalid log",
        "|ERROR|storage|message",
        "timestamp||storage|message",
        "timestamp|ERROR||message",
        "timestamp|ERROR|storage|",
        "timestamp|TRACE|storage|message"
    };

    size_t count = sizeof(invalid_inputs) /
                   sizeof(invalid_inputs[0]);

    for (size_t i = 0; i < count; i++) {
        log_task_t *task = create_log_task(invalid_inputs[i]);

        assert(task == NULL);
    }

    assert(create_log_task(NULL) == NULL);

    destroy_log_task(NULL);

    printf("[PASS] Invalid task handling\n");
}


int main(void)
{
    test_valid_task();
    test_invalid_tasks();

    printf("\nAll log task tests passed.\n");

    return 0;
}