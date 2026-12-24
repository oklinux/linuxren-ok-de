#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-paint", "ok-de 画图", 980, 680
    };
    return okde_app_main(&desc, argc, argv);
}
