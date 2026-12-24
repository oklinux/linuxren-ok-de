#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-dj", "ok-de 打碟机", 960, 660
    };
    return okde_app_main(&desc, argc, argv);
}
