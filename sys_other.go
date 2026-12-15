//go:build !windows

package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"syscall"
)

// This file exists so the program can be built and tested on Linux during
// development. The shipped build is Windows only.

func resolveDataDir() string {
	if base, err := os.UserConfigDir(); err == nil {
		return filepath.Join(base, "smartertube-win")
	}
	return filepath.Join(os.TempDir(), "smartertube-win")
}

func hideWindowAttr() *syscall.SysProcAttr { return nil }

func openBrowser(url string) {
	for _, exe := range []string{"google-chrome", "chromium", "chromium-browser"} {
		cmd := exec.Command(exe, "--app="+url, "--window-size=1280,880")
		if err := cmd.Start(); err == nil {
			logf("opened %s with %s", url, exe)
			return
		}
	}
	if err := exec.Command("xdg-open", url).Start(); err != nil {
		logf("could not open a browser: %v", err)
	}
}
