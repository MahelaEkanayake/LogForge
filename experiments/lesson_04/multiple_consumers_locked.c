#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#define QUEUE_CAPACITY 4
#define TASK_COUNT 12
#define NUM_WORKERS 3
#define STOP_VALUE -1


/* Task queue */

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


/* Worker arguments */

typedef struct
{
    task_queue_t *queue;
    int worker_id;

} worker_arg_t;


/* Check pthread errors */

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


/* Insert task */

static void queue_push(task_queue_t *queue, int task)
{
    check_error(
        pthread_mutex_lock(&queue->mutex),
        "Producer mutex lock"
    );

    while (queue->count == QUEUE_CAPACITY)
    {
        printf("Producer: Queue full. Waiting...\n");

        check_error(
            pthread_cond_wait(
                &queue->not_full,
                &queue->mutex
            ),
            "not_full wait"
        );
    }

    queue->items[queue->tail] = task;

    queue->tail = (queue->tail + 1) % QUEUE_CAPACITY;

    queue->count++;

    check_error(
        pthread_cond_signal(&queue->not_empty),
        "not_empty signal"
    );

    check_error(
        pthread_mutex_unlock(&queue->mutex),
        "Producer mutex unlock"
    );

    if (task == STOP_VALUE)
    {
        printf("Producer: Shutdown signal inserted.\n");
    }
    else
    {
        printf("Producer: Inserted task %d.\n", task);
    }
}


/* Remove task */

static int queue_pop(task_queue_t *queue)
{
    check_error(
        pthread_mutex_lock(&queue->mutex),
        "Consumer mutex lock"
    );

    while (queue->count == 0)
    {
        check_error(
            pthread_cond_wait(
                &queue->not_empty,
                &queue->mutex
            ),
            "not_empty wait"
        );
    }

    int task = queue->items[queue->head];

    queue->head = (queue->head + 1) % QUEUE_CAPACITY;

    queue->count--;

    sleep_ms(200);

    check_error(
        pthread_cond_signal(&queue->not_full),
        "not_full signal"
    );

    check_error(
        pthread_mutex_unlock(&queue->mutex),
        "Consumer mutex unlock"
    );

    return task;
}


/* Producer thread */

static void *producer(void *arg)
{
    task_queue_t *queue = arg;

    for (int i = 1; i <= TASK_COUNT; i++)
    {
        queue_push(queue, i);

        sleep_ms(30);
    }

    printf("\nProducer: All normal tasks submitted.\n");

    /*
     * One shutdown signal for each worker.
     */

    for (int i = 0; i < NUM_WORKERS; i++)
    {
        queue_push(queue, STOP_VALUE);
    }

    printf("Producer: Production completed.\n");

    return NULL;
}


/* Consumer threads */

static void *consumer(void *arg)
{
    worker_arg_t *worker = arg;

    int worker_id = worker->worker_id;

    task_queue_t *queue = worker->queue;

    int processed_count = 0;

    while (1)
    {
        int task = queue_pop(queue);

        if (task == STOP_VALUE)
        {
            printf("Worker %d: Shutdown signal received.\n",
                   worker_id);

            break;
        }

        printf("Worker %d: Processing task %d.\n",
               worker_id, task);

        

        processed_count++;

        printf("Worker %d: Finished task %d.\n",
               worker_id, task);
    }

    printf("Worker %d: Processed %d tasks.\n",
           worker_id, processed_count);

    return NULL;
}


/* Main */

int main(void)
{
    task_queue_t queue;

    pthread_t producer_thread;
    pthread_t workers[NUM_WORKERS];

    worker_arg_t worker_args[NUM_WORKERS];

    queue_init(&queue);

    printf("LogForge: Multiple Consumer Experiment\n\n");

    /*
     * Create consumer threads.
     */

    for (int i = 0; i < NUM_WORKERS; i++)
    {
        worker_args[i].queue = &queue;
        worker_args[i].worker_id = i + 1;

        check_error(
            pthread_create(
                &workers[i],
                NULL,
                consumer,
                &worker_args[i]
            ),
            "Worker creation"
        );
    }

    /*
     * Create producer.
     */

    check_error(
        pthread_create(
            &producer_thread,
            NULL,
            producer,
            &queue
        ),
        "Producer creation"
    );

    /*
     * Wait for producer.
     */

    check_error(
        pthread_join(producer_thread, NULL),
        "Producer join"
    );

    /*
     * Wait for all workers.
     */

    for (int i = 0; i < NUM_WORKERS; i++)
    {
        check_error(
            pthread_join(workers[i], NULL),
            "Worker join"
        );
    }

    /*
     * Cleanup synchronization objects.
     */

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

    printf("\nMain: All workers completed successfully.\n");

    return 0;
}