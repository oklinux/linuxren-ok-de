#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-calculator", "ok-de 计算器", 380, 540
    };
    return okde_app_main(&desc, argc, argv);
}
