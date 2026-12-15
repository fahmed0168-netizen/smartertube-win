// SmarterTube for Windows - a small desktop YouTube client.
//
// The browse/search layer and the stream resolver are yt-dlp, the player is mpv.
// This program is the glue: a local web UI, a JSON API, and process control.
//
// MIT licensed. Credit for the idea and the Android original goes to
// SmarterTube (CodeSculptor) and SmartTube (yuliskov).
package main

import (
	"embed"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"time"
)

const (
	appName    = "SmarterTubeWin"
	appVersion = "0.2.0"
)

//go:embed web/index.html
var webFS embed.FS

var (
	appRoot  string // directory holding the exe, mpv\ and bin\
	dataDir  string // settings, logs, cache
	logPath  string
	logMu    sync.Mutex
	httpPort int
)

func main() {
	noBrowser := flag.Bool("no-browser", false, "do not open a browser window")
	port := flag.Int("port", 0, "listen on a fixed port (default: any free port)")
	flag.Parse()

	appRoot = exeDir()
	dataDir = resolveDataDir()
	if err := os.MkdirAll(filepath.Join(dataDir, "logs"), 0o755); err != nil {
		fmt.Fprintf(os.Stderr, "cannot create data folder %s: %v\n", dataDir, err)
		os.Exit(1)
	}
	logPath = filepath.Join(dataDir, "logs", "smartertube.log")
	openLog()
	logf("%s %s starting", appName, appVersion)
	logf("app root: %s", appRoot)
	logf("data dir: %s", dataDir)
	loadSettings()
	loadToken()

	ln, err := net.Listen("tcp", fmt.Sprintf("127.0.0.1:%d", *port))
	if err != nil {
		logf("listen failed: %v", err)
		fmt.Fprintf(os.Stderr, "cannot start local server: %v\n", err)
		os.Exit(1)
	}
	httpPort = ln.Addr().(*net.TCPAddr).Port
	url := fmt.Sprintf("http://127.0.0.1:%d/", httpPort)

	banner(url)
	logf("listening on %s", url)

	if !*noBrowser {
		go func() {
			time.Sleep(300 * time.Millisecond)
			openBrowser(url)
		}()
	}

	srv := &http.Server{
		Handler:      routes(),
		ReadTimeout:  30 * time.Second,
		WriteTimeout: 120 * time.Second,
	}
	if err := srv.Serve(ln); err != nil {
		logf("server stopped: %v", err)
	}
}

func banner(url string) {
	fmt.Println()
	fmt.Println("  " + appName + " " + appVersion)
	fmt.Println("  --------------------------------------------------")
	fmt.Println("  Open this address if the window does not appear:")
	fmt.Println("  " + url)
	fmt.Println()
	fmt.Println("  Keep this window open while you watch.")
	fmt.Println("  Close it to quit. Log file:")
	fmt.Println("  " + logPath)
	fmt.Println()
	if miss := missingDeps(); len(miss) > 0 {
		fmt.Println("  MISSING: " + joinComma(miss))
		fmt.Println("  Put mpv\\mpv.exe and bin\\yt-dlp.exe next to this exe,")
		fmt.Println("  or use the full download that already contains them.")
		fmt.Println()
	}
}

func joinComma(s []string) string {
	out := ""
	for i, v := range s {
		if i > 0 {
			out += ", "
		}
		out += v
	}
	return out
}

func openLog() {
	f, err := os.OpenFile(logPath, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o644)
	if err != nil {
		return
	}
	log.SetOutput(io.MultiWriter(f))
	log.SetFlags(log.Ldate | log.Ltime | log.Lmicroseconds)
}

func logf(format string, args ...any) {
	logMu.Lock()
	defer logMu.Unlock()
	log.Printf(format, args...)
}

func exeDir() string {
	exe, err := os.Executable()
	if err != nil {
		wd, _ := os.Getwd()
		return wd
	}
	if resolved, err := filepath.EvalSymlinks(exe); err == nil {
		exe = resolved
	}
	return filepath.Dir(exe)
}
