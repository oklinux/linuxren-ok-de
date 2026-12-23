#ifndef OKDE_ENGINE_H
#define OKDE_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OKDE_ENGINE_ABI_VERSION 1u

/* Surface kinds passed by the common shell. */
enum {
    OKDE_SURFACE_UNKNOWN = 0,
    OKDE_SURFACE_PANEL,
    OKDE_SURFACE_DESKTOP,
    OKDE_SURFACE_LAUNCHER,
    OKDE_SURFACE_SETTINGS,
    OKDE_SURFACE_FILES,
    OKDE_SURFACE_TERMINAL
};

/* Flags passed to create_surface(). */
#define OKDE_SURFACE_FLAG_NO_FOCUS       (1u << 0)
#define OKDE_SURFACE_FLAG_ALWAYS_TOP     (1u << 1)
#define OKDE_SURFACE_FLAG_ALWAYS_BOTTOM  (1u << 2)
#define OKDE_SURFACE_FLAG_SKIP_TASKBAR   (1u << 3)
#define OKDE_SURFACE_FLAG_TRANSPARENT    (1u << 4)

/*
 * Host-side RPC callback used by an engine adapter.
 *
 * method/params_json follow the JSON-RPC envelope used on backend.sock.
 * Return a malloc() allocated UTF-8 JSON string:
 *   {"ok":true,"result":...}
 *   {"ok":false,"error":{"code":"...","message":"..."}}
 * The engine adapter must free() the returned string.
 */
typedef char *(*okde_engine_rpc_fn)(void *userdata,
                                    uint32_t surface_id,
                                    const char *method,
                                    const char *params_json);

struct okde_engine_ops {
    uint32_t abi_version;
    const char *name;
    const char *version;

    int  (*init)(const char *ui_dir, const char *config_file);
    void (*shutdown)(void);
    int  (*run)(void);
    void (*quit)(void);

    uint32_t (*create_surface)(const char *kind,
                               const char *url,
                               int x, int y, int width, int height,
                               uint32_t flags);
    void (*destroy_surface)(uint32_t id);
    void (*show_surface)(uint32_t id);
    void (*hide_surface)(uint32_t id);
    void (*set_geometry)(uint32_t id, int x, int y, int width, int height);
    void (*set_window_type)(uint32_t id, const char *type);
    void (*set_layer)(uint32_t id, int layer);
    void (*set_skip_taskbar)(uint32_t id, int skip);
    void (*eval_js)(uint32_t id, const char *script);
    int  (*bind_bridge)(uint32_t id, okde_engine_rpc_fn rpc, void *userdata);
    void (*open_devtools)(uint32_t id);
};

#define OKDE_ENGINE_EXPORT __attribute__((visibility("default")))

/* Every engine plugin exports this single entry point. */
typedef const struct okde_engine_ops *(*okde_engine_get_ops_fn)(void);

#ifdef __cplusplus
}
#endif

#endif