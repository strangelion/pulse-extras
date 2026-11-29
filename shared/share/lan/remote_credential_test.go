package main

import (
	"bytes"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"testing"
)

func TestCredentialScopeAndAccount(t *testing.T){
	scope:=func(raw,user string)[32]byte{t.Helper();u,_,err:=remoteFileURL(raw);if err!=nil{t.Fatal(err)};s,err:=credentialScope(u,[]byte(user));if err!=nil{t.Fatal(err)};return s}
	a:=scope("https://EXAMPLE.test/a/file.bin","User")
	if a!=scope("https://example.test:443/a/other.bin","User"){t.Fatal("canonical directory scope mismatch")}
	for _,v:=range [][2]string{{"https://example.test/b/file.bin","User"},{"https://example.test:444/a/file.bin","User"},{"https://other.test/a/file.bin","User"},{"https://example.test/a/file.bin","user"}}{if a==scope(v[0],v[1]){t.Fatal("scope collision")}}
	for _,v:=range []string{"","61:62","3a:","ff:","61:00"}{if _,err:=parseRemoteAccount(v);err==nil{t.Fatal("accepted malformed account frame")}}
	if b,err:=parseRemoteAccount("75736572:");err!=nil||string(b)!="user"{t.Fatal("account frame rejected")}
	if _,err:=credentialScope(&url.URL{Scheme:"http",Host:"example.test",Path:"/a/file.bin"},[]byte("User"));err==nil{t.Fatal("plaintext scope accepted")}
}
func TestRemoteCredentialDPAPILifecycle(t *testing.T){
	if runtime.GOOS!="windows"{t.Skip("Windows DPAPI")}
	root:=filepath.Join(t.TempDir(),"private")
	if err:=createPrivateDirectory(root);err!=nil{t.Fatal(err)}
	u,_,err:=remoteFileURL("https://example.test/a/file.bin");if err!=nil{t.Fatal(err)}
	other,_,_:=remoteFileURL("https://example.test/b/file.bin")
	a:=remoteBasic{[]byte("user"),[]byte("synthetic password")};defer a.clear()
	if err:=saveRemoteCredential(root,u,a);err!=nil{t.Fatal(err)}
	s,err:=credentialScope(u,a.user);if err!=nil{t.Fatal(err)}
	blob,err:=os.ReadFile(credentialPath(root,s));if err!=nil{t.Fatal(err)}
	if bytes.Contains(blob,a.pass){t.Fatal("plaintext password persisted")}
	got,err:=loadRemoteCredential(root,u,a.user);if err!=nil||!bytes.Equal(got.pass,a.pass){t.Fatal("load failed",err)};got.clear()
	if _,err:=loadRemoteCredential(root,other,a.user);err==nil{t.Fatal("cross-directory reuse")}
	otherScope,_:=credentialScope(other,a.user)
	if _,err:=openRemoteCredential(otherScope,a.user,blob);err==nil{t.Fatal("copied ciphertext accepted")}
	blob[len(blob)/2]^=1
	if _,err:=openRemoteCredential(s,a.user,blob);err==nil{t.Fatal("tamper accepted")}
	clear(a.pass);a.pass=[]byte("new synthetic password")
	if err:=saveRemoteCredential(root,u,a);err!=nil{t.Fatal(err)}
	got,err=loadRemoteCredential(root,u,a.user);if err!=nil||!bytes.Equal(got.pass,a.pass){t.Fatal("replacement failed",err)};got.clear()
	if err:=deleteRemoteCredential(root,u,a.user);err!=nil{t.Fatal(err)}
	if _,err:=loadRemoteCredential(root,u,a.user);err==nil{t.Fatal("deleted credential reused")}
}
