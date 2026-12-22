# Encrypted RTSP pipeline test

Use the C library built by `mobile/core` and the Python `cryptography` package.
In an x64 MSVC developer shell at repository root:

```powershell
cmake -S mobile/core -B desktop/obj/rtsp2/mobile -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build desktop/obj/rtsp2/mobile
cl /MDd /Idesktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c/src tests/rtsp-batch/client.c /Fo:desktop/obj/rtsp2/client.obj /Fe:desktop/obj/rtsp2/client.exe /link /LIBPATH:desktop/obj/rtsp2/mobile aurora_moonlight_common.lib aurora_enet.lib ws2_32.lib winmm.lib bcrypt.lib user32.lib advapi32.lib
python tests/rtsp-batch/run.py desktop/obj/rtsp2/client.exe
```

The loopback fixture withholds responses until each request batch is complete.
It also checks the original seven-connection path and rejects truncated,
out-of-order and unauthenticated responses. No real user session is required.
