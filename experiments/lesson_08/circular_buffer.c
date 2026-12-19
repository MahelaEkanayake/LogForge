/*
 * LogForge - Lesson 08: Circular buffer fundamentals
 *
 * This is a standalone, sequential experiment. It is NOT thread-safe.
 * The production bounded queue in M3 will add mutexes and condition
 * variables around the same basic circular-buffer operations.
 *
 * Build:
 *   gcc -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Werror \
 *       -std=c11 -g experiments/lesson_08/circular_buffer.c \
 *       -o /tmp/circular_buffer
 *
 * Run:
 *   /tmp/circular_buffer
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * Circular buffer state.
 *
 * head: index of the next element to remove.
 * tail: index where the next element will be inserted.
 * count: number of elements currently stored.
 * capacity: maximum number of elements the buffer can hold.
 *
 * This structure owns the memory referenced by buffer after a
 * successful circular_buffer_init().
 */
typedef struct {
    int *buffer;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
} circular_buffer_t;

/*
 * Initialize a fresh (zero-initialized) circular buffer.
 *
 * Returns 0 on success and -1 on invalid arguments or allocation failure.
 * Do not call this on an already initialized buffer; destroy it first.
 */
int circular_buffer_init(circular_buffer_t *queue, size_t capacity)
{
    if (queue == NULL || capacity == 0U ||
        capacity > SIZE_MAX / sizeof(*queue->buffer)) {
        return -1;
    }

    /* Leave a predictable empty state if allocation fails. */
    *queue = (circular_buffer_t){0};

    int *storage = malloc(capacity * sizeof(*storage));
    if (storage == NULL) {
        return -1;
    }

    queue->buffer = storage;
    queue->capacity = capacity;
    queue->head = 0U;
    queue->tail = 0U;
    queue->count = 0U;

    return 0;
}

/*
 * Insert value at the tail of the buffer.
 *
 * Returns 0 on success and -1 if the queue is invalid or full.
 */
int circular_buffer_push(circular_buffer_t *queue, int value)
{
    if (queue == NULL || queue->buffer == NULL ||
        queue->capacity == 0U || queue->count > queue->capacity ||
        queue->head >= queue->capacity || queue->tail >= queue->capacity) {
        return -1;
    }

    if (queue->count == queue->capacity) {
        return -1;
    }

    queue->buffer[queue->tail] = value;
    queue->tail = (queue->tail + 1U) % queue->capacity;
    queue->count++;

    return 0;
}

/*
 * Remove the oldest value and write it to value_out.
 *
 * Returns 0 on success and -1 if the queue is invalid, empty,
 * or value_out is NULL. On failure, value_out is left unchanged.
 */
int circular_buffer_pop(circular_buffer_t *queue, int *value_out)
{
    if (queue == NULL || value_out == NULL || queue->buffer == NULL ||
        queue->capacity == 0U || queue->count > queue->capacity ||
        queue->head >= queue->capacity || queue->tail >= queue->capacity) {
        return -1;
    }

    if (queue->count == 0U) {
        return -1;
    }

    *value_out = queue->buffer[queue->head];
    queue->head = (queue->head + 1U) % queue->capacity;
    queue->count--;

    return 0;
}

/*
 * Release the buffer's allocation and reset the structure.
 * It is safe to call this with NULL or on a zero-initialized buffer.
 */
void circular_buffer_destroy(circular_buffer_t *queue)
{
    if (queue == NULL) {
        return;
    }

    free(queue->buffer);
    *queue = (circular_buffer_t){0};
}

static void print_state(const char *label, const circular_buffer_t *queue)
{
    printf("%-24s head=%zu tail=%zu count=%zu/%zu\n",
           label,
           queue->head,
           queue->tail,
           queue->count,
           queue->capacity);
}

static int check_push(circular_buffer_t *queue,
                      int value,
                      int expected_status,
                      const char *description)
{
    int actual_status = circular_buffer_push(queue, value);

    if (actual_status != expected_status) {
        fprintf(stderr,
                "[FAIL] %s: expected status %d, got %d\n",
                description,
                expected_status,
                actual_status);
        return -1;
    }

    printf("[PASS] %s\n", description);
    return 0;
}

