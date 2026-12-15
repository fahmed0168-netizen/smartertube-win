//go:build !windows

package main

// Development builds only. On Linux there is no DPAPI, so the token file is
// stored with file permissions alone. The shipped program is Windows only and
// always uses dpapi_windows.go.

func sealSecret(plain []byte) ([]byte, error) {
	logf("WARNING: development build, token is not encrypted with DPAPI")
	return plain, nil
}

func openSecret(sealed []byte) ([]byte, error) {
	return sealed, nil
}
