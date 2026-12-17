#include <stdio.h>
#include <pthread.h>
#include <string.h>

#define NUM_THREADS 4
#define ITERATIONS 5000000

long long shared_counter = 0;

pthread_mutex_t counter_mutex;

void *worker_function(void *arg)
{
    (void)arg;

    for (int i = 0; i < ITERATIONS; i++)
    {
        /* Acquire the mutex */
        int result = pthread_mutex_lock(&counter_mutex);

        if (result != 0)
        {
            fprintf(stderr, "Mutex lock failed: %s\n",
                    strerror(result));
            return NULL;
        }

        /* Critical section */
        shared_counter++;

        /* Release the mutex */
        result = pthread_mutex_unlock(&counter_mutex);

        if (result != 0)
        {
            fprintf(stderr, "Mutex unlock failed: %s\n",
                    strerror(result));
            return NULL;
        }
    }

    return NULL;
}

int main(void)
{
    pthread_t workers[NUM_THREADS];

    int result = pthread_mutex_init(&counter_mutex, NULL);

    if (result != 0)
    {
        fprintf(stderr, "Mutex initialization failed: %s\n",
                strerror(result));
        return 1;
    }

    printf("Starting mutex experiment...\n");

    int created = 0;

    for (int i = 0; i < NUM_THREADS; i++)
    {
        result = pthread_create(
            &workers[i],
            NULL,
            worker_function,
            NULL
        );

        if (result != 0)
        {
            fprintf(stderr, "Thread creation failed: %s\n",
                    strerror(result));
            break;
        }

        created++;
    }

    for (int i = 0; i < created; i++)
    {
        result = pthread_join(workers[i], NULL);

        if (result != 0)
        {
            fprintf(stderr, "Thread join failed: %s\n",
                    strerror(result));
            return 1;
        }
    }

    printf("Expected counter: %lld\n",
           (long long)NUM_THREADS * ITERATIONS);

    printf("Actual counter:   %lld\n", shared_counter);

    result = pthread_mutex_destroy(&counter_mutex);

    if (result != 0)
    {
        fprintf(stderr, "Mutex destruction failed: %s\n",
                strerror(result));
        return 1;
    }

    return 0;
}