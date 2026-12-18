#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "task_queue.h"

static log_task_t *make_task(const char *message)
{
    char line[256];
    int written = snprintf(
        line,
        sizeof(line),
        "2026-12-18T19:00:00Z|INFO|queue-test|%s",
        message
    );

    assert(written >= 0);
    assert((size_t)written < sizeof(line));

    log_task_t *task = create_log_task(line);
    assert(task != NULL);
    return task;
}

static void expect_message(const log_task_t *task, const char *expected)
{
    assert(task != NULL);
    assert(strcmp(task->record.message, expected) == 0);
}

static void test_create_and_invalid_arguments(void)
{
    task_queue_t *queue = NULL;

    assert(task_queue_create(0, &queue) == TASK_QUEUE_INVALID_ARGUMENT);
    assert(queue == NULL);

    assert(task_queue_create(4, NULL) == TASK_QUEUE_INVALID_ARGUMENT);

    assert(task_queue_create(SIZE_MAX, &queue) == TASK_QUEUE_NO_MEMORY);
    assert(queue == NULL);

    assert(task_queue_create(3, &queue) == TASK_QUEUE_OK);
    assert(queue != NULL);
    assert(task_queue_capacity(queue) == 3);
    assert(task_queue_size(queue) == 0);

    task_queue_t *original_queue = queue;
    assert(task_queue_create(2, &queue) == TASK_QUEUE_OUTPUT_NOT_EMPTY);
    assert(queue == original_queue);

    task_queue_destroy(queue);
    task_queue_destroy(NULL);

    assert(task_queue_size(NULL) == 0);
    assert(task_queue_capacity(NULL) == 0);

    printf("[PASS] Queue creation and invalid arguments\n");
}

static void test_empty_pop_and_output_pointer_contract(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(2, &queue) == TASK_QUEUE_OK);

    log_task_t *out = NULL;
    assert(task_queue_try_pop(NULL, &out) == TASK_QUEUE_INVALID_ARGUMENT);
    assert(task_queue_try_pop(queue, NULL) == TASK_QUEUE_INVALID_ARGUMENT);

    log_task_t *rejected = make_task("caller retains task");
    assert(task_queue_try_push(NULL, rejected) == TASK_QUEUE_INVALID_ARGUMENT);
    expect_message(rejected, "caller retains task");
    destroy_log_task(rejected);

    assert(task_queue_try_push(queue, NULL) == TASK_QUEUE_INVALID_ARGUMENT);
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_EMPTY);
    assert(out == NULL);

    log_task_t *existing = make_task("already owned by caller");
    out = existing;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OUTPUT_NOT_EMPTY);
    assert(out == existing);
    expect_message(out, "already owned by caller");

    destroy_log_task(existing);
    out = NULL;

    task_queue_destroy(queue);

    printf("[PASS] Empty pop and output-pointer ownership contract\n");
}

static void test_fifo_full_and_wraparound(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(3, &queue) == TASK_QUEUE_OK);

    log_task_t *a = make_task("A");
    log_task_t *b = make_task("B");
    log_task_t *c = make_task("C");
    log_task_t *d = make_task("D");

    assert(task_queue_try_push(queue, a) == TASK_QUEUE_OK);
    assert(task_queue_try_push(queue, b) == TASK_QUEUE_OK);
    assert(task_queue_try_push(queue, c) == TASK_QUEUE_OK);
    assert(task_queue_size(queue) == 3);

    /* A full-queue failure leaves ownership with the caller. */
    assert(task_queue_try_push(queue, d) == TASK_QUEUE_FULL);
    expect_message(d, "D");
    destroy_log_task(d);

    /* Pop A, then insert D into the wrapped slot at index zero. */
    log_task_t *out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "A");
    destroy_log_task(out);

    out = NULL;
    d = make_task("D");
    assert(task_queue_try_push(queue, d) == TASK_QUEUE_OK);
    assert(task_queue_size(queue) == 3);

    /* FIFO order must remain B, C, D despite physical wraparound. */
    const char *expected[] = {"B", "C", "D"};
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        out = NULL;
        assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
        expect_message(out, expected[i]);
        destroy_log_task(out);
    }

    assert(task_queue_size(queue) == 0);
    out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_EMPTY);
    assert(out == NULL);

    task_queue_destroy(queue);

    printf("[PASS] FIFO ordering, full queue and circular wraparound\n");
}

static void test_destroy_with_pending_tasks_after_wraparound(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(3, &queue) == TASK_QUEUE_OK);

    log_task_t *a = make_task("pending A");
    log_task_t *b = make_task("pending B");
    log_task_t *c = make_task("pending C");
    log_task_t *d = make_task("pending D");

    assert(task_queue_try_push(queue, a) == TASK_QUEUE_OK);
    assert(task_queue_try_push(queue, b) == TASK_QUEUE_OK);
    assert(task_queue_try_push(queue, c) == TASK_QUEUE_OK);

    log_task_t *out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "pending A");
    destroy_log_task(out);

    assert(task_queue_try_push(queue, d) == TASK_QUEUE_OK);

    /* Queue now owns B, C, D across wrapped physical slots. */
    assert(task_queue_size(queue) == 3);
    task_queue_destroy(queue);

    printf("[PASS] Destruction of pending tasks after wraparound\n");
}

int main(void)
{
    test_create_and_invalid_arguments();
    test_empty_pop_and_output_pointer_contract();
    test_fifo_full_and_wraparound();
    test_destroy_with_pending_tasks_after_wraparound();

    printf("\nAll task queue tests passed.\n");
    return 0;
}
