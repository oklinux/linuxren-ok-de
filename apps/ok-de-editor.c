#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-editor", "ok-de 文本编辑器", 860, 600
    };
    return okde_app_main(&desc, argc, argv);
}
