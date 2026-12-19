#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "task_queue.h"

#define PRODUCER_COUNT       4
#define CONSUMER_COUNT       4
#define TASKS_PER_PRODUCER   1500
#define TOTAL_TASKS          (PRODUCER_COUNT * TASKS_PER_PRODUCER)
#define QUEUE_CAPACITY       31

typedef struct {
    task_queue_t *queue;
    atomic_size_t consumed;
    atomic_bool failed;
    atomic_int *seen;
} test_context_t;

typedef struct {
    test_context_t *context;
    size_t producer_id;
} producer_args_t;

typedef struct {
    test_context_t *context;
} consumer_args_t;

/* Set the failure flag and close the queue so blocked peers wake up. */
static void fail_and_close(test_context_t *context)
{
    atomic_store(&context->failed, true);

    if (task_queue_close(context->queue) != TASK_QUEUE_OK) {
        /* A synchronization failure makes safe recovery impossible. */
        abort();
    }
}

static void join_or_abort(pthread_t thread)
{
    if (pthread_join(thread, NULL) != 0) {
        /* Do not destroy shared state if a worker may still be running. */
        abort();
    }
}

/* Create tasks and submit them using the blocking producer operation. */
static void *producer_thread(void *argument)
{
    producer_args_t *args = argument;
    test_context_t *context = args->context;

    for (size_t i = 0; i < TASKS_PER_PRODUCER; i++) {
        if (atomic_load(&context->failed)) {
            return NULL;
        }

        size_t task_id =
            args->producer_id * TASKS_PER_PRODUCER + i;

        char line[160];
        int written = snprintf(
            line,
            sizeof(line),
            "2026-12-18T19:00:00Z|INFO|concurrent-test|%zu",
            task_id
        );

        if (written < 0 || (size_t)written >= sizeof(line)) {
            fail_and_close(context);
            return NULL;
        }

        log_task_t *task = create_log_task(line);

        if (task == NULL) {
            fail_and_close(context);
            return NULL;
        }

        task_queue_status_t status = task_queue_push(context->queue, task);

        if (status != TASK_QUEUE_OK) {
            /* Insertion failed; the producer still owns the task. */
            destroy_log_task(task);

            if (status != TASK_QUEUE_CLOSED ||
                !atomic_load(&context->failed)) {
                fail_and_close(context);
            }

            return NULL;
        }

        /* Successful push transferred ownership to the queue. */
        task = NULL;
    }

    return NULL;
}

/* Parse a task ID and atomically reject out-of-range or duplicate IDs. */
static int validate_task(test_context_t *context, const log_task_t *task)
{
    if (task == NULL || task->record.message == NULL) {
        return -1;
    }

    const char *message = task->record.message;
    char *end = NULL;
    errno = 0;

    unsigned long long id = strtoull(message, &end, 10);

    if (errno != 0 || end == message || *end != '\0' || id >= TOTAL_TASKS) {
        return -1;
    }

    int previous = atomic_exchange(&context->seen[(size_t)id], 1);

    return previous == 0 ? 0 : -1;
}

/* Consume tasks with the blocking consumer operation. */
static void *consumer_thread(void *argument)
{
    consumer_args_t *args = argument;
    test_context_t *context = args->context;

    for (;;) {
        log_task_t *task = NULL;
        task_queue_status_t status = task_queue_pop(context->queue, &task);

        if (status == TASK_QUEUE_CLOSED) {
            return NULL;
        }

        if (status != TASK_QUEUE_OK || task == NULL) {
            if (task != NULL) {
                destroy_log_task(task);
            }

            fail_and_close(context);
            return NULL;
        }

        atomic_fetch_add(&context->consumed, 1);

        if (validate_task(context, task) != 0) {
            destroy_log_task(task);
            fail_and_close(context);
            return NULL;
        }

        /* The consumer owns and releases each successfully popped task. */
        destroy_log_task(task);
    }
}

