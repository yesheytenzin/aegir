/* Run one program and print its resource use.
 *
 * Usage: measure <output-file> <program> [args...]
 * Prints "<status> <cpu microseconds> <wall nanoseconds> <peak RSS in KiB>".
 *
 * Linux carries the peak RSS of the process that calls exec into the program,
 * so measuring from Python would report the size of Python for small programs.
 */
#include <fcntl.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    struct timespec begin, end;
    struct rusage use;
    int status;
    if (argc < 3) {
        fputs("usage: measure <output-file> <program> [args...]\n", stderr);
        return 2;
    }
    clock_gettime(CLOCK_MONOTONIC, &begin);
    pid_t child = fork();
    if (child == 0) {
        int out = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0 || dup2(out, STDOUT_FILENO) < 0)
            _exit(126);
        execv(argv[2], argv + 2);
        _exit(127);
    }
    if (child < 0 || wait4(child, &status, 0, &use) < 0) {
        perror("measure");
        return 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    long long cpu = (use.ru_utime.tv_sec + use.ru_stime.tv_sec) * 1000000LL +
                    use.ru_utime.tv_usec + use.ru_stime.tv_usec;
    long long wall = (end.tv_sec - begin.tv_sec) * 1000000000LL + end.tv_nsec - begin.tv_nsec;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    printf("%d %lld %lld %ld\n", code, cpu, wall, use.ru_maxrss);
    return 0;
}
