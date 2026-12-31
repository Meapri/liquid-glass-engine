// liblumen-gtk4-glass.so: a GIO module that GLib loads from GIO_EXTRA_MODULES.
//
// It depends on libc alone. A process without GTK 4 pays one look at its libraries, then GLib unloads
// it again. Only a process that has GTK 4 already gets the bridge, which stays loaded.
// The bridge lies next to this file. Its name has no "lib" prefix, so GLib does not take it for a module.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))
#define BRIDGE "lumen-gtk4-glass-core.so"

static int is_gtk4(struct dl_phdr_info* library, size_t size, void* data) {
    (void)size;
    (void)data;
    return library->dlpi_name && strstr(library->dlpi_name, "/libgtk-4.so");
}
static int has_gtk4(void) {
    // Python and GJS load GTK privately, out of reach of RTLD_DEFAULT: walk over what is loaded.
    return dlsym(RTLD_DEFAULT, "gtk_window_get_toplevels") || dl_iterate_phdr(is_gtk4, NULL);
}

EXPORT void g_io_module_load(void* module);
EXPORT void g_io_module_unload(void* module);

// May run on any thread, before or after gtk_init().
EXPORT void g_io_module_load(void* module) {
    (void)module;
    if (!has_gtk4())
        return;
    const char* off = getenv("LUMEN_GTK4_GLASS");
    if (off && !strcmp(off, "0"))
        return;
    Dl_info self;
    if (!dladdr((void*)&g_io_module_load, &self) || !self.dli_fname)
        return;
    const char* slash = strrchr(self.dli_fname, '/');
    char path[4096];
    const int n = snprintf(path, sizeof path, "%.*s%s", slash ? (int)(slash - self.dli_fname + 1) : 0, self.dli_fname, BRIDGE);
    if (n <= 0 || (size_t)n >= sizeof path)
        return;
    void* bridge = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    void (*start)(void) = NULL;
    if (bridge)
        *(void**)&start = dlsym(bridge, "lumen_gtk4_glass_start");
    if (start)
        start();
    else if (getenv("LUMEN_GTK4_GLASS_DEBUG"))
        fprintf(stderr, "lumen-gtk4-glass: %s\n", dlerror());
}

EXPORT void g_io_module_unload(void* module) {
    (void)module;
}
