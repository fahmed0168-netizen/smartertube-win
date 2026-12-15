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

Early but usable. Search and playback work. Sign-in, the home feed, subscriptions and history are in as an optional
step; the player controls inside the page come next.

## What it does today

- Search YouTube and play results in mpv.
- Optional sign-in with your own YouTube account, then your home feed, subscriptions and history.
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

## Sign in (optional)

The app works without an account. Signing in adds your home feed, subscriptions and history.

1. Press **Sign in** in the top right. A short code appears, for example `XGSS-MRSZ`.
2. Open <https://www.google.com/device> on any device, type the code, pick your Google account, allow access.
3. The app notices within a few seconds and the Home / Subscriptions / History tabs appear.

**No password is ever typed into this app.** It uses Google's device-code flow for TVs, the same route SmartTube
uses.

What the token can do: it is a normal YouTube account authorisation, so it grants everything YouTube grants to a TV
app: read subscriptions, history and playlists, and also like, subscribe and edit playlists. This app only reads.
The consent screen will say something like "Manage your YouTube account". Google does not offer a read-only YouTube
scope to this client, so there is no narrower option to request.

How it is stored: the refresh token is encrypted with Windows DPAPI in `%LOCALAPPDATA%\SmarterTubeWin\auth.bin`,
which means only your Windows user on this machine can decrypt it. It is not in the repository, not in the log, and
not sent anywhere except to Google. The short-lived access token is kept in memory only.

How to undo it: press **Sign out** in the app, which deletes the file. Or revoke it at
<https://myaccount.google.com> -> Security -> Third-party access, which kills the token immediately.

The risk: third-party YouTube clients break YouTube's Terms of Service, and Google can rate-limit or act on an
account that uses one. That is the same trade SmartTube, NewPipe and FreeTube users make. If you would rather not
take it, use the app signed out.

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

Search goes through yt-dlp because it tracks YouTube's changes for a living. The signed-in feeds go through
YouTube's own InnerTube API with the token, because yt-dlp has no way to use an outside token.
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

- **v0.1** search and playback.
- **v0.2** optional sign-in (TV device-code flow, token sealed with DPAPI), home feed, subscriptions, history.
- Later: in-page playback controls, playlists, channel pages, channel and playlist URLs, in-app updates.

## Credits and licence

MIT licensed. The idea, the behaviour and the name come from:

- [SmarterTube](https://github.com/CodeSculptor/SmarterTube) by CodeSculptor, a phone and tablet fork of
- [SmartTube](https://github.com/yuliskov/SmartTube) by yuliskov.

Both are MIT licensed. No code from either project is included here; this is a separate program written for Windows.

Bundled tools keep their own licences: mpv (GPLv2+ / LGPLv2.1+), yt-dlp (Unlicense). See `THIRD_PARTY_NOTICES.md`.

Not affiliated with YouTube or Google. Using a third-party YouTube client is against YouTube's Terms of Service;
that is the trade every ad-free client makes, including SmartTube and FreeTube.
