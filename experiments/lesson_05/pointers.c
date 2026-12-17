#include <stdio.h>

int main(void)
{
    int number = 100;

    int *ptr = &number;

    printf("Variable value: %d\n", number);

    printf("Variable address: %p\n", (void *)&number);

    printf("Pointer value: %p\n", (void *)ptr);

    printf("Value through pointer: %d\n", *ptr);

    printf("\nModifying value through pointer...\n");

    *ptr = 500;

    printf("New variable value: %d\n", number);

    printf("New pointer value: %d\n", *ptr);

    return 0;
}