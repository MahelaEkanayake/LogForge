#include <stdio.h>
#include <pthread.h>

#define NUM_THREADS 4
#define ITERATIONS 5000000

long long shared_counter = 0;

void *worker_function(void *arg)
{
    (void)arg;

    for (int i = 0; i < ITERATIONS; i++)
    {
        shared_counter++;
    }

    return NULL;
}

int main(void)
{
    pthread_t workers[NUM_THREADS];

    printf("Starting race condition experiment...\n");

    for (int i = 0; i < NUM_THREADS; i++)
    {
        int result = pthread_create(
            &workers[i],
            NULL,
            worker_function,
            NULL
        );

        if (result != 0)
        {
            fprintf(stderr, "Thread creation failed.\n");

            for (int j = 0; j < i; j++)
            {
                pthread_join(workers[j], NULL);
            }

            return 1;
        }
    }

    for (int i = 0; i < NUM_THREADS; i++)
    {
        pthread_join(workers[i], NULL);
    }

    printf("Expected counter: %lld\n",
           (long long)NUM_THREADS * ITERATIONS);

    printf("Actual counter:   %lld\n", shared_counter);

    return 0;
}