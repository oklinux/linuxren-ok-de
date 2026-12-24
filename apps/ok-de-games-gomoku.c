#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-gomoku", "ok-de 五子棋", 640, 680
    };
    return okde_app_main(&desc, argc, argv);
}
