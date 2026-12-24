#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-plane", "ok-de 打飞机", 560, 720
    };
    return okde_app_main(&desc, argc, argv);
}
