//go:build windows

package main

import (
	"pulse-extras/share-lan/secretprotect"

	"golang.org/x/sys/windows"
)

// These Win32 helpers also serve existing private-directory operations.
var kernel32 = windows.NewLazySystemDLL("kernel32.dll")
var localFree = kernel32.NewProc("LocalFree")

// Preserve existing identity.dpapi blobs; use scoped Seal/Open for new
// credential records rather than reusing the legacy identity format.
func protectIdentity(input []byte) ([]byte, error) {
	return secretprotect.LegacyUnscoped(input, storeLimit, false)
}
func unprotectIdentity(input []byte) ([]byte, error) {
	return secretprotect.LegacyUnscoped(input, storeLimit, true)
}
