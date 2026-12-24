#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-house", "ok-de 拆房子", 800, 600
    };
    return okde_app_main(&desc, argc, argv);
}
