//go:build windows

package main

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
	"unsafe"
)

func TestPrivateDirectoryDOSAlias(t *testing.T){
	root:=t.TempDir()
	long:=filepath.Join(root,"ordinary long directory name")
	if err:=os.Mkdir(long,0700);err!=nil{t.Fatal(err)}
	canonical,err:=plainDirectoryPath(long)
	if err!=nil{t.Fatal(err)}
	a,err:=os.Stat(canonical)
	if err!=nil{t.Fatal(err)}
	b,err:=os.Stat(long)
	if err!=nil || !os.SameFile(a,b){t.Fatal("normalization changed identity",err)}
	// 8.3 aliases are optional on NTFS. Verify when the volume provides one.
	proc:=kernel32.NewProc("GetShortPathNameW")
	w,err:=syscall.UTF16PtrFromString(long)
	if err!=nil{t.Fatal(err)}
	var buf [32768]uint16
	n,_,_:=proc.Call(uintptr(unsafe.Pointer(w)),uintptr(unsafe.Pointer(&buf[0])),uintptr(len(buf)))
	if n==0 || n>=uintptr(len(buf)){t.Skip("short DOS alias unavailable")}
	short:=syscall.UTF16ToString(buf[:n])
	if equalLocalPath(short,long){t.Skip("volume does not supply a distinct DOS alias")}
	child:=filepath.Join(short,"private")
	if err:=createPrivateDirectory(child);err!=nil{t.Fatal(err)}
	if err:=auditPrivateDirectory(filepath.Join(long,"private"));err!=nil{t.Fatal(err)}
}

func TestPrivateDirectoryRejectsReparseAncestor(t *testing.T){
	root:=t.TempDir()
	real:=filepath.Join(root,"real")
	if err:=os.Mkdir(real,0700);err!=nil{t.Fatal(err)}
	link:=filepath.Join(root,"link")
	if err:=os.Symlink(real,link);err!=nil{t.Skipf("directory symlink unavailable: %v",err)}
	if err:=createPrivateDirectory(filepath.Join(link,"private"));err==nil{t.Fatal("accepted reparse ancestor")}
	if _,err:=os.Stat(filepath.Join(real,"private"));!os.IsNotExist(err){t.Fatal("unexpected target creation",err)}
}


func TestPulseExtendedSourcePath(t *testing.T){
	root:=t.TempDir()
	dir:=filepath.Join(root,"目录 with spaces")
	if err:=os.Mkdir(dir,0700);err!=nil{t.Fatal(err)}
	file:=filepath.Join(dir,"测试.png")
	data:=[]byte("pulse handoff source")
	if err:=os.WriteFile(file,data,0600);err!=nil{t.Fatal(err)}
	for _,path:=range []string{file,"\\\\?\\"+file}{
		if err:=auditBatchSource(path);err!=nil{t.Fatalf("source admission: %v",err)}
		scan,err:=scanBatch(context.Background(),[]string{path})
		if err!=nil{t.Fatalf("source scan: %v",err)}
		if len(scan.m.Entries)!=1||scan.m.Entries[0].Path!="测试.png"||scan.m.Entries[0].Size!=uint64(len(data)){t.Fatal("incorrect source manifest")}
		reader,closer,err:=scan.open(context.Background(),0)
		if err!=nil{t.Fatal(err)}
		got:=make([]byte,len(data))
		n,err:=reader.ReadAt(got,0)
		if closeErr:=closer.Close();closeErr!=nil{t.Fatal(closeErr)}
		if err!=nil||n!=len(data)||string(got)!=string(data){t.Fatal("incorrect source bytes",err)}
	}
	scan,err:=scanBatch(context.Background(),[]string{"\\\\?\\"+dir})
	if err!=nil{t.Fatal(err)}
	if len(scan.m.Entries)!=2{t.Fatal("directory scan lost content")}
	if _,err:=plainDirectoryPath("\\\\?\\"+dir);err==nil{t.Fatal("private directory policy widened")}
}

func TestPulseExtendedSourceLongPath(t *testing.T){
	dir:=t.TempDir()
	for len(dir)<300{
		dir=filepath.Join(dir,strings.Repeat("a",40))
		if err:=os.Mkdir(dir,0700);err!=nil{t.Fatal(err)}
	}
	file:=filepath.Join(dir,"file.bin")
	if err:=os.WriteFile(file,[]byte("long path"),0600);err!=nil{t.Fatal(err)}
	for _,path:=range []string{file,"\\\\?\\"+file}{
		if _,err:=scanBatch(context.Background(),[]string{path});err!=nil{t.Fatal(err)}
	}
}

func TestPulseExtendedSourceRejectsAmbiguousAndNonlocal(t *testing.T){
	for _,path:=range []string{
		"\\\\?\\UNC\\server\\IPC$\\a",
		"\\\\server\\pipe\\a",
		"\\\\server\\share\\..\\a",
		"\\\\server\\share\\NUL.txt",
		"\\\\server",
		"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\a",
		"\\\\.\\C:\\a",
		"\\\\?\\C:relative",
		"\\\\?\\C:\\a\\..\\b",
		"\\\\?\\C:\\a\\.\\b",
		"\\\\?\\C:\\a.\\b",
		"\\\\?\\C:\\a \\b",
		"\\\\?\\C:\\a\\NUL.txt",
		"\\\\?\\C:\\a\\file:stream",
		"\\\\?\\C:\\a\\\\b",
		"\\\\?\\C:\\a/b",
	}{
		if _,err:=sourceDOSPath(path);err==nil{t.Fatalf("accepted unsupported spelling %q",path)}
	}
}

func TestPulseExtendedSourceRejectsReparseAncestor(t *testing.T){
	root:=t.TempDir()
	real:=filepath.Join(root,"real")
	if err:=os.Mkdir(real,0700);err!=nil{t.Fatal(err)}
	file:=filepath.Join(real,"file.txt")
	if err:=os.WriteFile(file,[]byte("test"),0600);err!=nil{t.Fatal(err)}
	link:=filepath.Join(root,"link")
	if err:=os.Symlink(real,link);err!=nil{t.Skipf("directory symlink unavailable: %v",err)}
	if err:=auditBatchSource("\\\\?\\"+filepath.Join(link,"file.txt"));err==nil{t.Fatal("accepted reparse ancestor")}
}


func TestSourceVolumePolicy(t *testing.T){
	for kind:=uintptr(0);kind<=8;kind++{
		if sourceKindAllowed(kind)!=(kind>=2&&kind<=6){t.Fatalf("unexpected policy for drive type %d",kind)}
	}
	for _,pair:=range [][2]string{
		{"E:\\file.txt","E:\\file.txt"},
		{"\\\\?\\R:\\data\\file.txt","R:\\data\\file.txt"},
		{"\\\\server\\share\\file.txt","\\\\server\\share\\file.txt"},
		{"\\\\?\\UNC\\server\\share\\file.txt","\\\\server\\share\\file.txt"},
		{"\\\\server\\share","\\\\server\\share"},
	}{
		got,err:=sourceDOSPath(pair[0])
		if err!=nil||got!=pair[1]{t.Fatalf("unexpected source alias: %q %v",got,err)}
	}
}

// Opt-in read-only real storage test. The user supplies an ordinary existing
// file on the desired drive/share; never create data or credentials there.
func TestExternalStorageSource(t *testing.T){
	path:=os.Getenv("PULSE_SHARE_TEST_SOURCE")
	if path==""{t.Skip("set PULSE_SHARE_TEST_SOURCE to an existing test file on external storage")}
	if _,err:=scanBatch(context.Background(),[]string{path});err!=nil{t.Fatal(err)}
}
