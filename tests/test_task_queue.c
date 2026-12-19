#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "task_queue.h"

/* -------------------------------------------------------------------------
 * Test helpers
 * ------------------------------------------------------------------------- */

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

static size_t get_queue_size(task_queue_t *queue)
{
    size_t size = 0;
    task_queue_status_t status = task_queue_size(queue, &size);

    assert(status == TASK_QUEUE_OK);
    return size;
}

/* A small gate lets the main test thread know a worker has started. */
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool started;
} start_gate_t;

static void start_gate_init(start_gate_t *gate)
{
    assert(pthread_mutex_init(&gate->mutex, NULL) == 0);
    assert(pthread_cond_init(&gate->condition, NULL) == 0);
    gate->started = false;
}

static void start_gate_signal(start_gate_t *gate)
{
    assert(pthread_mutex_lock(&gate->mutex) == 0);
    gate->started = true;
    assert(pthread_cond_signal(&gate->condition) == 0);
    assert(pthread_mutex_unlock(&gate->mutex) == 0);
}

static void start_gate_wait(start_gate_t *gate)
{
    assert(pthread_mutex_lock(&gate->mutex) == 0);

    while (!gate->started) {
        assert(pthread_cond_wait(&gate->condition, &gate->mutex) == 0);
    }

    assert(pthread_mutex_unlock(&gate->mutex) == 0);
}

static void start_gate_destroy(start_gate_t *gate)
{
    assert(pthread_cond_destroy(&gate->condition) == 0);
    assert(pthread_mutex_destroy(&gate->mutex) == 0);
}

/* Give a signalled worker time to enter its blocking queue operation. */
static void pause_briefly(void)
{
    struct timespec delay = {
        .tv_sec = 0,
        .tv_nsec = 50 * 1000 * 1000
    };

    while (nanosleep(&delay, &delay) == -1 && errno == EINTR) {
        /* Resume the remaining delay after an interrupt. */
    }
}

/* -------------------------------------------------------------------------
 * Test 1: creation, invalid arguments, size and close behaviour
 * ------------------------------------------------------------------------- */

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
    assert(get_queue_size(queue) == 0);

    task_queue_t *original_queue = queue;
    assert(task_queue_create(2, &queue) == TASK_QUEUE_OUTPUT_NOT_EMPTY);
    assert(queue == original_queue);

    size_t size = 123;
    assert(task_queue_size(NULL, &size) == TASK_QUEUE_INVALID_ARGUMENT);
    assert(size == 0);
    assert(task_queue_size(queue, NULL) == TASK_QUEUE_INVALID_ARGUMENT);
    assert(task_queue_capacity(NULL) == 0);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_close(queue) == TASK_QUEUE_OK);

    log_task_t *rejected = make_task("must remain caller-owned");
    assert(task_queue_try_push(queue, rejected) == TASK_QUEUE_CLOSED);
    expect_message(rejected, "must remain caller-owned");
    destroy_log_task(rejected);

    log_task_t *out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_CLOSED);
    assert(out == NULL);

    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(NULL) == TASK_QUEUE_OK);

    printf("[PASS] Queue creation, invalid arguments and close behaviour\n");
}

/* -------------------------------------------------------------------------
 * Test 2: nonblocking operations and output ownership
 * ------------------------------------------------------------------------- */

static void test_nonblocking_operations_and_ownership(void)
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

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);

    printf("[PASS] Nonblocking operations and output-pointer ownership\n");
}

/* -------------------------------------------------------------------------
 * Test 3: FIFO, full queue and circular wraparound
 * ------------------------------------------------------------------------- */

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
    assert(get_queue_size(queue) == 3);

    /* A full-queue failure leaves ownership with the caller. */
    assert(task_queue_try_push(queue, d) == TASK_QUEUE_FULL);
    expect_message(d, "D");
    destroy_log_task(d);

    log_task_t *out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "A");
    destroy_log_task(out);

    d = make_task("D");
    assert(task_queue_try_push(queue, d) == TASK_QUEUE_OK);
    assert(get_queue_size(queue) == 3);

    const char *expected[] = {"B", "C", "D"};
    size_t expected_count = sizeof(expected) / sizeof(expected[0]);

    for (size_t i = 0; i < expected_count; i++) {
        out = NULL;
        assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
        expect_message(out, expected[i]);
        destroy_log_task(out);
    }

    assert(get_queue_size(queue) == 0);
    out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_EMPTY);
    assert(out == NULL);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);

    printf("[PASS] FIFO ordering, full queue and circular wraparound\n");
}

