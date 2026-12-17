#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>

pthread_mutex_t mailbox_mutex;
pthread_cond_t item_available;

int mailbox_item = 0;
int item_ready = 0;

void check_error(int result, const char *operation)
{
    if (result != 0)
    {
        fprintf(stderr, "%s: %s\n",
                operation, strerror(result));

        exit(EXIT_FAILURE);
    }
}

void *producer(void *arg)
{
    (void)arg;

    check_error(
        pthread_mutex_lock(&mailbox_mutex),
        "Producer mutex lock"
    );

    mailbox_item = 42;
    item_ready = 1;

    printf("Producer: Placed item %d in mailbox.\n",
           mailbox_item);

    check_error(
        pthread_cond_signal(&item_available),
        "Condition signal"
    );

    check_error(
        pthread_mutex_unlock(&mailbox_mutex),
        "Producer mutex unlock"
    );

    return NULL;
}

void *consumer(void *arg)
{
    (void)arg;

    check_error(
        pthread_mutex_lock(&mailbox_mutex),
        "Consumer mutex lock"
    );

    while (item_ready == 0)
    {
        printf("Consumer: Mailbox empty. Waiting...\n");

        check_error(
            pthread_cond_wait(
                &item_available,
                &mailbox_mutex
            ),
            "Condition wait"
        );
    }

    int received_item = mailbox_item;

    item_ready = 0;

    check_error(
        pthread_mutex_unlock(&mailbox_mutex),
        "Consumer mutex unlock"
    );

    printf("Consumer: Received item %d.\n", received_item);

    return NULL;
}

int main(void)
{
    pthread_t producer_thread;
    pthread_t consumer_thread;

    check_error(
        pthread_mutex_init(&mailbox_mutex, NULL),
        "Mutex initialization"
    );

    check_error(
        pthread_cond_init(&item_available, NULL),
        "Condition initialization"
    );

    check_error(
        pthread_create(
            &consumer_thread,
            NULL,
            consumer,
            NULL
        ),
        "Consumer creation"
    );

    check_error(
        pthread_create(
            &producer_thread,
            NULL,
            producer,
            NULL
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
        pthread_cond_destroy(&item_available),
        "Condition destruction"
    );

    check_error(
        pthread_mutex_destroy(&mailbox_mutex),
        "Mutex destruction"
    );

    printf("Main: Both threads completed.\n");

    return 0;
}