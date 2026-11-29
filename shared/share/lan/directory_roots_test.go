package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestDirectoryServiceRootAdmission(t *testing.T){
	parent:=t.TempDir()
	a:=filepath.Join(parent,"a");b:=filepath.Join(parent,"b")
	for _,p:=range []string{a,b,filepath.Join(a,"nested"),filepath.Join(b,"a")}{if err:=os.Mkdir(p,0700);err!=nil{t.Fatal(err)}}
	roots,err:=admitDirectoryRoots([]string{a,b})
	if err!=nil||len(roots)!=2{t.Fatal("valid selection rejected",err)}
	if err:=checkDirectoryRoots(roots);err!=nil{t.Fatal(err)}
	for _,paths:=range [][]string{{a,a},{a,filepath.Join(a,"nested")},{a,filepath.Join(b,"a")},{a,"relative"}}{
		if _,err:=admitDirectoryRoots(paths);err==nil{t.Fatal("invalid roots accepted",paths)}
	}
	if err:=os.Rename(b,b+"-old");err!=nil{t.Fatal(err)}
	if err:=os.Mkdir(b,0700);err!=nil{t.Fatal(err)}
	if err:=checkDirectoryRoots(roots);err==nil{t.Fatal("replaced root admitted")}
}
