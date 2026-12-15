package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// InnerTube is YouTube's own JSON API. The TV client ("TVHTML5") is the one a
// device-code token belongs to, and it is what SmartTube talks to. Everything
// here is plain JSON over HTTPS, no browser and no cookies.

const (
	tvClientName    = "TVHTML5"
	tvClientVersion = "7.20250101.10.00"
	tvUserAgent     = "Mozilla/5.0 (Linux; Android 9; AFTKA Build/PS7229) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/88.0.4324.181 Safari/537.36"
	ytBase          = "https://www.youtube.com"
)

var (
	httpClient = &http.Client{Timeout: 30 * time.Second}

	visitorMu   sync.Mutex
	visitorData string
)

// --- low level ------------------------------------------------------------

func httpJSON(method, url string, body any, headers map[string]string, out any) error {
	var rdr io.Reader
	if body != nil {
		b, err := json.Marshal(body)
		if err != nil {
			return err
		}
		rdr = bytes.NewReader(b)
	}
	req, err := http.NewRequest(method, url, rdr)
	if err != nil {
		return err
	}
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("User-Agent", tvUserAgent)
	req.Header.Set("Accept-Language", "en-US,en;q=0.9")
	for k, v := range headers {
		if v != "" {
			req.Header.Set(k, v)
		}
	}
	resp, err := httpClient.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	raw, err := io.ReadAll(io.LimitReader(resp.Body, 16<<20))
	if err != nil {
		return err
	}
	if resp.StatusCode >= 400 {
		snippet := strings.TrimSpace(string(raw))
		if len(snippet) > 300 {
			snippet = snippet[:300]
		}
		return fmt.Errorf("HTTP %d from %s: %s", resp.StatusCode, shortURL(url), snippet)
	}
	if out != nil {
		if err := json.Unmarshal(raw, out); err != nil {
			return fmt.Errorf("bad JSON from %s: %v", shortURL(url), err)
		}
	}
	return nil
}

func shortURL(u string) string {
	if i := strings.Index(u, "?"); i > 0 {
		return u[:i]
	}
	return u
}

// visitorID fetches (once) the anonymous visitor id that InnerTube expects.
func visitorID() string {
	visitorMu.Lock()
	defer visitorMu.Unlock()
	if visitorData != "" {
		return visitorData
	}
	req, err := http.NewRequest("GET", ytBase+"/tv", nil)
	if err != nil {
		return ""
	}
	req.Header.Set("User-Agent", tvUserAgent)
	resp, err := httpClient.Do(req)
	if err != nil {
		logf("visitor id: %v", err)
		return ""
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 4<<20))
	if m := regexp.MustCompile(`"visitorData":"(.*?)"`).FindSubmatch(raw); m != nil {
		visitorData = string(m[1])
	}
	return visitorData
}

func innertubeContext() map[string]any {
	client := map[string]any{
		"clientName":    tvClientName,
		"clientVersion": tvClientVersion,
		"hl":            "en",
		"gl":            "US",
	}
	if v := visitorID(); v != "" {
		client["visitorData"] = v
	}
	return map[string]any{"client": client}
}

// browse calls the InnerTube browse endpoint for a feed such as
// FEwhat_to_watch (home), FEsubscriptions or FEhistory.
func browse(browseID, accessToken string) ([]VideoItem, error) {
	body := map[string]any{
		"context":  innertubeContext(),
		"browseId": browseID,
	}
	headers := map[string]string{
		"X-Goog-Visitor-Id":        visitorData,
		"X-YouTube-Client-Name":    "7", // TVHTML5
		"X-YouTube-Client-Version": tvClientVersion,
		"Origin":                   ytBase,
		"Referer":                  ytBase + "/tv",
	}
	if accessToken != "" {
		headers["Authorization"] = "Bearer " + accessToken
	}
	var raw json.RawMessage
	if err := httpJSON("POST", ytBase+"/youtubei/v1/browse?prettyPrint=false", body, headers, &raw); err != nil {
		return nil, err
	}
	saveDebug(browseID, raw)
	items := parseFeed(raw)
	if len(items) == 0 {
		return nil, fmt.Errorf("the %s feed came back empty", feedName(browseID))
	}
	return items, nil
}

func feedName(id string) string {
	switch id {
	case "FEwhat_to_watch":
		return "home"
	case "FEsubscriptions":
		return "subscriptions"
	case "FEhistory":
		return "history"
	}
	return id
}

// saveDebug keeps the last response per feed on disk so a failure on someone
// else's machine can be diagnosed from the log without asking them anything.
func saveDebug(name string, raw []byte) {
	dir := filepath.Join(dataDir, "logs")
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return
	}
	_ = os.WriteFile(filepath.Join(dir, "feed-"+name+".json"), raw, 0o644)
}

// --- feed parsing ---------------------------------------------------------

var (
	videoIDRe  = regexp.MustCompile(`^[A-Za-z0-9_-]{11}$`)
	durationRe = regexp.MustCompile(`^\d{1,2}(:\d{2}){1,2}$`)
	thumbRe    = regexp.MustCompile(`https://i\.ytimg\.com/vi/[A-Za-z0-9_-]{11}/[a-zA-Z0-9_]+\.jpg`)
)

