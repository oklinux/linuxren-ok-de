#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-wechat", "ok-de 网页版微信", 920, 650, NULL, NULL
    };
    return okde_app_main(&desc, argc, argv);
}
