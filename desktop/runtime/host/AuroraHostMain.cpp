// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraHostEntry.h"

#include <cstdio>
#include <cstring>

int main(int argc, char** argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--aurora-runtime-info") == 0) {
        std::puts("aurora-host/1");
        return 0;
    }

#ifdef _WIN32
    if (argc == 3 && std::strcmp(argv[1], "--aurora-wgc-worker") == 0) {
        return auroraRunServiceWgcWorker(argv[2]);
    }
#endif

    bool serviceWorker = false;
#ifdef _WIN32
    serviceWorker = argc == 2 && std::strcmp(argv[1], "--aurora-protected-worker") == 0;
#endif
    AuroraHostBootstrap bootstrap;
    if (!bootstrap.initialize(serviceWorker)) {
        return 1;
    }
    return runAuroraHost(bootstrap, serviceWorker ? 1 : argc, argv);
}
