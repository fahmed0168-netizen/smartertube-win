# Third party notices

SmarterTube for Windows is a thin Windows front end. The actual work of talking to YouTube and of playing video is
done by two separate programs, distributed unmodified in the "full" download:

## mpv

- Version: a git build from 2026-12-15, x86_64 (zhongfly/mpv-winbuild)
- Home: https://mpv.io  Source: https://github.com/mpv-player/mpv
- Licence: GPLv2 or later (the distributed build is GPLv2+), with LGPLv2.1+ parts.
- mpv is invoked as a separate process. This program does not link against it and does not modify it.
- Source for the exact build: https://github.com/zhongfly/mpv-winbuild

## yt-dlp

- Version: latest release at packaging time
- Home: https://github.com/yt-dlp/yt-dlp
- Licence: The Unlicense (public domain).
- yt-dlp is invoked as a separate process and can be updated from inside the app.

## Inspiration

- SmarterTube, https://github.com/CodeSculptor/SmarterTube (MIT)
- SmartTube, https://github.com/yuliskov/SmartTube (MIT)

Neither project's code is used here. They are credited because this program copies their idea and their behaviour:
watching YouTube without ads, on your own terms.

## YouTube

This program is not affiliated with, endorsed by, or supported by YouTube or Google. YouTube's Terms of Service do
not permit third-party clients; use of this program is at your own risk and may affect your account.
