#include <stdio.h>
#include <errno.h>
#include <unistd.h>
int main(void)
{
    puts("Hello from musl on proshivkaOS");
    printf("pid=%ld errno=%d\n", (long)getpid(), errno);
    return 0;
}
