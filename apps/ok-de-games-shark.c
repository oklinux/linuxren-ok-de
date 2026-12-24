#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-shark", "ok-de 大鲨鱼", 800, 600
    };
    return okde_app_main(&desc, argc, argv);
}
