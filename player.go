package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

// renderCombo is one attempt at a video output + hardware decode pairing.
// The first one is the classic combination for DirectX 10-era cards such as
// the GeForce 210: D3D9 output with DXVA2 decoding. The others are fallbacks
// for machines where that fails.
type renderCombo struct {
	name string
	args []string
}

var renderCombos = []renderCombo{
	{"dxva2 + direct3d", []string{"--vo=direct3d", "--hwdec=dxva2"}},
	{"dxva2 + gpu (d3d11)", []string{"--vo=gpu", "--gpu-context=d3d11", "--hwdec=dxva2"}},
	{"software decode + direct3d", []string{"--vo=direct3d", "--hwdec=no"}},
	{"mpv defaults", nil},
}

type player struct {
	mu       sync.Mutex
	cmd      *exec.Cmd
	title    string
	videoID  string
	renderer string
	started  time.Time
	logPath  string
}

var ply player

// playVideo resolves the stream and starts mpv, trying renderer combinations
// until one keeps running. It returns the name of the combination that worked.
func playVideo(item VideoItem) (string, error) {
	stopPlayer()

	urls, err := resolveStreams(item.ID, settings.Quality)
	if err != nil {
		return "", err
	}
	mpv := mpvPath()
	if mpv == "" {
		return "", fmt.Errorf("mpv is missing")
	}

	combos := renderCombos
	if settings.Renderer != "" && settings.Renderer != "auto" {
		for _, c := range renderCombos {
			if c.name == settings.Renderer {
				combos = []renderCombo{c}
			}
		}
	}

	var lastErr error
	for _, c := range combos {
		mpvLog := filepath.Join(dataDir, "logs", "mpv-"+sanitize(c.name)+".log")
		args := baseMpvArgs(item, mpvLog)
		args = append(args, c.args...)
		if len(urls) > 1 {
			args = append(args, "--audio-file="+urls[1])
		}
		args = append(args, urls[0])

		cmd := exec.Command(mpv, args...)
		cmd.SysProcAttr = hideWindowAttr()
		logf("mpv try [%s]: %s", c.name, strings.Join(c.args, " "))
		if err := cmd.Start(); err != nil {
			lastErr = err
			logf("mpv start failed [%s]: %v", c.name, err)
			continue
		}

		done := make(chan error, 1)
		go func() { done <- cmd.Wait() }()

		select {
		case err := <-done:
			// Died straight away: this combination does not work here.
			lastErr = fmt.Errorf("%s stopped at once (%v): %s", c.name, err, mpvLogTail(mpvLog))
			logf("mpv combo failed [%s]: %v", c.name, err)
			continue
		case <-time.After(6 * time.Second):
			ply.mu.Lock()
			ply.cmd = cmd
			ply.title = item.Title
			ply.videoID = item.ID
			ply.renderer = c.name
			ply.started = time.Now()
			ply.logPath = mpvLog
			ply.mu.Unlock()
			logf("mpv running [%s] pid=%d", c.name, cmd.Process.Pid)
			settings.LastRenderer = c.name
			saveSettings()
			go func(name string) {
				err := <-done
				ply.mu.Lock()
				if ply.cmd == cmd {
					ply.cmd = nil
					ply.title = ""
					ply.videoID = ""
					ply.renderer = ""
				}
				ply.mu.Unlock()
				logf("mpv exited [%s]: %v", name, err)
			}(c.name)
			return c.name, nil
		}
	}
	if lastErr == nil {
		lastErr = fmt.Errorf("mpv did not start")
	}
	return "", lastErr
}

func baseMpvArgs(item VideoItem, mpvLog string) []string {
	vol := settings.Volume
	if vol <= 0 || vol > 130 {
		vol = 100
	}
	title := item.Title
	if len(title) > 90 {
		title = title[:90]
	}
	return []string{
		"--no-config",
		"--force-window=yes",
		"--keep-open=no",
		"--ytdl=no",
		"--cache=yes",
		"--cache-secs=60",
		"--demuxer-max-bytes=256MiB",
		"--osd-level=1",
		"--volume=" + strconv.Itoa(vol),
		"--title=SmarterTube - " + title,
		"--log-file=" + mpvLog,
	}
}

func stopPlayer() {
	ply.mu.Lock()
	cmd := ply.cmd
	ply.cmd = nil
	ply.title = ""
	ply.videoID = ""
	ply.renderer = ""
	ply.mu.Unlock()
	if cmd != nil && cmd.Process != nil {
		logf("stopping mpv pid=%d", cmd.Process.Pid)
		cmd.Process.Kill()
	}
}

type playingInfo struct {
	Active   bool   `json:"active"`
	Title    string `json:"title"`
	VideoID  string `json:"video_id"`
	Renderer string `json:"renderer"`
	Seconds  int    `json:"seconds"`
}

func playing() playingInfo {
	ply.mu.Lock()
	defer ply.mu.Unlock()
	if ply.cmd == nil {
		return playingInfo{}
	}
	return playingInfo{
		Active:   true,
		Title:    ply.title,
		VideoID:  ply.videoID,
		Renderer: ply.renderer,
		Seconds:  int(time.Since(ply.started).Seconds()),
	}
}

func mpvLogTail(path string) string {
	b, err := os.ReadFile(path)
	if err != nil {
		return "no mpv log"
	}
	text := string(b)
	lines := strings.Split(text, "\n")
	var keep []string
	for _, l := range lines {
		low := strings.ToLower(l)
		if strings.Contains(low, "error") || strings.Contains(low, "fail") || strings.Contains(low, "not supported") {
			keep = append(keep, strings.TrimSpace(l))
		}
	}
	if len(keep) == 0 {
		if len(lines) > 6 {
			lines = lines[len(lines)-6:]
		}
		keep = lines
	}
	if len(keep) > 4 {
		keep = keep[len(keep)-4:]
	}
	return strings.Join(keep, " | ")
}

func sanitize(s string) string {
	r := strings.NewReplacer(" ", "-", "+", "", "(", "", ")", "", "/", "-")
	return r.Replace(strings.ToLower(s))
}
