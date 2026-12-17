#ifndef LOGFORGE_LOG_PARSER_H
#define LOGFORGE_LOG_PARSER_H

#include "log_record.h"

/*
 * Converts severity text into a log_level_t value.
 *
 * Returns:
 *  0  Success
 * -1  Invalid severity or invalid arguments
 */
int parse_log_level(const char *text, log_level_t *level);


/*
 * Parses a log line in place.
 *
 * Expected format:
 * timestamp|severity|service|message
 *
 * The function replaces delimiters with '\0'.
 * The record's string pointers refer to the supplied line.
 *
 * The caller must keep the input buffer alive and unchanged
 * while the record is being used.
 *
 * Returns:
 *  0  Success
 * -1  Invalid input
 */
int parse_log_line(char *line, log_record_t *record);

#endif