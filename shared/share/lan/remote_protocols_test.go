package main

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"io"
	"net"
	"net/netip"
	"os"
	"strings"
	"testing"

	"golang.org/x/crypto/ssh"
)

func TestRemoteProtocolAdmission(t *testing.T){
	for _,raw:=range []string{"ftp://example.test/a.bin","sftp://user:pass@example.test/a.bin","ftps://example.test/a%0d%0a.bin","sftp://example.test/a/../file","ftps://example.test:0/file","sftp://example.test/a%2fb"}{
		if _,_,err:=remoteSourceURL(raw);err==nil{t.Fatal("unsafe remote URL admitted")}
	}
	u,leaf,err:=remoteSourceURL("sftp://example.test/a/file.bin");if err!=nil||leaf!="file.bin"||remoteAddress(u)!="example.test:22"{t.Fatal("SFTP URL rejected",err)}
	if _,err:=remoteHostPin(u,"");err==nil{t.Fatal("missing SSH pin accepted")}
	pin,err:=remoteHostPin(u,strings.Repeat("ab",32));if err!=nil{t.Fatal(err)}
	s,err:=credentialScope(u,[]byte("account"),pin);if err!=nil{t.Fatal(err)}
	other:=pin;other[0]^=1
	s2,err:=credentialScope(u,[]byte("account"),other);if err!=nil||s==s2{t.Fatal("host key scope not isolated")}
	ftps,_,err:=remoteSourceURL("ftps://example.test/a/file.bin");if err!=nil||remoteAddress(ftps)!="example.test:21"{t.Fatal("FTPS URL rejected")}
	h,_,_:=remoteSourceURL("https://example.test:21/a/file.bin")
	f,_:=credentialScope(ftps,[]byte("account"));hs,_:=credentialScope(h,[]byte("account"));if f==hs{t.Fatal("protocol scopes collide")}
	pub,_,err:=ed25519.GenerateKey(rand.Reader);if err!=nil{t.Fatal(err)}
	key,err:=ssh.NewPublicKey(pub);if err!=nil{t.Fatal(err)}
	p:=sha256.Sum256(key.Marshal());if !matchesSSHHostKey(p,key)||matchesSSHHostKey(pin,key){t.Fatal("SSH host pin check")}
	control:=netip.MustParseAddr("127.0.0.1")
	for _,addr:=range []string{"127.0.0.2:1234","example.test:1234","127.0.0.1:0","127.0.0.1:65536"}{if ok,_:=sameFTPSDataHost(control,addr);ok{t.Fatal("unsafe FTPS data endpoint")}}
	if ok,err:=sameFTPSDataHost(control,"127.0.0.1:1234");err!=nil||!ok{t.Fatal("same host rejected")}
}
func TestRemoteControlBudget(t *testing.T){
	a,b:=net.Pipe();defer a.Close();defer b.Close()
	go func(){_,_=b.Write([]byte("12345"));_ = b.Close()}()
	c:=&boundedFTPControl{Conn:a,remaining:4}
	got,err:=io.ReadAll(c)
	if err==nil||string(got)!="1234"{t.Fatal("control budget failed",err)}
}
func TestSharedSnapshotCompletion(t *testing.T){
	for _,fail:=range []bool{false,true}{
		cleaned:=false
		data:=[]byte("test")
		create:=func(n int64)(*os.File,func(),error){f,e:=os.CreateTemp(t.TempDir(),"snapshot");return f,func(){cleaned=true;_ = f.Close()},e}
		finish:=func()error{if fail{return errRemoteProtocol};return nil}
		s,cleanup,err:=snapshotRemote(context.Background(),"file.bin",4,bytes.NewReader(data),finish,create)
		if fail{if err==nil||!cleaned{t.Fatal("unconfirmed snapshot exposed")};continue}
		if err!=nil||s.m.Entries[0].Hash!=sha256.Sum256(data){t.Fatal("snapshot failed",err)}
		cleanup()
	}
}
