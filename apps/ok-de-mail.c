#include "app_host.h"
#include "mail_net.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-mail", "ok-de 邮件", 940, 620,
        okde_mail_rpc, NULL
    };
    return okde_app_main(&desc, argc, argv);
}