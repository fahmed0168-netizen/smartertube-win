package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

// VideoItem is one row in the grid.
type VideoItem struct {
	ID       string `json:"id"`
	Title    string `json:"title"`
	Channel  string `json:"channel"`
	Duration int    `json:"duration"` // seconds, 0 when unknown (live)
	Views    int64  `json:"views"`
	Thumb    string `json:"thumb"`
	Live     bool   `json:"live"`
}

// --- dependency discovery -------------------------------------------------

func findTool(names ...string) string {
	var roots []string
	roots = append(roots, appRoot)
	if dataDir != "" {
		roots = append(roots, dataDir)
	}
	for _, root := range roots {
		for _, name := range names {
			for _, rel := range []string{
				name,
				filepath.Join("bin", name),
				filepath.Join("mpv", name),
			} {
				p := filepath.Join(root, rel)
				if st, err := os.Stat(p); err == nil && !st.IsDir() {
					return p
				}
			}
		}
	}
	for _, name := range names {
		if p, err := exec.LookPath(name); err == nil {
			return p
		}
	}
	return ""
}

func ytdlpPath() string { return findTool("yt-dlp.exe", "yt-dlp") }
func mpvPath() string   { return findTool("mpv.exe", "mpv") }

func missingDeps() []string {
	var miss []string
	if ytdlpPath() == "" {
		miss = append(miss, "bin\\yt-dlp.exe")
	}
	if mpvPath() == "" {
		miss = append(miss, "mpv\\mpv.exe")
	}
	return miss
}

// --- yt-dlp calls ---------------------------------------------------------

type ytResult struct {
	Entries []struct {
		ID        string `json:"id"`
		Title     string `json:"title"`
		Duration  any    `json:"duration"`
		Uploader  string `json:"uploader"`
		Channel   string `json:"channel"`
		ViewCount any    `json:"view_count"`
		IsLive    bool   `json:"is_live"`
		URL       string `json:"url"`
	} `json:"entries"`
	ID    string `json:"id"`
	Title string `json:"title"`
}

func runTool(timeout time.Duration, exe string, args ...string) (string, string, error) {
	cmd := exec.Command(exe, args...)
	cmd.SysProcAttr = hideWindowAttr()
	var out, errb strings.Builder
	cmd.Stdout = &out
	cmd.Stderr = &errb
	done := make(chan error, 1)
	if err := cmd.Start(); err != nil {
		return "", "", err
	}
	go func() { done <- cmd.Wait() }()
	select {
	case err := <-done:
		return out.String(), errb.String(), err
	case <-time.After(timeout):
		if cmd.Process != nil {
			cmd.Process.Kill()
		}
		return out.String(), errb.String(), fmt.Errorf("timed out after %s", timeout)
	}
}

func numToInt(v any) int64 {
	switch t := v.(type) {
	case float64:
		return int64(t)
	case string:
		n, _ := strconv.ParseInt(t, 10, 64)
		return n
	}
	return 0
}

func parseList(raw string) ([]VideoItem, error) {
	var r ytResult
	if err := json.Unmarshal([]byte(raw), &r); err != nil {
		return nil, err
	}
	items := make([]VideoItem, 0, len(r.Entries))
	for _, e := range r.Entries {
		if e.ID == "" {
			continue
		}
		ch := e.Uploader
		if ch == "" {
			ch = e.Channel
		}
		items = append(items, VideoItem{
			ID:       e.ID,
			Title:    e.Title,
			Channel:  ch,
			Duration: int(numToInt(e.Duration)),
			Views:    numToInt(e.ViewCount),
			Thumb:    "https://i.ytimg.com/vi/" + e.ID + "/mqdefault.jpg",
			Live:     e.IsLive,
		})
	}
	if len(items) == 0 {
		return nil, errors.New("no results")
	}
	return items, nil
}

func searchVideos(query string, limit int) ([]VideoItem, error) {
	exe := ytdlpPath()
	if exe == "" {
		return nil, errors.New("yt-dlp is missing")
	}
	if limit <= 0 || limit > 30 {
		limit = 15
	}
	logf("search: %q limit=%d", query, limit)
	out, errOut, err := runTool(60*time.Second, exe,
		"--flat-playlist", "-J", "--no-warnings", "--ignore-config",
		fmt.Sprintf("ytsearch%d:%s", limit, query))
	if err != nil && out == "" {
		logf("search failed: %v %s", err, firstLines(errOut, 3))
		return nil, fmt.Errorf("search failed: %v", err)
	}
	return parseList(out)
}

// formatFor keeps the stream to H.264 (avc1) so old GPUs can decode it in
// hardware, and caps the height so a slow CPU is not asked to do too much.
func formatFor(quality string) string {
	h := "720"
	switch quality {
	case "1080", "720", "480", "360":
		h = quality
	}
	return fmt.Sprintf(
		"bv*[vcodec^=avc1][height<=%s]+ba[ext=m4a]/bv*[vcodec^=avc1][height<=%s]+ba/b[height<=%s]",
		h, h, h)
}

// resolveStreams returns direct media URLs: [video] or [video, audio].
func resolveStreams(videoID, quality string) ([]string, error) {
	exe := ytdlpPath()
	if exe == "" {
		return nil, errors.New("yt-dlp is missing")
	}
	url := "https://www.youtube.com/watch?v=" + videoID
	format := formatFor(quality)
	logf("resolve %s format=%s", videoID, format)
	out, errOut, err := runTool(120*time.Second, exe,
		"-g", "--no-warnings", "--ignore-config", "--no-playlist",
		"-f", format, url)
	var urls []string
	for _, line := range strings.Split(out, "\n") {
		line = strings.TrimSpace(line)
		if strings.HasPrefix(line, "http") {
			urls = append(urls, line)
		}
	}
	if len(urls) == 0 {
		msg := firstLines(errOut, 4)
		if msg == "" {
			msg = err.Error()
		}
		logf("resolve failed: %s", msg)
		return nil, fmt.Errorf("could not get a playable stream: %s", msg)
	}
	logf("resolved %d url(s)", len(urls))
	return urls, nil
}

func updateYtdlp() (string, error) {
	exe := ytdlpPath()
	if exe == "" {
		return "", errors.New("yt-dlp is missing")
	}
	out, errOut, err := runTool(180*time.Second, exe, "-U")
	msg := strings.TrimSpace(out + "\n" + errOut)
	if err != nil && msg == "" {
		msg = err.Error()
	}
	logf("yt-dlp update: %s", firstLines(msg, 4))
	return msg, err
}

func firstLines(s string, n int) string {
	lines := strings.Split(strings.TrimSpace(s), "\n")
	var keep []string
	for _, l := range lines {
		l = strings.TrimSpace(l)
		if l == "" || strings.HasPrefix(l, "Permission error") || strings.HasPrefix(l, "Deprecated Feature") {
			continue
		}
		keep = append(keep, l)
		if len(keep) >= n {
			break
		}
	}
	return strings.Join(keep, " | ")
}
