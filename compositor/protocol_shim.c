// See protocol_shim.h. Depends on libwayland-server only.
#include "protocol_shim.h"

#include "lumen-glass-v1-server.h"

#include <stdlib.h>

struct binding {
    struct wl_list link;
    struct wl_resource* resource;
    struct wl_resource* surface; // NULL once inert
    struct wl_listener gone;
    uint64_t generation;
};

static struct wl_list bindings = {&bindings, &bindings};
static const struct lumen_glass_shim_events* events;
static void* events_data;
static struct wl_global* global;  // published
static struct wl_global* retired; // withdrawn, a client bind may still be in flight
static uint64_t last_generation;  // survives plugin reloads

static uint32_t hi(uint64_t v) { return (uint32_t)(v >> 32); }
static uint32_t lo(uint64_t v) { return (uint32_t)v; }

static struct binding* find(uint64_t generation) {
    struct binding* b;
    wl_list_for_each(b, &bindings, link) if (b->surface && b->generation == generation) return b;
    return NULL;
}

// The object stays valid for its client and answers replace() with a refusal.
static void make_inert(struct binding* b) {
    if (!b->surface)
        return;
    b->surface = NULL;
    wl_list_remove(&b->gone.link);
    if (events)
        events->destroyed(events_data, b->generation);
}

static void surface_gone(struct wl_listener* listener, void* data) {
    (void)data;
    struct binding* b = wl_container_of(listener, b, gone);
    lumen_glass_surface_v1_send_revoked(b->resource, LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_SURFACE);
    make_inert(b);
}

static void destroy_request(struct wl_client* client, struct wl_resource* resource) {
    (void)client;
    wl_resource_destroy(resource);
}

static void set_profile(struct wl_client* client, struct wl_resource* resource, uint32_t card, uint32_t profile,
                        const char* palette) {
    (void)client;
    struct binding* b = wl_resource_get_user_data(resource);
    if (b->surface && events)
        events->set_profile(events_data, b->generation, card, profile, palette ? palette : "");
}

static void replace(struct wl_client* client, struct wl_resource* resource, uint32_t serial_hi, uint32_t serial_lo,
                    uint32_t phase, int32_t width, int32_t height, struct wl_array* cards) {
    (void)client;
    struct binding* b = wl_resource_get_user_data(resource);
    if (b->surface && events)
        events->replace(events_data, b->generation, (uint64_t)serial_hi << 32 | serial_lo, phase, width, height,
                        cards->data, cards->size);
    else if (phase != LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR)
        lumen_glass_surface_v1_send_rejected(resource, serial_hi, serial_lo, LUMEN_GLASS_SURFACE_V1_REASON_UNAVAILABLE);
}

static const struct lumen_glass_surface_v1_interface surface_impl = {
    .destroy = destroy_request, .set_profile = set_profile, .replace = replace};

static void binding_free(struct wl_resource* resource) {
    struct binding* b = wl_resource_get_user_data(resource);
    make_inert(b);
    wl_list_remove(&b->link);
    free(b);
}

static void get_surface(struct wl_client* client, struct wl_resource* manager, uint32_t id, struct wl_resource* surface) {
    struct binding* b = calloc(1, sizeof *b);
    struct wl_resource* resource =
        b ? wl_resource_create(client, &lumen_glass_surface_v1_interface, wl_resource_get_version(manager), id) : NULL;
    if (!resource) {
        free(b);
        wl_client_post_no_memory(client);
        return;
    }
    b->resource = resource;
    b->generation = ++last_generation;
    // A manager bound from a withdrawn global only hands out inert objects.
    const int live = events && global && wl_resource_get_user_data(manager) == global;
    if (live) { // the newest binding of a surface owns it
        struct binding *old, *next;
        wl_list_for_each_safe(old, next, &bindings, link) if (old->surface == surface) {
            lumen_glass_surface_v1_send_revoked(old->resource, LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_SURFACE);
            make_inert(old);
        }
        b->surface = surface;
        b->gone.notify = surface_gone;
        wl_resource_add_destroy_listener(surface, &b->gone);
    }
    wl_list_insert(&bindings, &b->link);
    wl_resource_set_implementation(resource, &surface_impl, b, binding_free);
    if (live)
        events->created(events_data, b->generation, surface, (uint32_t)wl_resource_get_version(resource));
}

static const struct lumen_glass_manager_v1_interface manager_impl = {.destroy = destroy_request, .get_surface = get_surface};

static void bind_manager(struct wl_client* client, void* data, uint32_t version, uint32_t id) {
    struct wl_resource* resource = wl_resource_create(client, &lumen_glass_manager_v1_interface, (int)version, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    // Only compared, never dereferenced.
    wl_resource_set_implementation(resource, &manager_impl, *(struct wl_global**)data, NULL);
}

static void api_start(const struct lumen_glass_shim_events* e, void* data) {
    events = e;
    events_data = data;
}

static int api_publish(struct wl_display* display) {
    if (global)
        return 0;
    // By now a client had a full round trip since the last withdrawal.
    if (retired)
        wl_global_destroy(retired);
    retired = NULL;
    global = wl_global_create(display, &lumen_glass_manager_v1_interface, 2, &global, bind_manager);
    return global ? 0 : -1;
}

static void api_withdraw(void) {
    if (!global)
        return;
    wl_global_remove(global);
    retired = global;
    global = NULL;
}

static void api_stop(void) {
    api_withdraw();
    events = NULL;
    struct binding* b;
    wl_list_for_each(b, &bindings, link) if (b->surface) {
        lumen_glass_surface_v1_send_revoked(b->resource, LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_CONFIG);
        make_inert(b);
    }
    events_data = NULL;
}

static void api_prepared(uint64_t generation, uint64_t serial) {
    struct binding* b = find(generation);
    if (b)
        lumen_glass_surface_v1_send_prepared(b->resource, hi(serial), lo(serial));
}
static void api_active(uint64_t generation, uint64_t serial) {
    struct binding* b = find(generation);
    if (b)
        lumen_glass_surface_v1_send_active(b->resource, hi(serial), lo(serial));
}
static void api_rejected(uint64_t generation, uint64_t serial, uint32_t reason) {
    struct binding* b = find(generation);
    if (b)
        lumen_glass_surface_v1_send_rejected(b->resource, hi(serial), lo(serial), reason);
}
static void api_revoked(uint64_t generation, uint32_t reason) {
    struct binding* b = find(generation);
    if (b)
        lumen_glass_surface_v1_send_revoked(b->resource, reason);
}
static void api_backdrop_tone(uint64_t generation, uint32_t tone, uint32_t luma_fixed) {
    struct binding* b = find(generation);
    // An event a client did not bind would end its connection.
    if (b && wl_resource_get_version(b->resource) >= LUMEN_GLASS_SURFACE_V1_BACKDROP_TONE_SINCE_VERSION)
        lumen_glass_surface_v1_send_backdrop_tone(b->resource, tone, luma_fixed);
}

__attribute__((visibility("default"))) const struct lumen_glass_shim_api lumen_glass_shim_api_2 = {
    .start = api_start,
    .stop = api_stop,
    .publish = api_publish,
    .withdraw = api_withdraw,
    .prepared = api_prepared,
    .active = api_active,
    .rejected = api_rejected,
    .revoked = api_revoked,
    .backdrop_tone = api_backdrop_tone,
};