/* -------------------------------------------------------------------------
 * Test 4: queue destruction with pending tasks
 * ------------------------------------------------------------------------- */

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
    assert(get_queue_size(queue) == 3);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);

    printf("[PASS] Destruction of pending tasks after wraparound\n");
}

/* -------------------------------------------------------------------------
 * Blocking operation thread arguments
 * ------------------------------------------------------------------------- */

typedef struct {
    task_queue_t *queue;
    start_gate_t *gate;
    log_task_t *task;
    task_queue_status_t status;
    atomic_bool finished;
} blocking_pop_args_t;

typedef struct {
    task_queue_t *queue;
    start_gate_t *gate;
    log_task_t *task;
    task_queue_status_t status;
    atomic_bool finished;
} blocking_push_args_t;

static void *blocking_pop_thread(void *argument)
{
    blocking_pop_args_t *args = argument;

    start_gate_signal(args->gate);
    args->status = task_queue_pop(args->queue, &args->task);
    atomic_store(&args->finished, true);

    return NULL;
}

static void *blocking_push_thread(void *argument)
{
    blocking_push_args_t *args = argument;

    start_gate_signal(args->gate);
    args->status = task_queue_push(args->queue, args->task);

    if (args->status == TASK_QUEUE_OK) {
        /* Ownership transferred to the queue. */
        args->task = NULL;
    }

    atomic_store(&args->finished, true);
    return NULL;
}

/* -------------------------------------------------------------------------
 * Test 5: a blocked consumer wakes when a producer inserts a task
 * ------------------------------------------------------------------------- */

static void test_blocking_pop_wakes_when_task_arrives(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(1, &queue) == TASK_QUEUE_OK);

    start_gate_t gate;
    start_gate_init(&gate);

    blocking_pop_args_t args = {
        .queue = queue,
        .gate = &gate,
        .task = NULL,
        .status = TASK_QUEUE_SYNC_ERROR
    };
    atomic_init(&args.finished, false);

    pthread_t consumer;
    assert(pthread_create(&consumer, NULL, blocking_pop_thread, &args) == 0);

    start_gate_wait(&gate);
    pause_briefly();
    assert(!atomic_load(&args.finished));

    log_task_t *task = make_task("wake blocked consumer");
    assert(task_queue_try_push(queue, task) == TASK_QUEUE_OK);

    assert(pthread_join(consumer, NULL) == 0);
    assert(args.status == TASK_QUEUE_OK);
    expect_message(args.task, "wake blocked consumer");
    destroy_log_task(args.task);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);
    start_gate_destroy(&gate);

    printf("[PASS] Blocking consumer wakes when a task arrives\n");
}

/* -------------------------------------------------------------------------
 * Test 6: a blocked producer wakes when a consumer frees capacity
 * ------------------------------------------------------------------------- */

static void test_blocking_push_wakes_when_space_available(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(1, &queue) == TASK_QUEUE_OK);

    log_task_t *first = make_task("occupies only slot");
    assert(task_queue_try_push(queue, first) == TASK_QUEUE_OK);

    start_gate_t gate;
    start_gate_init(&gate);

    blocking_push_args_t args = {
        .queue = queue,
        .gate = &gate,
        .task = make_task("blocked producer task"),
        .status = TASK_QUEUE_SYNC_ERROR
    };
    atomic_init(&args.finished, false);

    pthread_t producer;
    assert(pthread_create(&producer, NULL, blocking_push_thread, &args) == 0);

    start_gate_wait(&gate);
    pause_briefly();
    assert(!atomic_load(&args.finished));

    log_task_t *out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "occupies only slot");
    destroy_log_task(out);

    assert(pthread_join(producer, NULL) == 0);
    assert(args.status == TASK_QUEUE_OK);
    assert(args.task == NULL);

    out = NULL;
    assert(task_queue_try_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "blocked producer task");
    destroy_log_task(out);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);
    start_gate_destroy(&gate);

    printf("[PASS] Blocking producer wakes when space becomes available\n");
}

