#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>

int main(void)
{
    pid_t pid;
    pid_t parent_pid;

    pid = getpid();
    parent_pid = getppid();

    printf("Process Information\n");
    printf("-------------------\n");

    printf("Process ID: %d\n", (int)pid);
    printf("Parent Process ID: %d\n", (int)parent_pid);

    printf("Number of logical CPUs: %ld\n", sysconf(_SC_NPROCESSORS_ONLN));

    return 0;
}