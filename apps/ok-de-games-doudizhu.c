#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-games-doudizhu", "ok-de 斗地主", 760, 580
    };
    return okde_app_main(&desc, argc, argv);
}
