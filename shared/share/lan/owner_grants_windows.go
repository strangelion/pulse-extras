//go:build windows

package main

import (
	"errors"
	"fmt"
	"os"
	"syscall"
)

// Volume serial and file index survive process restart. Bind to the opened
// directory, not a path string; audit rejects reparse/remote roots first.
func serviceDirectoryIdentity(path string)(string,error){
	before,err:=os.Lstat(path);if err!=nil||!before.IsDir()||before.Mode()&os.ModeSymlink!=0{return "",errServiceGrant}
	f,err:=os.Open(path);if err!=nil{return "",err};defer f.Close()
	info,err:=f.Stat();if err!=nil||!info.IsDir()||!os.SameFile(before,info){return "",errServiceGrant}
	var raw syscall.ByHandleFileInformation
	if err:=syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()),&raw);err!=nil{return "",err}
	if raw.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT!=0{return "",errors.New("directory reparse point")}
	return fmt.Sprintf("%08x:%08x%08x",raw.VolumeSerialNumber,raw.FileIndexHigh,raw.FileIndexLow),nil
}
func publishServiceUpload(from,to string)error{return moveBatchNoReplace(from,to)}
