package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
)

// Sign-in uses Google's device-code flow for TVs, the same route SmartTube
// uses: the app shows a short code, the person types it at google.com/device on
// any device, and no password is ever entered here.
//
// The refresh token is stored encrypted with Windows DPAPI (see dpapi_*.go),
// readable only by the same Windows user on the same machine.

const (
	deviceScope      = "http://gdata.youtube.com"
	deviceGrantType  = "http://oauth.net/grant_type/device/1.0"
	deviceModelName  = "ytlr::"
	deviceCodeURL    = ytBase + "/o/oauth2/device/code"
	tokenURL         = ytBase + "/o/oauth2/token"
	tokenFileSuffix  = "auth.bin"
	deviceFlowExpiry = 35 * time.Minute
)

// Client credentials fall back to the values seen on 2026-12-15 if discovery
// fails. Google rotates them, so discovery is always tried first.
var fallbackClient = struct{ id, secret string }{
	id:     "861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68",
	secret: "SboVhoG9s0rNafixCSGGKXAT",
}

type deviceFlow struct {
	DeviceCode      string `json:"device_code"`
	UserCode        string `json:"user_code"`
	VerificationURL string `json:"verification_url"`
	ExpiresIn       int    `json:"expires_in"`
	Interval        int    `json:"interval"`
	ClientID        string `json:"-"`
	ClientSecret    string `json:"-"`
	started         time.Time
}

type tokenFile struct {
	RefreshToken string `json:"refresh_token"`
	ClientID     string `json:"client_id"`
	ClientSecret string `json:"client_secret"`
	AddedAt      string `json:"added_at"`
	Account      string `json:"account,omitempty"`
}

type authState struct {
	mu           sync.Mutex
	flow         *deviceFlow
	refreshToken string
	clientID     string
	clientSecret string
	accessToken  string
	accessExpiry time.Time
	account      string
}

var auth authState

func tokenPath() string { return filepath.Join(dataDir, tokenFileSuffix) }

// --- client credentials ---------------------------------------------------

var (
	clientIDRe     = regexp.MustCompile(`clientId:"([-_a-zA-Z0-9]+\.apps\.googleusercontent\.com)",[^,]{1,30}:"([A-Za-z0-9_-]+)"`)
	baseJSSrcRe    = regexp.MustCompile(`id="base-js" src="([^"]+)"`)
	baseJSAltRe    = regexp.MustCompile(`\.src = '([^']*m=base[^']*)'`)
	credsMu        sync.Mutex
	cachedClientID string
	cachedSecret   string
)

// discoverClient reads the OAuth client that YouTube's own TV page uses.
func discoverClient() (string, string, error) {
	credsMu.Lock()
	defer credsMu.Unlock()
	if cachedClientID != "" {
		return cachedClientID, cachedSecret, nil
	}

	page, err := httpGet(ytBase + "/tv")
	if err != nil {
		return "", "", err
	}
	jsPath := ""
	if m := baseJSSrcRe.FindStringSubmatch(page); m != nil {
		jsPath = m[1]
	} else if m := baseJSAltRe.FindStringSubmatch(page); m != nil {
		jsPath = m[1]
	}
	if jsPath == "" {
		return "", "", errors.New("no base-js on the TV page")
	}
	if strings.HasPrefix(jsPath, "/") {
		jsPath = ytBase + jsPath
	}
	js, err := httpGet(jsPath)
	if err != nil {
		return "", "", err
	}
	m := clientIDRe.FindStringSubmatch(js)
	if m == nil {
		return "", "", errors.New("no OAuth client in base-js")
	}
	cachedClientID, cachedSecret = m[1], m[2]
	logf("oauth client discovered: %s", cachedClientID)
	return cachedClientID, cachedSecret, nil
}

func clientCredentials() (string, string) {
	if id, secret, err := discoverClient(); err == nil && id != "" {
		return id, secret
	}
	logf("oauth client discovery failed, using the built-in fallback")
	return fallbackClient.id, fallbackClient.secret
}

// --- device flow ----------------------------------------------------------

