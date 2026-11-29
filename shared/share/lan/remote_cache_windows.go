//go:build windows

package main

import (
	"crypto/rand"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"syscall"
	"unsafe"
)

var remoteDiskFree=kernel32.NewProc("GetDiskFreeSpaceExW")

// One exclusive, delete-on-close file directly in an existing protected
// private spool. No named temp directory, no plaintext remote metadata;
// OS handle teardown deletes it even if the managed worker is terminated.
func createRemoteCache(root string,size int64)(*os.File,func(),error){
	unavailable:=errors.New("remote source cache unavailable")
	if size<0||size>remoteCacheLimit{return nil,nil,errors.New("remote source size or encoding unsupported")}
	if err:=auditPrivateDirectory(root);err!=nil{return nil,nil,unavailable}
	w,err:=syscall.UTF16PtrFromString(root);if err!=nil{return nil,nil,unavailable}
	var free uint64
	ok,_,_:=remoteDiskFree.Call(uintptr(unsafe.Pointer(w)),uintptr(unsafe.Pointer(&free)),0,0)
	if ok==0{return nil,nil,unavailable}
	if free<uint64(size)+remoteCacheReserve{return nil,nil,errors.New("remote source cache space insufficient")}
	var nonce [16]byte
	if _,err:=rand.Read(nonce[:]);err!=nil{return nil,nil,unavailable}
	name:=filepath.Join(root,fmt.Sprintf("source-cache-%x.tmp",nonce))
	w,err=syscall.UTF16PtrFromString(name);if err!=nil{return nil,nil,unavailable}
	const deleteAccess=0x00010000
	const deleteOnClose=0x04000000
	h,err:=syscall.CreateFile(w,syscall.GENERIC_READ|syscall.GENERIC_WRITE|deleteAccess,0,nil,syscall.CREATE_NEW,syscall.FILE_ATTRIBUTE_NORMAL|deleteOnClose,0)
	if err!=nil{return nil,nil,unavailable}
	f:=os.NewFile(uintptr(h),"remote-source-cache")
	if f==nil{syscall.CloseHandle(h);return nil,nil,unavailable}
	return f,func(){_ = f.Close()},nil
}
