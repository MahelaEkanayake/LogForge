#include <stdio.h>
#include <pthread.h>

void *worker_function(void *arg)
{
    int *number = (int *)arg;

    printf("Worker received number: %d\n", *number);

    return NULL;
}

int main(void)
{
    pthread_t workers[3];

    int numbers[3] = {10, 20, 30};

    for (int i = 0; i < 3; i++)
    {
        int result = pthread_create(
            &workers[i],
            NULL,
            worker_function,
            &numbers[i]
        );

        if (result != 0)
        {
            fprintf(stderr, "Failed to create worker %d\n", i);

            for (int j = 0; j < i; j++)
            {
                pthread_join(workers[j], NULL);
            }

            return 1;
        }
    }

    for (int i = 0; i < 3; i++)
    {
        pthread_join(workers[i], NULL);
    }

    printf("Main: All workers completed.\n");

    return 0;
}