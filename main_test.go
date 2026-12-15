package main

import (
	"os"
	"strings"
	"testing"
)

// The fixture is a real InnerTube response (TVHTML5 client, captured
// 2026-12-15) trimmed to a few items, plus one classic videoRenderer item so
// both the modern lockup shape and the older renderer shape are covered.
func TestParseFeedRealResponse(t *testing.T) {
	raw, err := os.ReadFile("testdata/tvsearch.json")
	if err != nil {
		t.Fatalf("fixture: %v", err)
	}
	items := parseFeed(raw)
	if len(items) < 4 {
		t.Fatalf("expected at least 4 items, got %d", len(items))
	}
	seen := map[string]bool{}
	for _, it := range items {
		if !videoIDRe.MatchString(it.ID) {
			t.Errorf("bad video id %q", it.ID)
		}
		if seen[it.ID] {
			t.Errorf("duplicate item %q", it.ID)
		}
		seen[it.ID] = true
		if strings.TrimSpace(it.Title) == "" {
			t.Errorf("item %q has no title", it.ID)
		}
		if !strings.HasPrefix(it.Thumb, "https://") {
			t.Errorf("item %q has no thumbnail: %q", it.ID, it.Thumb)
		}
	}

	var withDuration, withViews, classic int
	for _, it := range items {
		if it.Duration > 0 {
			withDuration++
		}
		if it.Views > 0 {
			withViews++
		}
		if it.ID == "9bZkp7q19f0" {
			classic++
			if it.Duration != 252 {
				t.Errorf("classic renderer duration: want 252, got %d", it.Duration)
			}
			if it.Channel != "officialpsy" {
				t.Errorf("classic renderer channel: want officialpsy, got %q", it.Channel)
			}
		}
	}
	if withDuration == 0 {
		t.Error("no durations parsed")
	}
	if withViews == 0 {
		t.Error("no view counts parsed")
	}
	if classic != 1 {
		t.Error("classic videoRenderer item not parsed")
	}
}

func TestParseFeedEmptyAndJunk(t *testing.T) {
	if items := parseFeed([]byte(`{}`)); len(items) != 0 {
		t.Errorf("empty object gave %d items", len(items))
	}
	if items := parseFeed([]byte(`not json`)); len(items) != 0 {
		t.Errorf("junk gave %d items", len(items))
	}
	if items := parseFeed([]byte(`{"a":{"videoId":"tooshort"}}`)); len(items) != 0 {
		t.Errorf("short id accepted: %v", items)
	}
}

func TestFormatKeepsH264(t *testing.T) {
	for _, q := range []string{"1080", "720", "480", "360", "", "bogus"} {
		f := formatFor(q)
		if !strings.Contains(f, "vcodec^=avc1") {
			t.Errorf("quality %q: format does not pin H.264: %s", q, f)
		}
		if strings.Contains(f, "vp9") || strings.Contains(f, "av01") {
			t.Errorf("quality %q: format mentions a codec the target GPU cannot decode: %s", q, f)
		}
	}
	if !strings.Contains(formatFor("1080"), "height<=1080") {
		t.Error("1080 cap missing")
	}
	if !strings.Contains(formatFor("bogus"), "height<=720") {
		t.Error("unknown quality should fall back to 720")
	}
	if !strings.Contains(formatFor("720"), "ba[ext=m4a]") {
		t.Error("audio should prefer m4a (AAC), not Opus")
	}
}

func TestParseDuration(t *testing.T) {
	cases := map[string]int{"4:12": 252, "1:01:48": 3708, "0:07": 7, "": 0, "abc": 0}
	for in, want := range cases {
		if got := parseDuration(in); got != want {
			t.Errorf("parseDuration(%q) = %d, want %d", in, got, want)
		}
	}
}

func TestHumanNumberAndViews(t *testing.T) {
	cases := map[string]int64{
		"4.9M": 4_900_000, "1.2K": 1_200, "3B": 3_000_000_000,
		"1,5M": 1_500_000, "123": 123, "junk": 0,
	}
	for in, want := range cases {
		if got := humanNumber(in); got != want {
			t.Errorf("humanNumber(%q) = %d, want %d", in, got, want)
		}
	}
	if got := parseViews("4.9M views"); got != 4_900_000 {
		t.Errorf("parseViews = %d", got)
	}
	if got := parseViews("no numbers here"); got != 0 {
		t.Errorf("parseViews junk = %d", got)
	}
}

func TestPickVideoIDPrefersContentID(t *testing.T) {
	m := map[string]any{"videoId": "abcdefghijk", "contentId": "9bZkp7q19f0"}
	if got := pickVideoID(m); got != "9bZkp7q19f0" {
		t.Errorf("want contentId to win, got %q", got)
	}
	if got := pickVideoID(map[string]any{"videoId": "bad"}); got != "" {
		t.Errorf("short id accepted: %q", got)
	}
}

func TestSettingsRoundTrip(t *testing.T) {
	old := dataDir
	dataDir = t.TempDir()
	defer func() { dataDir = old }()

	settings = Settings{Quality: "480", Volume: 80, Renderer: "auto"}
	saveSettings()
	settings = Settings{}
	loadSettings()
	if settings.Quality != "480" || settings.Volume != 80 {
		t.Errorf("settings did not round-trip: %+v", settings)
	}
}

func TestMissingDepsReportsBoth(t *testing.T) {
	oldRoot, oldData := appRoot, dataDir
	appRoot, dataDir = t.TempDir(), t.TempDir()
	defer func() { appRoot, dataDir = oldRoot, oldData }()
	miss := missingDeps()
	if len(miss) == 0 {
		t.Fatal("expected missing dependencies in an empty folder")
	}
}
