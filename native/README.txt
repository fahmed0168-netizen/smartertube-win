SmarterTube for Windows 0.4.0 (native build)
=============================================

A YouTube client for Windows, in the spirit of SmartTube: search, watch
without ads, your subscriptions and history, and a Shorts feed you scroll.
Built to stay smooth on old hardware.


START
-----
1. Unzip this folder anywhere, for example C:\Users\you\SmarterTube
   (keep the mpv and bin folders next to SmarterTube.exe)
2. Run SmarterTube.exe
3. Windows may warn that the app is unsigned: More info, then Run anyway.

There is no installer and nothing to install alongside it. One window, no
console window, no browser needed.

If it does nothing at all, look at
%LOCALAPPDATA%\SmarterTubeWin\logs\app.log


WATCHING
--------
Search, then click a result. The video plays inside the window.

  Space        pause / play
  Left/Right   seek 5 seconds
  M            mute
  Esc          stop and go back
  F5           update yt-dlp

Shorts tab: one short per screen. Scroll the wheel or press the arrow keys to
move to the next one; it autoplays, loops, and the next short is fetched while
you watch so switching is quick.


SIGN IN (OPTIONAL)
------------------
1. Press "Sign in".
2. A short code appears, like XGSS-MRSZ.
3. On any device open https://www.google.com/device, type the code, pick your
   Google account, allow access.
4. Within a few seconds the Home, Subs and History tabs start working.

You never type your Google password into this app. It uses Google's device code
flow for TVs, the same one SmartTube uses.

The saved sign-in is encrypted with Windows DPAPI in
%LOCALAPPDATA%\SmarterTubeWin\auth.bin, so only your Windows user on this PC
can read it. "Sign out" deletes it, and you can revoke it at
myaccount.google.com, Security, Third-party access.

What it grants: a normal YouTube authorisation for a TV app, which is more than
read-only (it could also like or subscribe; this app only reads). Google offers
no read-only YouTube scope to this kind of client.

The risk: third-party YouTube clients break YouTube's Terms of Service. Same
trade as SmartTube, NewPipe and FreeTube. Use it signed out if you would rather
not.


QUALITY AND THE PLAYER
----------------------
Quality menu: 1080p, 720p (default), 480p, 360p. The app asks YouTube for
H.264 (avc1) video only, because that is what a GeForce 210 can decode in
hardware; VP9 and AV1 would fall back to the CPU.

The player is mpv, embedded in this window. It tries these in order and stops
at the first that actually shows a picture:

  1. direct3d + dxva2-copy     (the combination proven on a GeForce 210)
  2. direct3d + dxva2
  3. gpu (opengl) + dxva2-copy
  4. direct3d, software decode

The footer shows which one is in use. If none of them produce a picture, the
window says so instead of showing a black rectangle.


IF SOMETHING BREAKS
-------------------
Press "Update yt-dlp" in the top right: YouTube changes often and the extractor
has to keep up. If that fails, download the newest yt-dlp.exe from
https://github.com/yt-dlp/yt-dlp/releases and replace bin\yt-dlp.exe.

Logs, in %LOCALAPPDATA%\SmarterTubeWin\logs\ :
  app.log                     what the app did, and every player command
  mpv.log                     the player's own log
  feed-FE*.json               the last response for Home, Subs, History

Send app.log and mpv.log if you report a problem.


WHAT THIS IS NOT
----------------
Not a port of the Android app: SmarterTube is native Android and cannot run on
Windows. This is a separate Windows program written in C++ that does the same
job. Not affiliated with YouTube or Google.

MIT licensed. Idea and name credited to SmarterTube (CodeSculptor) and
SmartTube (yuliskov), both MIT. Bundled: mpv (GPLv2+) and yt-dlp (Unlicense),
both unmodified and run as separate programs.