/* -------------------------------------------------------------------------
 * Test 7: close wakes a consumer waiting on an empty queue
 * ------------------------------------------------------------------------- */

static void test_close_wakes_waiting_consumer(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(2, &queue) == TASK_QUEUE_OK);

    start_gate_t gate;
    start_gate_init(&gate);

    blocking_pop_args_t args = {
        .queue = queue,
        .gate = &gate,
        .task = NULL,
        .status = TASK_QUEUE_SYNC_ERROR
    };
    atomic_init(&args.finished, false);

    pthread_t consumer;
    assert(pthread_create(&consumer, NULL, blocking_pop_thread, &args) == 0);

    start_gate_wait(&gate);
    pause_briefly();
    assert(!atomic_load(&args.finished));

    assert(task_queue_close(queue) == TASK_QUEUE_OK);

    assert(pthread_join(consumer, NULL) == 0);
    assert(args.status == TASK_QUEUE_CLOSED);
    assert(args.task == NULL);

    assert(task_queue_close(queue) == TASK_QUEUE_OK);
    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);
    start_gate_destroy(&gate);

    printf("[PASS] Closing queue wakes a waiting consumer\n");
}

/* -------------------------------------------------------------------------
 * Test 8: close wakes a producer; consumers can still drain queued work
 * ------------------------------------------------------------------------- */

static void test_close_wakes_waiting_producer_and_drains_queue(void)
{
    task_queue_t *queue = NULL;
    assert(task_queue_create(1, &queue) == TASK_QUEUE_OK);

    log_task_t *pending = make_task("pending before close");
    assert(task_queue_try_push(queue, pending) == TASK_QUEUE_OK);

    start_gate_t gate;
    start_gate_init(&gate);

    blocking_push_args_t args = {
        .queue = queue,
        .gate = &gate,
        .task = make_task("producer retains after close"),
        .status = TASK_QUEUE_SYNC_ERROR
    };
    atomic_init(&args.finished, false);

    pthread_t producer;
    assert(pthread_create(&producer, NULL, blocking_push_thread, &args) == 0);

    start_gate_wait(&gate);
    pause_briefly();
    assert(!atomic_load(&args.finished));

    assert(task_queue_close(queue) == TASK_QUEUE_OK);

    assert(pthread_join(producer, NULL) == 0);
    assert(args.status == TASK_QUEUE_CLOSED);

    /* Failed insertion means the producer still owns this task. */
    expect_message(args.task, "producer retains after close");
    destroy_log_task(args.task);
    args.task = NULL;

    /* A closed queue still allows consumers to drain pending tasks. */
    log_task_t *out = NULL;
    assert(task_queue_pop(queue, &out) == TASK_QUEUE_OK);
    expect_message(out, "pending before close");
    destroy_log_task(out);

    out = NULL;
    assert(task_queue_pop(queue, &out) == TASK_QUEUE_CLOSED);
    assert(out == NULL);

    assert(task_queue_destroy(queue) == TASK_QUEUE_OK);
    start_gate_destroy(&gate);

    printf("[PASS] Closing queue wakes producer and preserves drain behaviour\n");
}

int main(void)
{
    test_create_and_invalid_arguments();
    test_nonblocking_operations_and_ownership();
    test_fifo_full_and_wraparound();
    test_destroy_with_pending_tasks_after_wraparound();
    test_blocking_pop_wakes_when_task_arrives();
    test_blocking_push_wakes_when_space_available();
    test_close_wakes_waiting_consumer();
    test_close_wakes_waiting_producer_and_drains_queue();

    printf("\nAll task queue tests passed.\n");
    return 0;
}
