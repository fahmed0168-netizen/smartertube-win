SmarterTube for Windows 0.1.0
=============================

A small YouTube client: search and watch without ads, built to stay smooth on
old hardware. No Google account needed in this version.


START
-----
1. Unzip this folder anywhere, for example C:\Users\you\SmarterTube
   (keep the mpv and bin folders next to SmarterTubeWin.exe)
2. Run SmarterTubeWin.exe
3. A black window opens - keep it open while you watch, close it to quit.
   A Chrome or Edge window opens with the interface.

If no window opens, copy the address printed in the black window into Chrome.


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
hardware decoding on this card at all. If playback stutters, choose 480p, and
try the other renderer in %LOCALAPPDATA%\SmarterTubeWin\settings.json
("renderer": "auto" tries them in order).


IF SOMETHING BREAKS
-------------------
YouTube changes things often, so the extractor (yt-dlp) needs to keep up.
Press "Update yt-dlp" in the top right of the window. If that fails, download
the newest yt-dlp.exe from https://github.com/yt-dlp/yt-dlp/releases and put
it in the bin folder, replacing the old one.

The log is in %LOCALAPPDATA%\SmarterTubeWin\logs\smartertube.log
Send that file if you report a problem.


WHAT THIS IS NOT
----------------
Not a port of the Android app - SmarterTube is native Android and cannot run
on Windows. This is a separate Windows program that does the same job.
Not affiliated with YouTube or Google. Third-party YouTube clients break
YouTube's Terms of Service; that is the same trade SmartTube and FreeTube make.

MIT licensed. Idea and name credited to SmarterTube (CodeSculptor) and
SmartTube (yuliskov), both MIT.
