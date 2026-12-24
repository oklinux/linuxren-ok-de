#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-screenrecord", "ok-de 录屏", 760, 580
    };
    return okde_app_main(&desc, argc, argv);
}
