//go:build windows

package secretprotect

import (
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
)

type dataBlob struct {
	size uint32
	data *byte
}

var crypt32 = windows.NewLazySystemDLL("crypt32.dll")
var cryptProtect = crypt32.NewProc("CryptProtectData")
var cryptUnprotect = crypt32.NewProc("CryptUnprotectData")
var localFree = windows.NewLazySystemDLL("kernel32.dll").NewProc("LocalFree")

func platformTransform(input, purpose []byte, limit int, decrypt bool) ([]byte, error) {
	in := dataBlob{uint32(len(input)), &input[0]}
	var out dataBlob
	var entropy dataBlob
	var entropyPtr *dataBlob
	if len(purpose) != 0 {
		entropy = dataBlob{uint32(len(purpose)), &purpose[0]}
		entropyPtr = &entropy
	}
	proc := cryptProtect
	if decrypt {
		proc = cryptUnprotect
	}
	// CRYPTPROTECT_UI_FORBIDDEN; never machine scope.
	r, _, _ := proc.Call(uintptr(unsafe.Pointer(&in)), 0, uintptr(unsafe.Pointer(entropyPtr)), 0, 0, 1, uintptr(unsafe.Pointer(&out)))
	runtime.KeepAlive(input)
	runtime.KeepAlive(purpose)
	runtime.KeepAlive(&entropy)
	if out.data != nil {
		defer func() {
			if out.size <= MaxBytes {
				clear(unsafe.Slice(out.data, int(out.size)))
			}
			localFree.Call(uintptr(unsafe.Pointer(out.data)))
		}()
	}
	if r == 0 || out.data == nil || out.size == 0 || int(out.size) > limit {
		return nil, ErrProtection
	}
	return append([]byte(nil), unsafe.Slice(out.data, int(out.size))...), nil
}