static int check_pop(circular_buffer_t *queue,
                     int expected_value,
                     const char *description)
{
    int actual_value = 0;

    if (circular_buffer_pop(queue, &actual_value) != 0) {
        fprintf(stderr, "[FAIL] %s: pop unexpectedly failed\n", description);
        return -1;
    }

    if (actual_value != expected_value) {
        fprintf(stderr,
                "[FAIL] %s: expected %d, got %d\n",
                description,
                expected_value,
                actual_value);
        return -1;
    }

    printf("[PASS] %s (value=%d)\n", description, actual_value);
    return 0;
}

int main(void)
{
    circular_buffer_t queue = {0};

    if (circular_buffer_init(&queue, 0U) != -1) {
        fprintf(stderr, "[FAIL] zero-capacity initialization should fail\n");
        return EXIT_FAILURE;
    }
    puts("[PASS] zero-capacity initialization is rejected");

    if (circular_buffer_init(&queue, 5U) != 0) {
        fprintf(stderr, "[FAIL] circular buffer initialization failed\n");
        return EXIT_FAILURE;
    }
    puts("[PASS] initialize capacity-5 buffer");
    print_state("Initial state", &queue);

    int empty_value = 1234;
    if (circular_buffer_pop(&queue, &empty_value) != -1 ||
        empty_value != 1234) {
        fprintf(stderr, "[FAIL] empty pop should fail without changing output\n");
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    puts("[PASS] pop from empty buffer is rejected");

    if (check_push(&queue, 10, 0, "push 10") != 0 ||
        check_push(&queue, 20, 0, "push 20") != 0 ||
        check_push(&queue, 30, 0, "push 30") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    print_state("After pushing 10,20,30", &queue);

    if (check_pop(&queue, 10, "pop oldest value 10") != 0 ||
        check_pop(&queue, 20, "pop next value 20") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    print_state("After popping 10,20", &queue);

    if (check_push(&queue, 40, 0, "push 40 (wraparound begins)") != 0 ||
        check_push(&queue, 50, 0, "push 50") != 0 ||
        check_push(&queue, 60, 0, "push 60") != 0 ||
        check_push(&queue, 70, 0, "push 70 (buffer becomes full)") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    print_state("Full buffer", &queue);

    if (check_push(&queue, 80, -1, "push 80 is rejected when full") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }

    if (check_pop(&queue, 30, "pop 30 to make one slot") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }

    if (check_push(&queue, 80, 0, "push 80 after a slot opens") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    print_state("Full after wraparound", &queue);

    if (check_pop(&queue, 40, "pop 40") != 0 ||
        check_pop(&queue, 50, "pop 50") != 0 ||
        check_pop(&queue, 60, "pop 60") != 0 ||
        check_pop(&queue, 70, "pop 70") != 0 ||
        check_pop(&queue, 80, "pop 80") != 0) {
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    print_state("After draining buffer", &queue);

    if (circular_buffer_pop(&queue, &empty_value) != -1) {
        fprintf(stderr, "[FAIL] pop from drained buffer should fail\n");
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    puts("[PASS] pop after draining is rejected");

    if (circular_buffer_push(NULL, 99) != -1 ||
        circular_buffer_pop(&queue, NULL) != -1) {
        fprintf(stderr, "[FAIL] invalid arguments should be rejected\n");
        circular_buffer_destroy(&queue);
        return EXIT_FAILURE;
    }
    puts("[PASS] invalid operation arguments are rejected");

    circular_buffer_destroy(&queue);
    if (queue.buffer != NULL || queue.capacity != 0U ||
        queue.head != 0U || queue.tail != 0U || queue.count != 0U) {
        fprintf(stderr, "[FAIL] destroy did not reset the structure\n");
        return EXIT_FAILURE;
    }
    puts("[PASS] destroy releases storage and resets state");

    circular_buffer_destroy(NULL);
    puts("[PASS] destroy accepts NULL");

    puts("\nAll circular buffer checks passed.");
    return EXIT_SUCCESS;
}