// parseFeed pulls video items out of an InnerTube response. It does not depend
// on one renderer name: YouTube renames those often (videoRenderer,
// tileRenderer, lockupViewModel ...), so it looks for anything carrying a video
// id plus a title, in document order, once per video.
func parseFeed(raw []byte) []VideoItem {
	var root any
	if err := json.Unmarshal(raw, &root); err != nil {
		logf("feed parse: %v", err)
		return nil
	}
	var out []VideoItem
	seen := map[string]bool{}
	var walk func(v any)
	walk = func(v any) {
		switch t := v.(type) {
		case []any:
			for _, e := range t {
				walk(e)
			}
		case map[string]any:
			if id := pickVideoID(t); id != "" && !seen[id] {
				item := buildItem(id, t)
				if item.Title != "" {
					seen[id] = true
					out = append(out, item)
					return // matched: do not descend, avoids duplicates
				}
			}
			keys := make([]string, 0, len(t))
			for k := range t {
				keys = append(keys, k)
			}
			sort.Strings(keys) // deterministic, and "contentId" beats "videoId"
			for _, k := range keys {
				walk(t[k])
			}
		}
	}
	walk(root)
	return out
}

func pickVideoID(m map[string]any) string {
	for _, k := range []string{"contentId", "videoId", "videoID"} {
		if s, ok := m[k].(string); ok && videoIDRe.MatchString(s) {
			return s
		}
	}
	return ""
}

func buildItem(id string, m map[string]any) VideoItem {
	item := VideoItem{
		ID:    id,
		Thumb: "https://i.ytimg.com/vi/" + id + "/mqdefault.jpg",
	}
	if t := firstTitle(m); t != "" {
		item.Title = t
	}
	stringsFound := collectStrings(m, 60)
	for _, s := range stringsFound {
		s = strings.TrimSpace(s)
		switch {
		case item.Duration == 0 && durationRe.MatchString(s):
			item.Duration = parseDuration(s)
		case item.Views == 0 && strings.Contains(strings.ToLower(s), "view"):
			item.Views = parseViews(s)
		case item.Channel == "" && s != item.Title && isChannelish(s):
			item.Channel = s
		}
	}
	for _, s := range stringsFound {
		if u := thumbRe.FindString(s); u != "" {
			item.Thumb = u
			break
		}
	}
	return item
}

func isChannelish(s string) bool {
	if len(s) < 2 || len(s) > 60 {
		return false
	}
	low := strings.ToLower(s)
	if strings.Contains(low, "view") || strings.Contains(low, " ago") || strings.Contains(low, "subscriber") {
		return false
	}
	if durationRe.MatchString(s) {
		return false
	}
	return true
}

func firstTitle(m map[string]any) string {
	// Modern lockups: metadata.lockupMetadataViewModel.title.content
	// Classic renderers: title.runs[0].text or title.simpleText
	for _, key := range []string{"title", "headline"} {
		if v, ok := m[key]; ok {
			if s := titleValue(v); s != "" {
				return s
			}
		}
	}
	if meta, ok := m["metadata"].(map[string]any); ok {
		if lock, ok := meta["lockupMetadataViewModel"].(map[string]any); ok {
			if v, ok := lock["title"]; ok {
				if s := titleValue(v); s != "" {
					return s
				}
			}
		}
	}
	if hdr, ok := m["header"].(map[string]any); ok {
		if v, ok := hdr["title"]; ok {
			if s := titleValue(v); s != "" {
				return s
			}
		}
	}
	// Last resort: first plausible long string in the object.
	for _, s := range collectStrings(m, 20) {
		if len(s) > 12 && !strings.Contains(s, "http") {
			return s
		}
	}
	return ""
}

func titleValue(v any) string {
	switch t := v.(type) {
	case map[string]any:
		if s, ok := t["content"].(string); ok && s != "" {
			return s
		}
		if s, ok := t["simpleText"].(string); ok && s != "" {
			return s
		}
		if runs, ok := t["runs"].([]any); ok && len(runs) > 0 {
			if r0, ok := runs[0].(map[string]any); ok {
				if s, ok := r0["text"].(string); ok {
					return s
				}
			}
		}
	case string:
		return t
	}
	return ""
}

func collectStrings(v any, limit int) []string {
	var out []string
	var walk func(any)
	walk = func(x any) {
		if len(out) >= limit {
			return
		}
		switch t := x.(type) {
		case string:
			out = append(out, t)
		case []any:
			for _, e := range t {
				walk(e)
			}
		case map[string]any:
			keys := make([]string, 0, len(t))
			for k := range t {
				keys = append(keys, k)
			}
			sort.Strings(keys)
			for _, k := range keys {
				walk(t[k])
			}
		}
	}
	walk(v)
	return out
}

func parseDuration(s string) int {
	parts := strings.Split(s, ":")
	total := 0
	for _, p := range parts {
		n, err := strconv.Atoi(p)
		if err != nil {
			return 0
		}
		total = total*60 + n
	}
	return total
}

func parseViews(s string) int64 {
	fields := strings.Fields(s)
	for i, f := range fields {
		if strings.HasPrefix(strings.ToLower(f), "view") && i > 0 {
			return humanNumber(fields[i-1])
		}
	}
	return 0
}

func humanNumber(s string) int64 {
	s = strings.ToUpper(strings.TrimSpace(s))
	mult := int64(1)
	switch {
	case strings.HasSuffix(s, "K"):
		mult, s = 1e3, strings.TrimSuffix(s, "K")
	case strings.HasSuffix(s, "M"):
		mult, s = 1e6, strings.TrimSuffix(s, "M")
	case strings.HasSuffix(s, "B"):
		mult, s = 1e9, strings.TrimSuffix(s, "B")
	}
	s = strings.ReplaceAll(s, ",", ".")
	f, err := strconv.ParseFloat(s, 64)
	if err != nil {
		return 0
	}
	return int64(f * float64(mult))
}
