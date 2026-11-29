// Package secretprotect provides bounded current-user OS secret protection.
// It owns neither persistence, credential lookup, authorization, nor logging.
package secretprotect

import "errors"

const MaxBytes = 1024 * 1024
const MaxPurposeBytes = 256

var ErrInvalid = errors.New("invalid secret protection input")
var ErrUnavailable = errors.New("current-user secret protection unavailable")
var ErrProtection = errors.New("current-user secret protection failed")

// Seal and Open require a stable public purpose (domain separation, not a key).
// Returned buffers belong to the caller; clear plaintext when finished.
func Seal(plaintext []byte, purpose string, limit int) ([]byte, error) {
	return transform(plaintext, purpose, limit, false, false)
}

func Open(sealed []byte, purpose string, limit int) ([]byte, error) {
	return transform(sealed, purpose, limit, true, false)
}

// LegacyUnscoped preserves the pre-existing Share identity.dpapi format only.
// New credentials must use Seal/Open with a distinct explicit purpose.
func LegacyUnscoped(input []byte, limit int, decrypt bool) ([]byte, error) {
	if len(input) > limit {
		return nil, ErrInvalid
	}
	return transform(input, "", limit, decrypt, true)
}

func transform(input []byte, purpose string, limit int, decrypt, legacy bool) ([]byte, error) {
	if len(input) == 0 || len(input) > MaxBytes || limit <= 0 || limit > MaxBytes || len(purpose) > MaxPurposeBytes || (!legacy && len(purpose) == 0) {
		return nil, ErrInvalid
	}
	return platformTransform(input, []byte(purpose), limit, decrypt)
}
