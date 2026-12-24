#ifndef OKDE_APP_HOST_H
#define OKDE_APP_HOST_H

#include <stddef.h>
#include <stdint.h>

typedef char *(*okde_app_rpc_fn)(void *userdata, uint32_t surface_id,
                                 const char *method, const char *params_json);

struct okde_app_desc {
    const char *id;
    const char *title;
    int width;
    int height;
    okde_app_rpc_fn rpc;
    void *rpc_userdata;
};

int okde_app_main(const struct okde_app_desc *desc, int argc, char **argv);

#endif