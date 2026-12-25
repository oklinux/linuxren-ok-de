#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-printer", "ok-de 打印机管理", 780, 680
    };
    return okde_app_main(&desc, argc, argv);
}
