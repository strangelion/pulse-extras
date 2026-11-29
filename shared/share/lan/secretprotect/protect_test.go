package secretprotect

import (
	"bytes"
	"errors"
	"runtime"
	"testing"
)

func TestLimits(t *testing.T) {
	for _, tc := range []struct {
		input []byte
		purpose string
		limit int
	}{
		{nil, "test", 100},
		{[]byte("x"), "", 100},
		{[]byte("x"), "test", MaxBytes + 1},
	} {
		if _, err := Seal(tc.input, tc.purpose, tc.limit); !errors.Is(err, ErrInvalid) {
			t.Fatal("invalid input not rejected", err)
		}
	}
	if runtime.GOOS != "windows" {
		if _, err := Seal([]byte("x"), "test", 100); !errors.Is(err, ErrUnavailable) {
			t.Fatal("unsupported platform failed open", err)
		}
	}
}

func TestCurrentUserProtection(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("Windows DPAPI")
	}
	const purpose = "pulse-extras.test.v1"
	raw := []byte("synthetic credential fixture")
	sealed, err := Seal(raw, purpose, 4096)
	if err != nil {
		t.Fatal(err)
	}
	defer clear(sealed)
	plain, err := Open(sealed, purpose, 1024)
	if err != nil || !bytes.Equal(raw, plain) {
		t.Fatal("round trip failed", err)
	}
	clear(plain)
	if _, err := Open(sealed, "pulse-extras.other.v1", 1024); !errors.Is(err, ErrProtection) {
		t.Fatal("wrong purpose accepted", err)
	}
	if _, err := Open(sealed, purpose, 1); !errors.Is(err, ErrProtection) {
		t.Fatal("output limit ignored", err)
	}
	sealed[len(sealed)/2] ^= 1
	if _, err := Open(sealed, purpose, 1024); !errors.Is(err, ErrProtection) {
		t.Fatal("tampering accepted", err)
	}
	legacy, err := LegacyUnscoped(raw, 4096, false)
	if err != nil {
		t.Fatal(err)
	}
	defer clear(legacy)
	plain, err = LegacyUnscoped(legacy, 1024, true)
	if err != nil || !bytes.Equal(raw, plain) {
		t.Fatal("legacy compatibility failed", err)
	}
	clear(plain)
	if _, err := Open(legacy, purpose, 1024); !errors.Is(err, ErrProtection) {
		t.Fatal("legacy blob accepted as scoped credential", err)
	}
}
