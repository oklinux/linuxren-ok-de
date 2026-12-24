#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-music", "ok-de 音乐播放器", 760, 540
    };
    return okde_app_main(&desc, argc, argv);
}
