# SmarterTube for Windows

A small YouTube client for Windows, in the spirit of [SmarterTube](https://github.com/CodeSculptor/SmarterTube) and
[SmartTube](https://github.com/yuliskov/SmartTube): browse and watch without ads, no Google account required, and
built to stay smooth on old hardware.

This is **not** a port of the Android app. SmarterTube is native Android (Java/Kotlin, ExoPlayer, MediaCodec), so its
interface and player cannot be reused on Windows. What carries over is the idea and the behaviour. The heavy lifting
here is done by two mature tools: [yt-dlp](https://github.com/yt-dlp/yt-dlp) for YouTube data and streams, and
[mpv](https://mpv.io) for playback. This program is the glue: a local page for browsing, a small JSON API, and
process control.

## Status

Early. v0.1 does search and playback. Sign-in, subscriptions and history are the next stage.

## What it does today

- Search YouTube and play results in mpv.
- Asks YouTube for **H.264 (avc1)** streams only, up to the quality you pick (720p by default). That matters on old
  graphics cards: a GeForce 210 can decode H.264 in hardware but not VP9 or AV1, and Chromium will not use hardware
  decoding on a DirectX 10.1 card at all.
- Tries several renderer and decoder combinations until one works on your machine, and remembers the one that did.
- Keeps yt-dlp updatable from the app, because YouTube changes often and the extractor has to keep up.

## Requirements

- 64-bit Windows 10 or 11.
- The full download below, which includes mpv and yt-dlp. (The small download only contains the app; put
  `mpv\mpv.exe` and `bin\yt-dlp.exe` next to the exe yourself.)

## Run

1. Unzip anywhere, for example `C:\Users\you\SmarterTube`.
2. Run `SmarterTubeWin.exe`. A black console window opens; keep it open while you watch, close it to quit.
3. A Chrome or Edge app window opens on the interface. If it does not, the console prints the address to open.

The console window is deliberate: it shows what the app is doing and where the log is, which makes problems easy to
report.

## Keys while a video plays

The video opens in its own mpv window:

| Key | Action |
| --- | --- |
| `Space` | pause / play |
| `←` `→` | seek 5 seconds |
| `↑` `↓` | seek 60 seconds |
| `9` `0` | volume down / up |
| `f` | fullscreen |
| `q` | close the video |

## How it is put together

```
SmarterTubeWin.exe     Go program: local HTTP server, JSON API, process control
web/index.html         the interface, served from 127.0.0.1 only
mpv\mpv.exe            player (hardware decode via DXVA2 when available)
bin\yt-dlp.exe         YouTube extractor: search results and stream URLs
```

The server listens on `127.0.0.1` with a random port, so nothing is reachable from the network. No telemetry, no
analytics, no account, no cookies.

Settings, logs and (in later versions) tokens live in `%LOCALAPPDATA%\SmarterTubeWin`.

## Build from source

Needs Go 1.21 or newer:

```sh
go build -o SmarterTubeWin.exe .
```

The program is pure Go with no cgo and no third-party modules, so it cross-compiles:

```sh
GOOS=windows GOARCH=amd64 go build -ldflags "-s -w" -o SmarterTubeWin.exe .
```

## Roadmap

- **v0.2** opt-in sign-in with Google's TV device-code flow (a code typed at google.com/device; no password is ever
  asked for here), then the signed-in home feed, subscriptions and history. The refresh token is stored encrypted with
  Windows DPAPI.
- Later: in-page playback controls, playlists, channel pages, in-app updates.

## Credits and licence

MIT licensed. The idea, the behaviour and the name come from:

- [SmarterTube](https://github.com/CodeSculptor/SmarterTube) by CodeSculptor, a phone and tablet fork of
- [SmartTube](https://github.com/yuliskov/SmartTube) by yuliskov.

Both are MIT licensed. No code from either project is included here; this is a separate program written for Windows.

Bundled tools keep their own licences: mpv (GPLv2+ / LGPLv2.1+), yt-dlp (Unlicense). See `THIRD_PARTY_NOTICES.md`.

Not affiliated with YouTube or Google. Using a third-party YouTube client is against YouTube's Terms of Service;
that is the trade every ad-free client makes, including SmartTube and FreeTube.
