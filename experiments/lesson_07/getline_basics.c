#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <log_file>\n", argv[0]);
        return EXIT_FAILURE;
    }

    // Open the input file.
    FILE *file = fopen(argv[1], "r");

    if (file == NULL) {
        perror("fopen");
        return EXIT_FAILURE;
    }

    // getline() manages this buffer dynamically.
    char *line = NULL;
    size_t capacity = 0;

    ssize_t length;
    size_t line_number = 0;
    int read_failed = 0;

    // Read one complete line at a time.
    for (;;) {
        errno = 0;
        length = getline(&line, &capacity, file);

        if (length == -1) {
            // ENOMEM can occur without setting the stream error flag.
            if (errno == ENOMEM) {
                perror("getline allocation");
                read_failed = 1;
            } else if (ferror(file)) {
                perror("getline");
                read_failed = 1;
            } else if (!feof(file)) {
                fprintf(stderr, "getline failed for an unknown reason.\n");
                read_failed = 1;
            }

            break;
        }

        line_number++;

        printf("\nLine: %zu\n", line_number);
        printf("Characters read: %zd\n", length);
        printf("Buffer capacity: %zu bytes\n", capacity);

        printf("Content: %s", line);

        // Add a newline if the file's last line has none.
        if (length > 0 && line[length - 1] != '\n') {
            putchar('\n');
        }
    }

    // Release dynamically allocated memory.
    free(line);

    // Close the file.
    if (fclose(file) != 0) {
        perror("fclose");
        read_failed = 1;
    }

    if (read_failed) {
        return EXIT_FAILURE;
    }

    printf("\nFinished reading file.\n");

    return EXIT_SUCCESS;
}
