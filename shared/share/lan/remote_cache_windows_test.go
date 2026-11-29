//go:build windows

package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestRemoteCacheDeleteOnClose(t *testing.T){
	root:=filepath.Join(t.TempDir(),"private-cache")
	if err:=createPrivateDirectory(root);err!=nil{t.Fatal(err)}
	f,cleanup,err:=createRemoteCache(root,4)
	if err!=nil{t.Fatal(err)}
	if _,err=f.Write([]byte("test"));err!=nil{cleanup();t.Fatal(err)}
	cleanup()
	entries,err:=os.ReadDir(root)
	if err!=nil||len(entries)!=0{t.Fatalf("remote cache retained: %v %v",entries,err)}
}
