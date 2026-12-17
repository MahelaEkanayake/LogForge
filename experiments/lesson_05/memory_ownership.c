#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    char *service;
    char *message;

} log_record_t;


/* Copy a string into dynamically allocated memory */

static char *copy_string(const char *source)
{
    size_t length = strlen(source) + 1;

    char *destination = malloc(length);

    if (destination == NULL)
    {
        return NULL;
    }

    memcpy(destination, source, length);

    return destination;
}


/* Create a log record */

static log_record_t *log_record_create(
    const char *service,
    const char *message
)
{
    log_record_t *record = malloc(sizeof *record);

    if (record == NULL)
    {
        return NULL;
    }

    record->service = copy_string(service);

    if (record->service == NULL)
    {
        free(record);
        return NULL;
    }

    record->message = copy_string(message);

    if (record->message == NULL)
    {
        free(record->service);
        free(record);
        return NULL;
    }

    return record;
}


/* Destroy a log record */

static void log_record_destroy(log_record_t *record)
{
    if (record == NULL)
    {
        return;
    }

    free(record->service);
    free(record->message);
    free(record);
}


int main(void)
{
    log_record_t *record = log_record_create(
        "payment-service",
        "Payment authorization failed"
    );

    if (record == NULL)
    {
        fprintf(stderr, "Failed to create log record\n");
        return EXIT_FAILURE;
    }

    printf("Service: %s\n", record->service);
    printf("Message: %s\n", record->message);

    log_record_destroy(record);

    record = NULL;

    printf("Log record destroyed successfully.\n");

    return EXIT_SUCCESS;
}