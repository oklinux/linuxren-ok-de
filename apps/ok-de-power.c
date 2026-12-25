#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-power", "ok-de 电源管理", 680, 640
    };
    return okde_app_main(&desc, argc, argv);
}
