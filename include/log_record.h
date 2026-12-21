#ifndef LOGFORGE_LOG_RECORD_H
#define LOGFORGE_LOG_RECORD_H

typedef enum {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_WARNING,
    LOG_ERROR,
    LOG_LEVEL_COUNT
} log_level_t;

typedef struct {
    const char *timestamp;
    log_level_t level;
    const char *service;
    const char *message;
} log_record_t;

const char *log_level_name(log_level_t level);

#endif