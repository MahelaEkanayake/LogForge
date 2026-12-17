#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#define QUEUE_CAPACITY 3
#define TASK_COUNT 10
#define STOP_VALUE -1

typedef struct
{
    int items[QUEUE_CAPACITY];

    size_t head;
    size_t tail;
    size_t count;

    pthread_mutex_t mutex;

    pthread_cond_t not_empty;
    pthread_cond_t not_full;

} task_queue_t;


/* Check pthread operation results */

static void check_error(int result, const char *operation)
{
    if (result != 0)
    {
        fprintf(stderr, "%s failed: %s\n",
                operation, strerror(result));

        exit(EXIT_FAILURE);
    }
}


/* Delay helper */

static void sleep_ms(long milliseconds)
{
    struct timespec delay =
    {
        .tv_sec = milliseconds / 1000,
        .tv_nsec = (milliseconds % 1000) * 1000000L
    };

    while (nanosleep(&delay, &delay) == -1 && errno == EINTR)
    {
    }
}


/* Initialize queue */

static void queue_init(task_queue_t *queue)
{
    queue->head = 0;
    queue->tail = 0;
    queue->count = 0;

    check_error(
        pthread_mutex_init(&queue->mutex, NULL),
        "Mutex initialization"
    );

    check_error(
        pthread_cond_init(&queue->not_empty, NULL),
        "not_empty initialization"
    );

    check_error(
        pthread_cond_init(&queue->not_full, NULL),
        "not_full initialization"
    );
}


/* Insert an item */

static void queue_push(task_queue_t *queue, int item)
{
    check_error(
        pthread_mutex_lock(&queue->mutex),
        "Producer mutex lock"
    );

    while (queue->count == QUEUE_CAPACITY)
    {
        printf("Producer: Queue full. Waiting...\n");[]

        check_error(
            pthread_cond_wait(
                &queue->not_full,
                &queue->mutex
            ),
            "not_full wait"
        );
    }

    queue->items[queue->tail] = item;

    queue->tail = (queue->tail + 1) % QUEUE_CAPACITY;

    queue->count++;

    printf("Producer: Inserted task %d (queue size: %zu)\n",
           item, queue->count);

    check_error(
        pthread_cond_signal(&queue->not_empty),
        "not_empty signal"
    );

    check_error(
        pthread_mutex_unlock(&queue->mutex),
        "Producer mutex unlock"
    );
}


/* Remove an item */

static int queue_pop(task_queue_t *queue)
{
    check_error(
        pthread_mutex_lock(&queue->mutex),
        "Consumer mutex lock"
    );

    while (queue->count == 0)
    {
        printf("Consumer: Queue empty. Waiting...\n");

        check_error(
            pthread_cond_wait(
                &queue->not_empty,
                &queue->mutex
            ),
            "not_empty wait"
        );
    }

    int item = queue->items[queue->head];

    queue->head = (queue->head + 1) % QUEUE_CAPACITY;

    queue->count--;

    printf("Consumer: Removed task %d (queue size: %zu)\n",
           item, queue->count);

    check_error(
        pthread_cond_signal(&queue->not_full),
        "not_full signal"
    );

    check_error(
        pthread_mutex_unlock(&queue->mutex),
        "Consumer mutex unlock"
    );

    return item;
}


/* Producer thread */

static void *producer(void *arg)
{
    task_queue_t *queue = arg;

    for (int i = 1; i <= TASK_COUNT; i++)
    {
        queue_push(queue, i);

        sleep_ms(20);
    }

    /* Notify consumer that production is complete */

    queue_push(queue, STOP_VALUE);

    printf("Producer: Finished producing tasks.\n");

    return NULL;
}


/* Consumer thread */

static void *consumer(void *arg)
{
    task_queue_t *queue = arg;

    while (1)
    {
        int task = queue_pop(queue);

        if (task == STOP_VALUE)
        {
            printf("Consumer: Received shutdown signal.\n");
            break;
        }

        printf("Consumer: Processing task %d...\n", task);

        sleep_ms(120);
    }

    return NULL;
}


/* Main */

int main(void)
{
    task_queue_t queue;

    pthread_t producer_thread;
    pthread_t consumer_thread;

    queue_init(&queue);

    check_error(
        pthread_create(
            &consumer_thread,
            NULL,
            consumer,
            &queue
        ),
        "Consumer creation"
    );

    /* Give consumer time to encounter an empty queue. */

    sleep_ms(100);

    check_error(
        pthread_create(
            &producer_thread,
            NULL,
            producer,
            &queue
        ),
        "Producer creation"
    );

    check_error(
        pthread_join(producer_thread, NULL),
        "Producer join"
    );

    check_error(
        pthread_join(consumer_thread, NULL),
        "Consumer join"
    );

    check_error(
        pthread_cond_destroy(&queue.not_empty),
        "not_empty destruction"
    );

    check_error(
        pthread_cond_destroy(&queue.not_full),
        "not_full destruction"
    );

    check_error(
        pthread_mutex_destroy(&queue.mutex),
        "Mutex destruction"
    );

    printf("\nMain: All tasks completed successfully.\n");

    return 0;
}