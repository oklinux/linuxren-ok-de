#ifndef OKDE_MAIL_NET_H
#define OKDE_MAIL_NET_H

#include <stdint.h>

char *okde_mail_rpc(void *userdata, uint32_t surface_id,
                    const char *method, const char *params_json);

#endif