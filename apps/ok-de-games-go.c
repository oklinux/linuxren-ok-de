#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-go", "ok-de 围棋", 720, 700
    };
    return okde_app_main(&desc, argc, argv);
}
