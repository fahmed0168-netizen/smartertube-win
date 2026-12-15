//go:build windows

package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"syscall"
)

func resolveDataDir() string {
	if v := os.Getenv("LOCALAPPDATA"); v != "" {
		return filepath.Join(v, "SmarterTubeWin")
	}
	return filepath.Join(os.TempDir(), "SmarterTubeWin")
}

// hideWindowAttr keeps child console programs (yt-dlp) from flashing a black
// window. mpv still shows its own video window.
func hideWindowAttr() *syscall.SysProcAttr {
	return &syscall.SysProcAttr{HideWindow: true}
}

// openBrowser prefers a Chrome/Edge app window (no tabs, no address bar) and
// falls back to whatever handles http.
func openBrowser(url string) {
	var candidates []string
	for _, env := range []string{"ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"} {
		if base := os.Getenv(env); base != "" {
			candidates = append(candidates,
				filepath.Join(base, "Google", "Chrome", "Application", "chrome.exe"))
		}
	}
	for _, env := range []string{"ProgramFiles(x86)", "ProgramFiles", "LOCALAPPDATA"} {
		if base := os.Getenv(env); base != "" {
			candidates = append(candidates,
				filepath.Join(base, "Microsoft", "Edge", "Application", "msedge.exe"))
		}
	}
	for _, exe := range candidates {
		if _, err := os.Stat(exe); err != nil {
			continue
		}
		cmd := exec.Command(exe, "--app="+url, "--window-size=1280,880")
		cmd.SysProcAttr = hideWindowAttr()
		if err := cmd.Start(); err == nil {
			logf("opened %s with %s", url, exe)
			return
		}
	}
	logf("no Chrome/Edge found, using the default browser")
	cmd := exec.Command("rundll32", "url.dll,FileProtocolHandler", url)
	cmd.SysProcAttr = hideWindowAttr()
	if err := cmd.Start(); err != nil {
		logf("could not open a browser: %v", err)
	}
}