int main(void)
{
    test_context_t context;
    context.queue = NULL;
    atomic_init(&context.consumed, 0);
    atomic_init(&context.failed, false);

    context.seen = calloc(TOTAL_TASKS, sizeof(*context.seen));

    if (context.seen == NULL) {
        fprintf(stderr, "Failed to allocate task validation array.\n");
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < TOTAL_TASKS; i++) {
        atomic_init(&context.seen[i], 0);
    }

    task_queue_status_t queue_status =
        task_queue_create(QUEUE_CAPACITY, &context.queue);

    if (queue_status != TASK_QUEUE_OK) {
        fprintf(stderr, "Failed to create queue: %d\n", queue_status);
        free(context.seen);
        return EXIT_FAILURE;
    }

    pthread_t producers[PRODUCER_COUNT];
    pthread_t consumers[CONSUMER_COUNT];
    producer_args_t producer_args[PRODUCER_COUNT];
    consumer_args_t consumer_args[CONSUMER_COUNT];

    size_t producers_created = 0;
    size_t consumers_created = 0;

    /* Start consumers first; they block until tasks arrive or queue closes. */
    for (size_t i = 0; i < CONSUMER_COUNT; i++) {
        consumer_args[i].context = &context;

        int result = pthread_create(
            &consumers[i],
            NULL,
            consumer_thread,
            &consumer_args[i]
        );

        if (result != 0) {
            fprintf(stderr, "Consumer creation failed: %s\n", strerror(result));
            fail_and_close(&context);
            break;
        }

        consumers_created++;
    }

    /* Start producers only when all consumers were created. */
    if (consumers_created == CONSUMER_COUNT) {
        for (size_t i = 0; i < PRODUCER_COUNT; i++) {
            producer_args[i].context = &context;
            producer_args[i].producer_id = i;

            int result = pthread_create(
                &producers[i],
                NULL,
                producer_thread,
                &producer_args[i]
            );

            if (result != 0) {
                fprintf(stderr, "Producer creation failed: %s\n", strerror(result));
                fail_and_close(&context);
                break;
            }

            producers_created++;
        }
    }

    /* Wait for every producer that was successfully created. */
    for (size_t i = 0; i < producers_created; i++) {
        join_or_abort(producers[i]);
    }

    /* No further producer can insert; wake consumers to drain and exit. */
    if (task_queue_close(context.queue) != TASK_QUEUE_OK) {
        abort();
    }

    for (size_t i = 0; i < consumers_created; i++) {
        join_or_abort(consumers[i]);
    }

    size_t consumed = atomic_load(&context.consumed);
    bool success = !atomic_load(&context.failed) && consumed == TOTAL_TASKS;

    if (success) {
        for (size_t i = 0; i < TOTAL_TASKS; i++) {
            if (atomic_load(&context.seen[i]) != 1) {
                success = false;
                break;
            }
        }
    }

    size_t remaining = 0;
    if (task_queue_size(context.queue, &remaining) != TASK_QUEUE_OK ||
        remaining != 0) {
        success = false;
    }

    if (task_queue_destroy(context.queue) != TASK_QUEUE_OK) {
        success = false;
    }

    free(context.seen);

    if (!success) {
        fprintf(
            stderr,
            "Concurrent blocking queue test FAILED. Consumed %zu of %d tasks.\n",
            consumed,
            TOTAL_TASKS
        );
        return EXIT_FAILURE;
    }

    printf("Producers:          %d\n", PRODUCER_COUNT);
    printf("Consumers:          %d\n", CONSUMER_COUNT);
    printf("Tasks per producer: %d\n", TASKS_PER_PRODUCER);
    printf("Total tasks:        %d\n", TOTAL_TASKS);
    printf("Consumed tasks:     %zu\n", consumed);
    printf("Queue capacity:     %d\n", QUEUE_CAPACITY);
    printf("Queue shutdown:     graceful\n");
    printf("Synchronization:    blocking push/pop with condition variables\n");
    printf("\n[PASS] Blocking concurrent producer-consumer stress test\n");

    return EXIT_SUCCESS;
}
