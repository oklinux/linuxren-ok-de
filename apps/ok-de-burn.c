#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-burn", "ok-de 光盘刻录", 880, 640
    };
    return okde_app_main(&desc, argc, argv);
}
