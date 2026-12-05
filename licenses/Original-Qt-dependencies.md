# Original Qt desktop dependencies

The PMX parser, animation solver, skinning and Bullet integration are based on benikabocha/saba revision `29b8efa8b31c8e746f9a88020fb0ad9dcdcf3332` (MIT). The selected source is under `src/third_party/saba`. Local changes add a validated in-memory loading entry point, check serialized lengths and unsigned vertex references, and separate SDEF storage so GLM vector initialization works on both compilers. The desktop uses the original MikuMikuPerch generated-motion rules and the 52 credited gestures and clips under `res/idle`. [Saba source](https://github.com/benikabocha/saba/tree/29b8efa8b31c8e746f9a88020fb0ad9dcdcf3332)

GLM supplies matrix/quaternion math and Bullet supplies PMX rigid-body physics. DirectXMath's portable CPU routines implement the original generated-motion calculations. Win32 window geometry and X11/KWin queries are platform integrations. Qt Widgets owns the desktop UI on both systems.

LAN visits use OpenSSL 3 (Apache License 2.0) for cryptography. Optional FFmpeg provides H.264 encoding/decoding; its effective license depends on how the libraries were built. The Linux system FFmpeg and the documented Windows vcpkg build with libx264 use GPL-compatible libraries. The host is licensed under GPL-3.0-only. These optional libraries do not become part of the independent plugin SDK.
