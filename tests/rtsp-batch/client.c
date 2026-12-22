// SPDX-License-Identifier: GPL-3.0-only
#include "Limelight.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static int finished;
static int failed;

static void stageDone(int stage) {
    if (stage == STAGE_RTSP_HANDSHAKE) {
        finished = 1;
        LiInterruptConnection();
    }
}

static void stageFailed(int stage, int code) {
    failed = stage;
    (void)code;
}

static void message(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    SERVER_INFORMATION server;
    STREAM_CONFIGURATION config;
    CONNECTION_LISTENER_CALLBACKS callbacks;
    LiInitializeServerInformation(&server);
    LiInitializeStreamConfiguration(&config);
    LiInitializeConnectionCallbacks(&callbacks);
    server.address = "127.0.0.1";
    server.serverInfoAppVersion = "7.1.431.-1";
    server.serverInfoGfeVersion = "3.23.0.74";
    server.serverCodecModeSupport = SCM_H264;
    server.rtspSessionUrl = argv[1];
    config.width = 1280;
    config.height = 720;
    config.fps = 60;
    config.bitrate = 10000;
    config.packetSize = 1024;
    config.streamingRemotely = STREAM_CFG_REMOTE;
    config.supportedVideoFormats = VIDEO_FORMAT_H264;
    config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    config.encryptionFlags = ENCFLG_ALL;
    config.requireEncryption = true;
    memset(config.remoteInputAesKey, 0x17, sizeof(config.remoteInputAesKey));
    callbacks.stageComplete = stageDone;
    callbacks.stageFailed = stageFailed;
    callbacks.logMessage = message;
    int rc = LiStartConnection(&server, &config, &callbacks, NULL, NULL, NULL, 0, NULL, 0);
    if (!rc) LiStopConnection();
    return finished ? 0 : (failed == STAGE_RTSP_HANDSHAKE ? 1 : 2);
}
