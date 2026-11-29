//go:build !windows

package secretprotect

func platformTransform([]byte, []byte, int, bool) ([]byte, error) {
	return nil, ErrUnavailable
}
