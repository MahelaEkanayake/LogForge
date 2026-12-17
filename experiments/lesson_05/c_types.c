#include <stdio.h>

/* Log severity */

typedef enum
{
    LOG_DEBUG,
    LOG_INFO,
    LOG_WARNING,
    LOG_ERROR

} log_level_t;


/* Log record */

typedef struct
{
    int id;
    log_level_t level;
    const char *message;

} log_record_t;


/* Processing functions */

void process_debug(const log_record_t *record)
{
    printf("[DEBUG] %s\n", record->message);
}

void process_info(const log_record_t *record)
{
    printf("[INFO] %s\n", record->message);
}

void process_warning(const log_record_t *record)
{
    printf("[WARNING] %s\n", record->message);
}

void process_error(const log_record_t *record)
{
    printf("[ERROR] %s\n", record->message);
}


/* Function pointer type */

typedef void (*log_handler_t)(const log_record_t *);


/* Main */

int main(void)
{
    log_handler_t handlers[] =
    {
        process_debug,
        process_info,
        process_warning,
        process_error
    };

    log_record_t records[] =
    {
        {1, LOG_INFO, "Application started"},
        {2, LOG_WARNING, "High memory usage"},
        {3, LOG_ERROR, "Database connection failed"},
        {4, LOG_DEBUG, "Request received"}
    };

    size_t count = sizeof records / sizeof records[0];

    for (size_t i = 0; i < count; i++)
    {
        log_record_t *record = &records[i];

        handlers[record->level](record);
    }

    return 0;
}