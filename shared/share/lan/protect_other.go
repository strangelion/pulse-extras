//go:build !windows

package main

import "pulse-extras/share-lan/secretprotect"

func protectIdentity(input []byte) ([]byte, error) {
	return secretprotect.LegacyUnscoped(input, storeLimit, false)
}
func unprotectIdentity(input []byte) ([]byte, error) {
	return secretprotect.LegacyUnscoped(input, storeLimit, true)
}
