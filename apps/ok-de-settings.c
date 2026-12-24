#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-settings", "ok-de 设置中心", 760, 560
    };
    return okde_app_main(&desc, argc, argv);
}
