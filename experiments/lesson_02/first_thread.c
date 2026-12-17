#include <stdio.h>
#include <pthread.h>

void *worker_function(void *arg)
{
    (void)arg;

    printf("Worker thread: Hello from the worker!\n");

    return NULL;
}

int main(void)
{
    pthread_t worker;

    printf("Main thread: Starting...\n");

    int result = pthread_create(
        &worker,
        NULL,
        worker_function,
        NULL
    );

    if (result != 0)
    {
        printf("Failed to create worker thread.\n");
        return 1;
    }

    printf("Main thread: Worker created.\n");

    pthread_join(worker, NULL);

    printf("Main thread: Worker finished.\n");

    return 0;
}