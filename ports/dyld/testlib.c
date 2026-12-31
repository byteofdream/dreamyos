/* Exercise a Mach-O dependency, ordinary rebasing and an initializer. */
#include <string.h>

static const char *volatile message = "dreamyOS";
static int ready;

__attribute__((constructor)) static void setup(void)
{
    ready = strlen(message) == 8;
}

const char *dreamy_name(void)
{
    return ready ? message : 0;
}
