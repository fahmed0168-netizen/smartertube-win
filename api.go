package main

import (
	"encoding/json"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
)

// Settings is stored as JSON in the data folder.
type Settings struct {
	Quality      string `json:"quality"`
	Volume       int    `json:"volume"`
	Renderer     string `json:"renderer"`
	LastRenderer string `json:"last_renderer"`
}

var settings = Settings{Quality: "720", Volume: 100, Renderer: "auto"}

func settingsPath() string { return filepath.Join(dataDir, "settings.json") }

func loadSettings() {
	b, err := os.ReadFile(settingsPath())
	if err != nil {
		return
	}
	var s Settings
	if err := json.Unmarshal(b, &s); err != nil {
		logf("settings file unreadable: %v", err)
		return
	}
	if s.Quality != "" {
		settings.Quality = s.Quality
	}
	if s.Volume > 0 {
		settings.Volume = s.Volume
	}
	if s.Renderer != "" {
		settings.Renderer = s.Renderer
	}
	settings.LastRenderer = s.LastRenderer
}

func saveSettings() {
	b, err := json.MarshalIndent(settings, "", "  ")
	if err != nil {
		return
	}
	if err := os.WriteFile(settingsPath(), b, 0o644); err != nil {
		logf("cannot save settings: %v", err)
	}
}

func routes() http.Handler {
	mux := http.NewServeMux()

	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "GET") {
			return
		}
		if r.URL.Path != "/" {
			http.NotFound(w, r)
			return
		}
		page, err := webFS.ReadFile("web/index.html")
		if err != nil {
			http.Error(w, "page missing", 500)
			return
		}
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-store")
		w.Write(page)
	})

	mux.HandleFunc("/api/state", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "GET") {
			return
		}
		writeJSON(w, map[string]any{
			"app":      appName,
			"version":  appVersion,
			"ready":    len(missingDeps()) == 0,
			"missing":  missingDeps(),
			"settings": settings,
			"playing":  playing(),
			"log":      logPath,
			"root":     appRoot,
			"mpv":      mpvPath(),
			"ytdlp":    ytdlpPath(),
		})
	})

	mux.HandleFunc("/api/search", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "GET") {
			return
		}
		q := strings.TrimSpace(r.URL.Query().Get("q"))
		if q == "" {
			writeJSON(w, map[string]any{"ok": false, "error": "type something to search"})
			return
		}
		items, err := searchVideos(q, 15)
		if err != nil {
			writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		writeJSON(w, map[string]any{"ok": true, "items": items, "query": q})
	})

	mux.HandleFunc("/api/play", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "POST") {
			return
		}
		var item VideoItem
		body, _ := io.ReadAll(io.LimitReader(r.Body, 1<<16))
		if err := json.Unmarshal(body, &item); err != nil || item.ID == "" {
			writeJSON(w, map[string]any{"ok": false, "error": "bad request"})
			return
		}
		renderer, err := playVideo(item)
		if err != nil {
			writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		writeJSON(w, map[string]any{"ok": true, "renderer": renderer})
	})

	mux.HandleFunc("/api/stop", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "POST") {
			return
		}
		stopPlayer()
		writeJSON(w, map[string]any{"ok": true})
	})

	mux.HandleFunc("/api/settings", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "POST") {
			return
		}
		var s Settings
		body, _ := io.ReadAll(io.LimitReader(r.Body, 1<<14))
		if err := json.Unmarshal(body, &s); err != nil {
			writeJSON(w, map[string]any{"ok": false, "error": "bad request"})
			return
		}
		switch s.Quality {
		case "1080", "720", "480", "360":
			settings.Quality = s.Quality
		}
		if s.Volume >= 0 && s.Volume <= 130 {
			settings.Volume = s.Volume
		}
		if s.Renderer != "" {
			settings.Renderer = s.Renderer
		}
		saveSettings()
		logf("settings: quality=%s volume=%d renderer=%s", settings.Quality, settings.Volume, settings.Renderer)
		writeJSON(w, map[string]any{"ok": true, "settings": settings})
	})

	mux.HandleFunc("/api/update-ytdlp", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "POST") {
			return
		}
		msg, err := updateYtdlp()
		ok := err == nil
		writeJSON(w, map[string]any{"ok": ok, "output": msg})
	})

	mux.HandleFunc("/api/log", func(w http.ResponseWriter, r *http.Request) {
		if !allow(w, r, "GET") {
			return
		}
		b, err := os.ReadFile(logPath)
		if err != nil {
			writeJSON(w, map[string]any{"ok": false, "error": "no log yet"})
			return
		}
		lines := strings.Split(string(b), "\n")
		if len(lines) > 120 {
			lines = lines[len(lines)-120:]
		}
		writeJSON(w, map[string]any{"ok": true, "lines": lines})
	})

	return mux
}

// allow enforces the HTTP method for a handler. Plain path patterns are used
// instead of method-qualified ones so the server behaves the same on every Go
// toolchain.
func allow(w http.ResponseWriter, r *http.Request, method string) bool {
	if r.Method == method {
		return true
	}
	w.Header().Set("Allow", method)
	http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
	return false
}

func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	json.NewEncoder(w).Encode(v)
}