// startSignIn asks Google for a user code. The person types it at
// google.com/device; nothing else is needed from them.
func startSignIn() (*deviceFlow, error) {
	id, secret := clientCredentials()
	body := map[string]string{
		"client_id":  id,
		"device_id":  deviceID(),
		"model_name": deviceModelName,
		"scope":      deviceScope,
	}
	var resp deviceFlow
	if err := httpJSON("POST", deviceCodeURL, body, nil, &resp); err != nil {
		return nil, err
	}
	if resp.UserCode == "" || resp.DeviceCode == "" {
		return nil, errors.New("Google did not return a code")
	}
	resp.ClientID, resp.ClientSecret = id, secret
	resp.started = time.Now()
	if resp.Interval <= 0 {
		resp.Interval = 5
	}
	if resp.ExpiresIn <= 0 {
		resp.ExpiresIn = 1800
	}
	if resp.VerificationURL == "" {
		resp.VerificationURL = "https://www.google.com/device"
	}
	auth.mu.Lock()
	auth.flow = &resp
	auth.mu.Unlock()
	logf("device flow started, user code issued, expires in %ds", resp.ExpiresIn)
	return &resp, nil
}

type pollResult struct {
	Status  string `json:"status"` // pending | done | error
	Error   string `json:"error,omitempty"`
	Account string `json:"account,omitempty"`
}

// pollSignIn is called by the page every few seconds while the code is on
// screen. It reports pending until the person approves, then stores the token.
func pollSignIn() pollResult {
	auth.mu.Lock()
	flow := auth.flow
	auth.mu.Unlock()
	if flow == nil {
		return pollResult{Status: "error", Error: "no sign-in in progress"}
	}
	if time.Since(flow.started) > deviceFlowExpiry {
		auth.mu.Lock()
		auth.flow = nil
		auth.mu.Unlock()
		return pollResult{Status: "error", Error: "the code expired, press Sign in again"}
	}

	body := map[string]string{
		"code":          flow.DeviceCode,
		"client_id":     flow.ClientID,
		"client_secret": flow.ClientSecret,
		"grant_type":    deviceGrantType,
	}
	var resp struct {
		AccessToken  string `json:"access_token"`
		RefreshToken string `json:"refresh_token"`
		ExpiresIn    int    `json:"expires_in"`
		Error        string `json:"error"`
		Description  string `json:"error_description"`
	}
	if err := httpJSON("POST", tokenURL, body, nil, &resp); err != nil {
		// Google answers 200 with an error body while pending; a transport or
		// HTTP error is different and worth surfacing.
		if strings.Contains(err.Error(), "authorization_pending") || strings.Contains(err.Error(), "slow_down") {
			return pollResult{Status: "pending"}
		}
		return pollResult{Status: "error", Error: err.Error()}
	}
	switch resp.Error {
	case "authorization_pending":
		return pollResult{Status: "pending"}
	case "slow_down":
		return pollResult{Status: "pending"}
	case "access_denied":
		auth.mu.Lock()
		auth.flow = nil
		auth.mu.Unlock()
		return pollResult{Status: "error", Error: "the code was declined"}
	case "expired_token":
		auth.mu.Lock()
		auth.flow = nil
		auth.mu.Unlock()
		return pollResult{Status: "error", Error: "the code expired, press Sign in again"}
	case "":
	default:
		return pollResult{Status: "error", Error: resp.Description}
	}
	if resp.AccessToken == "" || resp.RefreshToken == "" {
		return pollResult{Status: "error", Error: "Google did not return a token"}
	}

	account := accountName(resp.AccessToken)
	auth.mu.Lock()
	auth.refreshToken = resp.RefreshToken
	auth.clientID, auth.clientSecret = flow.ClientID, flow.ClientSecret
	auth.accessToken = resp.AccessToken
	auth.accessExpiry = time.Now().Add(time.Duration(maxInt(resp.ExpiresIn, 60)) * time.Second)
	auth.flow = nil
	auth.account = account
	auth.mu.Unlock()

	if err := saveToken(tokenFile{
		RefreshToken: resp.RefreshToken,
		ClientID:     flow.ClientID,
		ClientSecret: flow.ClientSecret,
		AddedAt:      time.Now().Format(time.RFC3339),
		Account:      account,
	}); err != nil {
		logf("token save failed: %v", err)
		return pollResult{Status: "error", Error: "signed in, but the token could not be saved: " + err.Error()}
	}
	logf("signed in; token stored encrypted")
	return pollResult{Status: "done", Account: account}
}

func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}

