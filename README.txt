SmarterTube for Windows 0.2.0
=============================

A small YouTube client: search and watch without ads, built to stay smooth on
old hardware. Works without an account; sign in if you want your own feeds.


START
-----
1. Unzip this folder anywhere, for example C:\Users\you\SmarterTube
   (keep the mpv and bin folders next to SmarterTubeWin.exe)
2. Run SmarterTubeWin.exe
3. A black window opens - keep it open while you watch, close it to quit.
   A Chrome or Edge window opens with the interface.

If no window opens, copy the address printed in the black window into Chrome.


SIGN IN (OPTIONAL)
------------------
1. Press "Sign in" in the top right.
2. A short code appears, like XGSS-MRSZ.
3. On any device open https://www.google.com/device, type the code, pick your
   Google account, allow access.
4. Within a few seconds the Home, Subscriptions and History tabs appear.

You never type your Google password into this app. It uses Google's device
code flow for TVs, the same one SmartTube uses.

The saved sign-in is encrypted with Windows DPAPI and lives in
%LOCALAPPDATA%\SmarterTubeWin\auth.bin - only your Windows user on this PC can
read it. "Sign out" deletes it. You can also revoke it at myaccount.google.com
-> Security -> Third-party access.

What it grants: a normal YouTube authorisation for a TV app, which is more
than read-only (it could also like or subscribe; this app only reads). Google
offers no read-only YouTube scope to this kind of client.

The risk: third-party YouTube clients break YouTube's Terms of Service. Same
trade as SmartTube, NewPipe and FreeTube. Use it signed out if you would
rather not.


WATCHING
--------
Click any result. The video opens in its own player window (mpv):

  Space      pause / play
  <- ->      seek 5 seconds
  up / down  seek 60 seconds
  9 / 0      volume
  f          fullscreen
  q          close the video


QUALITY
-------
The Quality menu in the top right: 1080p, 720p (default), 480p, 360p.

The app asks YouTube for H.264 video only. That is on purpose: your GeForce
210 can decode H.264 in hardware, but not VP9 or AV1, and Chrome cannot use
hardware decoding on this card at all. If playback stutters, choose 480p.


IF SOMETHING BREAKS
-------------------
YouTube changes things often, so the extractor (yt-dlp) needs to keep up.
Press "Update yt-dlp" in the top right. If that fails, download the newest
yt-dlp.exe from https://github.com/yt-dlp/yt-dlp/releases and put it in the
bin folder, replacing the old one.

Logs are in %LOCALAPPDATA%\SmarterTubeWin\logs\ :
  smartertube.log                  what the app did
  feed-FEwhat_to_watch.json        last home feed response
  feed-FEsubscriptions.json        last subscriptions response
  feed-FEhistory.json              last history response
  mpv-*.log                        player logs
If a feed fails, send the matching feed file with smartertube.log.


WHAT THIS IS NOT
----------------
Not a port of the Android app - SmarterTube is native Android and cannot run
on Windows. This is a separate Windows program that does the same job.
Not affiliated with YouTube or Google.

MIT licensed. Idea and name credited to SmarterTube (CodeSculptor) and
SmartTube (yuliskov), both MIT.
