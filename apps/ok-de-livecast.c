#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-livecast", "ok-de 直播助手", 820, 700
    };
    return okde_app_main(&desc, argc, argv);
}