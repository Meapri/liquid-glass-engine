// What the module costs a process without GTK 4: the check itself, and everything GLib does to load and unload it.
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}
static int order(const void* a, const void* b) {
    const double x = *(const double*)a, y = *(const double*)b;
    return (x > y) - (x < y);
}
int main(int argc, char** argv) {
    if (argc < 2)
        return 2;
    enum { rounds = 2000 };
    static double hook[rounds], whole[rounds];
    for (int i = 0; i < rounds; ++i) {
        const double a = now();
        void* so = dlopen(argv[1], RTLD_LAZY | RTLD_LOCAL);
        if (!so)
            return puts(dlerror()), 1;
        void (*load)(void*);
        *(void**)&load = dlsym(so, "g_io_module_load");
        const double b = now();
        load(NULL);
        hook[i] = now() - b;
        dlclose(so);
        whole[i] = now() - a;
    }
    qsort(hook, rounds, sizeof *hook, order);
    qsort(whole, rounds, sizeof *whole, order);
    printf("median: module entry %.2f us, with dlopen and dlclose %.2f us\n", hook[rounds / 2], whole[rounds / 2]);
    if (dlopen("libgtk-4.so.1", RTLD_LAZY | RTLD_NOLOAD) || dlopen("lumen-gtk4-glass-core.so", RTLD_LAZY | RTLD_NOLOAD))
        return puts("something stayed loaded"), 1;
    return hook[rounds / 2] < 5 ? 0 : 1;
}
