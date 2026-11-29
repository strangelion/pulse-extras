module pulse-extras/share-lan

go 1.27.0

require (
	github.com/quic-go/quic-go v0.66.0
	github.com/pkg/sftp v1.13.13
	github.com/jlaffaye/ftp v0.2.4
	golang.org/x/crypto v0.54.0
	pulse-extras/security v0.0.0
)
replace pulse-extras/security => ../../security/go

require (
	github.com/kr/fs v0.1.0 // indirect
	golang.org/x/net v0.56.0 // indirect
	golang.org/x/sys v0.47.0 // indirect
)