// accessToken returns a valid bearer token, refreshing it when needed.
func accessToken() (string, error) {
	auth.mu.Lock()
	defer auth.mu.Unlock()
	if auth.refreshToken == "" {
		return "", errors.New("not signed in")
	}
	if auth.accessToken != "" && time.Now().Before(auth.accessExpiry.Add(-2*time.Minute)) {
		return auth.accessToken, nil
	}
	body := map[string]string{
		"refresh_token": auth.refreshToken,
		"client_id":     auth.clientID,
		"client_secret": auth.clientSecret,
		"grant_type":    "refresh_token",
	}
	var resp struct {
		AccessToken string `json:"access_token"`
		ExpiresIn   int    `json:"expires_in"`
		Error       string `json:"error"`
		Description string `json:"error_description"`
	}
	if err := httpJSON("POST", tokenURL, body, nil, &resp); err != nil {
		return "", err
	}
	if resp.AccessToken == "" {
		if resp.Error == "invalid_grant" {
			return "", errors.New("the saved sign-in is no longer valid, sign in again")
		}
		return "", fmt.Errorf("could not refresh the sign-in: %s", resp.Description)
	}
	auth.accessToken = resp.AccessToken
	auth.accessExpiry = time.Now().Add(time.Duration(maxInt(resp.ExpiresIn, 60)) * time.Second)
	return auth.accessToken, nil
}

func signedIn() bool {
	auth.mu.Lock()
	defer auth.mu.Unlock()
	return auth.refreshToken != ""
}

func accountLabel() string {
	auth.mu.Lock()
	defer auth.mu.Unlock()
	return auth.account
}

func signOut() {
	auth.mu.Lock()
	auth.refreshToken, auth.accessToken = "", ""
	auth.accessExpiry = time.Time{}
	auth.flow = nil
	auth.account = ""
	auth.mu.Unlock()
	if err := os.Remove(tokenPath()); err != nil && !os.IsNotExist(err) {
		logf("could not delete token file: %v", err)
	} else {
		logf("signed out; token file deleted")
	}
}

// --- token storage --------------------------------------------------------

func saveToken(t tokenFile) error {
	plain, err := json.Marshal(t)
	if err != nil {
		return err
	}
	sealed, err := sealSecret(plain)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(dataDir, 0o700); err != nil {
		return err
	}
	return os.WriteFile(tokenPath(), sealed, 0o600)
}

// loadToken reads the stored sign-in at startup, if there is one.
func loadToken() {
	raw, err := os.ReadFile(tokenPath())
	if err != nil {
		return
	}
	plain, err := openSecret(raw)
	if err != nil {
		logf("stored sign-in could not be read (%v); ignoring it", err)
		return
	}
	var t tokenFile
	if err := json.Unmarshal(plain, &t); err != nil || t.RefreshToken == "" {
		logf("stored sign-in is malformed; ignoring it")
		return
	}
	auth.mu.Lock()
	auth.refreshToken = t.RefreshToken
	auth.clientID, auth.clientSecret = t.ClientID, t.ClientSecret
	auth.account = t.Account
	auth.mu.Unlock()
	logf("stored sign-in loaded")
}

// accountName asks YouTube who this token belongs to. Best effort: a failure
// only means the name is not shown.
func accountName(token string) string {
	var raw json.RawMessage
	err := httpJSON("POST", ytBase+"/youtubei/v1/account/accounts_list?prettyPrint=false",
		map[string]any{"context": innertubeContext()},
		map[string]string{"Authorization": "Bearer " + token, "X-Goog-Visitor-Id": visitorData},
		&raw)
	if err != nil {
		logf("account name lookup failed: %v", err)
		return ""
	}
	m := regexp.MustCompile(`"accountName":\{"(?:simpleText|content)":"(.*?)"`).FindSubmatch(raw)
	if m != nil {
		return string(m[1])
	}
	if m := regexp.MustCompile(`"accountName":"(.*?)"`).FindSubmatch(raw); m != nil {
		return string(m[1])
	}
	return ""
}

func deviceID() string {
	// Stable per install, not identifying: just what Google expects as a
	// device identifier.
	p := filepath.Join(dataDir, "device-id")
	if b, err := os.ReadFile(p); err == nil && len(b) > 8 {
		return strings.TrimSpace(string(b))
	}
	id := fmt.Sprintf("%d-%d", time.Now().UnixNano(), os.Getpid())
	_ = os.WriteFile(p, []byte(id), 0o600)
	return id
}

func httpGet(u string) (string, error) {
	req, err := http.NewRequest("GET", u, nil)
	if err != nil {
		return "", err
	}
	req.Header.Set("User-Agent", tvUserAgent)
	req.Header.Set("Accept-Language", "en-US,en;q=0.9")
	resp, err := httpClient.Do(req)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("GET %s: HTTP %d", shortURL(u), resp.StatusCode)
	}
	b, err := io.ReadAll(io.LimitReader(resp.Body, 8<<20))
	if err != nil {
		return "", err
	}
	return string(b), nil
}
