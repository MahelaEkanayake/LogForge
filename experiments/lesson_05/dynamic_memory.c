#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    size_t initial_size = 5;
    size_t expanded_size = 10;

    /* 1. Allocate memory using malloc */

    int *numbers = malloc(initial_size * sizeof *numbers);

    if (numbers == NULL)
    {
        fprintf(stderr, "malloc failed\n");
        return EXIT_FAILURE;
    }

    printf("Memory allocated using malloc.\n");

    /* Initialize allocated integers */

    for (size_t i = 0; i < initial_size; i++)
    {
        numbers[i] = (int)(i + 1) * 10;
    }

    printf("\nInitial array:\n");

    for (size_t i = 0; i < initial_size; i++)
    {
        printf("%d ", numbers[i]);
    }

    printf("\n");

    /* 2. Expand memory using realloc */

    int *temporary = realloc(
        numbers,
        expanded_size * sizeof *numbers
    );

    if (temporary == NULL)
    {
        fprintf(stderr, "realloc failed\n");
        free(numbers);
        return EXIT_FAILURE;
    }

    numbers = temporary;


    printf("\nMemory expanded using realloc.\n");

    /* Initialize newly added elements */

    for (size_t i = initial_size; i < expanded_size; i++)
    {
        numbers[i] = (int)(i + 1) * 10;
    }

    printf("\nExpanded array:\n");

    for (size_t i = 0; i < expanded_size; i++)
    {
        printf("%d ", numbers[i]);
    }

    printf("\n");

    /* 3. Allocate zero-initialized memory using calloc */

    int *zero_array = calloc(5, sizeof *zero_array);

    if (zero_array == NULL)
    {
        fprintf(stderr, "calloc failed\n");
        free(numbers);
        return EXIT_FAILURE;
    }

    printf("\nArray allocated using calloc:\n");

    for (size_t i = 0; i < 5; i++)
    {
        printf("%d ", zero_array[i]);
    }

    printf("\n");

    /* 4. Release allocated memory */

    free(numbers);
    numbers = NULL;

    free(zero_array);
    zero_array = NULL;

    printf("\nAll allocated memory released successfully.\n");

    return EXIT_SUCCESS;
}