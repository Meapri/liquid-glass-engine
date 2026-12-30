#pragma once

// C interface between lumen-glass.so and its resident protocol library.
//
// Client resources outlive the plugin: libwayland dispatches into their
// request handlers whenever the client speaks. Those handlers live in this
// small library, which is embedded in the plugin, loaded from a memfd and
// never unmapped. After stop() every object is inert and answers for itself.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct wl_display;
struct wl_resource;

// Change the symbol name with any change to these layouts.
#define LUMEN_GLASS_SHIM_SYMBOL "lumen_glass_shim_api_2"

struct lumen_glass_shim_events {
    // `version` is what the client bound: below 2 it cannot hear backdrop_tone().
    void (*created)(void* data, uint64_t generation, struct wl_resource* surface, uint32_t version);
    void (*destroyed)(void* data, uint64_t generation); // never called for an inert binding
    void (*set_profile)(void* data, uint64_t generation, uint32_t card, uint32_t profile, const char* palette);
    void (*replace)(void* data, uint64_t generation, uint64_t serial, uint32_t phase, int32_t width, int32_t height,
                    const void* cards, size_t bytes);
};

struct lumen_glass_shim_api {
    void (*start)(const struct lumen_glass_shim_events* events, void* data);
    void (*stop)(void);                       // revokes, withdraws and forgets the callbacks
    int (*publish)(struct wl_display*);       // 0 on success, idempotent
    void (*withdraw)(void);                   // existing bindings stay
    void (*prepared)(uint64_t generation, uint64_t serial);
    void (*active)(uint64_t generation, uint64_t serial);
    void (*rejected)(uint64_t generation, uint64_t serial, uint32_t reason);
    void (*revoked)(uint64_t generation, uint32_t reason);
    void (*backdrop_tone)(uint64_t generation, uint32_t tone, uint32_t luma_fixed); // silent for a v1 client
};

#ifdef __cplusplus
}
#endif
