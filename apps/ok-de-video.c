#include "app_host.h"

int main(int argc, char **argv)
{
    static const struct okde_app_desc desc = {
        "ok-de-video", "ok-de 视频播放器", 860, 600
    };
    return okde_app_main(&desc, argc, argv);
}
