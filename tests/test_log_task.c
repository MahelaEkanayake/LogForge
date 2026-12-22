#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log_task.h"

/* Controlled malloc fault injection for task-construction tests. */
static size_t wrapped_malloc_calls;
static size_t fail_on_malloc_call;

void *__real_malloc(size_t size);

void *__wrap_malloc(size_t size)
{
    wrapped_malloc_calls++;

    if (fail_on_malloc_call != 0 &&
        wrapped_malloc_calls == fail_on_malloc_call) {
        return NULL;
    }

    return __real_malloc(size);
}

static void configure_malloc_failure(size_t call_number)
{
    wrapped_malloc_calls = 0;
    fail_on_malloc_call = call_number;
}

static void disable_malloc_failure(void)
{
    fail_on_malloc_call = 0;
}


static const char *valid_input =
    "2026-12-17 17:20:00|ERROR|storage|Disk almost full";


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

    /* Verify that the task owns an independent copy. */
    memset(input, 'X', strlen(input));

    assert(strcmp(task->record.message,
                  "Disk almost full") == 0);

    destroy_log_task(task);

    printf("[PASS] Legacy task creation and ownership\n");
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

    printf("[PASS] Legacy invalid task handling\n");
}


static void test_status_success(void)
{
    log_task_t *task = NULL;

    log_task_status_t status =
        create_log_task_with_status(valid_input, &task);

    assert(status == LOG_TASK_OK);
    assert(task != NULL);

    assert(strcmp(task->record.timestamp,
                  "2026-12-17 17:20:00") == 0);

    assert(task->record.level == LOG_ERROR);

    assert(strcmp(task->record.service, "storage") == 0);

    assert(strcmp(task->record.message,
                  "Disk almost full") == 0);

    destroy_log_task(task);

    printf("[PASS] Status API successfully creates a task\n");
}


static void test_status_invalid_arguments(void)
{
    log_task_t *task = NULL;

    /* NULL input must be rejected. */
    log_task_status_t status =
        create_log_task_with_status(NULL, &task);

    assert(status == LOG_TASK_INVALID_ARGUMENT);
    assert(task == NULL);

    /* NULL output pointer must be rejected. */
    status = create_log_task_with_status(valid_input, NULL);

    assert(status == LOG_TASK_INVALID_ARGUMENT);

    /*
     * An occupied output pointer must not be overwritten.
     */
    log_task_t *existing_task = NULL;

    status = create_log_task_with_status(
        valid_input,
        &existing_task
    );

    assert(status == LOG_TASK_OK);
    assert(existing_task != NULL);

    log_task_t *original_task = existing_task;

    status = create_log_task_with_status(
        valid_input,
        &existing_task
    );

    assert(status == LOG_TASK_INVALID_ARGUMENT);
    assert(existing_task == original_task);

    destroy_log_task(existing_task);

    printf("[PASS] Status API rejects invalid arguments safely\n");
}


static void test_status_invalid_records(void)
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
        log_task_t *task = NULL;

        log_task_status_t status =
            create_log_task_with_status(
                invalid_inputs[i],
                &task
            );

        assert(status == LOG_TASK_INVALID_RECORD);
        assert(task == NULL);
    }

    printf("[PASS] Status API distinguishes invalid records\n");
}


static void test_status_failure_preserves_output(void)
{
    log_task_t *task = NULL;

    log_task_status_t status =
        create_log_task_with_status(
            "invalid log",
            &task
        );

    assert(status == LOG_TASK_INVALID_RECORD);

    /*
     * Failed construction must not transfer ownership
     * or leave a partially initialized task in task_out.
     */
    assert(task == NULL);

    printf("[PASS] Failed construction preserves output ownership\n");
}


