#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-calendar", "ok-de 日历", 840, 600
    };
    return okde_app_main(&desc, argc, argv);
}
