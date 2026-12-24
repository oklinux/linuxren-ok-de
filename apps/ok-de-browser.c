#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-browser", "ok-de 浏览器", 960, 640
    };
    return okde_app_main(&desc, argc, argv);
}