static void test_status_allocation_failures(void)
{
    /*
     * create_log_task_with_status() performs two allocations:
     *   1. The log_task_t structure.
     *   2. The independently owned input buffer.
     *
     * Fail each allocation in turn and verify that no partial task
     * is returned to the caller. ASan leak detection checks cleanup
     * of the task structure when the second allocation fails.
     */
    for (size_t fail_call = 1; fail_call <= 2; ++fail_call) {
        log_task_t *task = NULL;

        configure_malloc_failure(fail_call);

        log_task_status_t status =
            create_log_task_with_status(valid_input, &task);

        disable_malloc_failure();

        assert(status == LOG_TASK_NO_MEMORY);
        assert(task == NULL);
        assert(wrapped_malloc_calls == fail_call);
    }

    printf("[PASS] Task structure and input-buffer allocation failures\n");
}


static void test_legacy_allocation_failure(void)
{
    configure_malloc_failure(1);

    log_task_t *task = create_log_task(valid_input);

    disable_malloc_failure();

    assert(task == NULL);
    assert(wrapped_malloc_calls == 1);

    printf("[PASS] Legacy task API handles allocation failure\n");
}



static void test_raw_task_and_deferred_parsing(void)
{
    const char *input =
        "2026-12-22T10:15:00Z|ERROR|storage|Deferred parsing works";
    log_task_t *task = NULL;

    assert(create_raw_log_task_with_status(input, &task) == LOG_TASK_OK);
    assert(task != NULL);
    assert(task->buffer != NULL);
    assert(strcmp(task->buffer, input) == 0);
    assert(task->parsed == false);
    assert(task->record.timestamp == NULL);

    assert(parse_log_task_with_status(task) == LOG_TASK_OK);
    assert(task->parsed == true);
    assert(strcmp(task->record.timestamp, "2026-12-22T10:15:00Z") == 0);
    assert(task->record.level == LOG_ERROR);
    assert(strcmp(task->record.service, "storage") == 0);
    assert(strcmp(task->record.message, "Deferred parsing works") == 0);

    /* Parsing an already-parsed task must not parse its mutated buffer again. */
    assert(parse_log_task_with_status(task) == LOG_TASK_OK);
    assert(strcmp(task->record.message, "Deferred parsing works") == 0);

    destroy_log_task(task);

    puts("[PASS] Raw task creation and deferred parsing");
}


static void test_raw_task_retains_ownership_on_parse_failure(void)
{
    const char *input = "not a valid log record";
    log_task_t *task = NULL;

    assert(create_raw_log_task_with_status(input, &task) == LOG_TASK_OK);
    assert(task != NULL);
    assert(task->parsed == false);

    assert(parse_log_task_with_status(task) == LOG_TASK_INVALID_RECORD);
    assert(task->parsed == false);
    assert(task->record.timestamp == NULL);
    assert(strcmp(task->buffer, input) == 0);

    /* The caller still owns the raw task after a parse failure. */
    destroy_log_task(task);
    puts("[PASS] Raw task ownership is retained on parse failure");
}


static void test_raw_task_argument_validation(void)
{
    log_task_t *task = NULL;

    assert(create_raw_log_task_with_status(NULL, &task) ==
           LOG_TASK_INVALID_ARGUMENT);
    assert(task == NULL);
    assert(create_raw_log_task_with_status(valid_input, NULL) ==
           LOG_TASK_INVALID_ARGUMENT);
    assert(parse_log_task_with_status(NULL) == LOG_TASK_INVALID_ARGUMENT);

    task = create_log_task(valid_input);
    assert(task != NULL);
    log_task_t *original = task;

    assert(create_raw_log_task_with_status(valid_input, &task) ==
           LOG_TASK_INVALID_ARGUMENT);
    assert(task == original);

    destroy_log_task(task);
    puts("[PASS] Raw task APIs validate arguments and preserve output ownership");
}

int main(void)
{
    test_valid_task();
    test_invalid_tasks();

    test_status_success();
    test_status_invalid_arguments();
    test_status_invalid_records();
    test_status_failure_preserves_output();
    test_status_allocation_failures();
    test_legacy_allocation_failure();
    test_raw_task_and_deferred_parsing();
    test_raw_task_retains_ownership_on_parse_failure();
    test_raw_task_argument_validation();

    printf("\nAll log task tests passed.\n");

    return 0;
}
