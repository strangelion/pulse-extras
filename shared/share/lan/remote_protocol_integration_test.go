package main

import (
	"bufio"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/pkg/sftp"
	"golang.org/x/crypto/ssh"
)

func fixtureCache(t *testing.T)remoteCacheFactory{
	return func(_ int64)(*os.File,func(),error){
		f,err:=os.CreateTemp(t.TempDir(),"snapshot")
		return f,func(){if f!=nil{_ = f.Close()}},err
	}
}

func TestSFTPVerifiedSnapshot(t *testing.T){
	_,secret,err:=ed25519.GenerateKey(rand.Reader);if err!=nil{t.Fatal(err)}
	signer,err:=ssh.NewSignerFromKey(secret);if err!=nil{t.Fatal(err)}
	cfg:=&ssh.ServerConfig{PasswordCallback:func(m ssh.ConnMetadata,p []byte)(*ssh.Permissions,error){
		if m.User()=="user"&&string(p)=="secret"{return nil,nil};return nil,errors.New("denied")
	}}
	cfg.AddHostKey(signer)
	listener,err:=net.Listen("tcp4","127.0.0.1:0");if err!=nil{t.Fatal(err)}
	defer listener.Close()
	handlers:=sftp.InMemHandler()
	done:=make(chan struct{})
	go func(){
		defer close(done)
		// Sequential setup, successful download and wrong-pin attempt.
		for i:=0;i<3;i++{
			raw,err:=listener.Accept();if err!=nil{return}
			func(){
				defer raw.Close()
				_ = raw.SetDeadline(time.Now().Add(10*time.Second))
				conn,chans,reqs,err:=ssh.NewServerConn(raw,cfg);if err!=nil{return}
				defer conn.Close()
				go ssh.DiscardRequests(reqs)
				for ch:=range chans{
					if ch.ChannelType()!="session"{_ = ch.Reject(ssh.UnknownChannelType,"session only");continue}
					channel,requests,err:=ch.Accept();if err!=nil{return}
					func(){
						defer channel.Close()
						for req:=range requests{
							var sub struct{Name string}
							if req.Type=="subsystem"&&ssh.Unmarshal(req.Payload,&sub)==nil&&sub.Name=="sftp"{
								_ = req.Reply(true,nil)
								srv:=sftp.NewRequestServer(channel,handlers);defer srv.Close()
								_ = srv.Serve();return
							}
							_ = req.Reply(false,nil)
						}
					}()
					return
				}
			}()
		}
	}()
	defer func(){_ = listener.Close();select{case <-done:case <-time.After(12*time.Second):t.Error("SSH fixture did not drain")}}()
	seed,err:=ssh.Dial("tcp",listener.Addr().String(),&ssh.ClientConfig{User:"user",Auth:[]ssh.AuthMethod{ssh.Password("secret")},HostKeyCallback:ssh.FixedHostKey(signer.PublicKey()),Timeout:3*time.Second})
	if err!=nil{t.Fatal(err)}
	sc,err:=sftp.NewClient(seed);if err!=nil{_ = seed.Close();t.Fatal(err)}
	f,err:=sc.Create("/file.bin");if err!=nil{_ = sc.Close();_ = seed.Close();t.Fatal(err)}
	_,err=f.Write([]byte("test"));closeErr:=f.Close();_ = sc.Close();_ = seed.Close()
	if err!=nil||closeErr!=nil{t.Fatal("fixture seed failed",err,closeErr)}
	u,leaf,err:=remoteSourceURL("sftp://"+listener.Addr().String()+"/file.bin");if err!=nil{t.Fatal(err)}
	pin:=sha256.Sum256(signer.PublicKey().Marshal())
	auth:=remoteBasic{[]byte("user"),[]byte("secret")};defer auth.clear()
	ctx,cancel:=context.WithTimeout(context.Background(),10*time.Second);defer cancel()
	s,cleanup,err:=materializeRemoteProtocol(ctx,u,leaf,pin,&auth,fixtureCache(t))
	if err!=nil{t.Fatal("SFTP transfer",err)}
	defer cleanup()
	if s.m.Entries[0].Hash!=sha256.Sum256([]byte("test")){t.Fatal("SFTP snapshot mismatch")}
	pin[0]^=1
	if _,_,err:=materializeRemoteProtocol(ctx,u,leaf,pin,&auth,fixtureCache(t));err==nil{t.Fatal("wrong SSH host pin accepted")}
}

func TestExplicitFTPSVerifiedSnapshot(t *testing.T){
	seed:=httptest.NewTLSServer(http.HandlerFunc(func(http.ResponseWriter,*http.Request){}))
	cert:=seed.TLS.Certificates[0]
	roots:=x509.NewCertPool();roots.AddCert(seed.Certificate());seed.Close()
	for _,denyProtection:=range []bool{false,true}{
		listener,err:=net.Listen("tcp4","127.0.0.1:0");if err!=nil{t.Fatal(err)}
		done:=make(chan error,1)
		go func(){
			raw,err:=listener.Accept();if err!=nil{done<-err;return}
			defer raw.Close()
			_ = raw.SetDeadline(time.Now().Add(10*time.Second))
			reply:=func(w io.Writer,text string)error{_,err:=io.WriteString(w,text+"\r\n");return err}
			if err:=reply(raw,"220 ready");err!=nil{done<-err;return}
			r:=bufio.NewReader(raw)
			line,err:=r.ReadString('\n')
			if err!=nil||strings.TrimSpace(line)!="AUTH TLS"{done<-errors.New("expected explicit TLS");return}
			if err:=reply(raw,"234 go ahead");err!=nil{done<-err;return}
			tlsConfig:=&tls.Config{Certificates:[]tls.Certificate{cert},MinVersion:tls.VersionTLS12}
			control:=tls.Server(raw,tlsConfig)
			if err:=control.Handshake();err!=nil{done<-err;return}
			r=bufio.NewReader(control)
			var data net.Listener
			defer func(){if data!=nil{_ = data.Close()}}()
			protected:=false
			for{
				line,err:=r.ReadString('\n');if err!=nil{done<-err;return}
				command:=strings.TrimSpace(line)
				switch command{
				case "USER user":err=reply(control,"331 password")
				case "PASS secret":err=reply(control,"230 logged in")
				case "FEAT":err=reply(control,"211 End")
				case "TYPE I":err=reply(control,"200 binary")
				case "PBSZ 0":err=reply(control,"200 ok")
				case "PROT P":
					if denyProtection{err=reply(control,"534 refused")}else{protected=true;err=reply(control,"200 protected")}
				case "SIZE /file.bin":err=reply(control,"213 4")
				case "EPSV":
					if !protected{done<-errors.New("data without PROT P");return}
					data,err=net.Listen("tcp4","127.0.0.1:0");if err==nil{err=reply(control,fmt.Sprintf("229 Entering Extended Passive Mode (|||%d|)",data.Addr().(*net.TCPAddr).Port))}
				case "RETR /file.bin":
					if data==nil||!protected{done<-errors.New("unexpected RETR");return}
					if err=reply(control,"150 opening");err!=nil{done<-err;return}
					d,e:=data.Accept();if e!=nil{done<-e;return}
					_ = d.SetDeadline(time.Now().Add(5*time.Second))
					dt:=tls.Server(d,tlsConfig);_,e=io.WriteString(dt,"test");closeErr:=dt.Close()
					if e!=nil||closeErr!=nil{done<-errors.Join(e,closeErr);return}
					err=reply(control,"226 complete")
				case "QUIT":_ = reply(control,"221 bye");done<-nil;return
				default:done<-errors.New("unexpected FTP command");return
				}
				if err!=nil{done<-err;return}
			}
		}()
		ctx,cancel:=context.WithTimeout(context.Background(),10*time.Second)
		u,leaf,err:=remoteSourceURL("ftps://"+listener.Addr().String()+"/file.bin");if err!=nil{t.Fatal(err)}
		auth:=remoteBasic{[]byte("user"),[]byte("secret")}
		s,cleanup,err:=materializeFTPSWithRoots(ctx,u,leaf,&auth,fixtureCache(t),roots)
		auth.clear();cancel();_ = listener.Close()
		select{case serverErr:=<-done:if serverErr!=nil{t.Fatal("FTPS fixture",serverErr)};case <-time.After(12*time.Second):t.Fatal("FTPS fixture did not drain")}
		if denyProtection{if err==nil{cleanup();t.Fatal("PROT P refusal accepted")};continue}
		if err!=nil{t.Fatal("FTPS transfer",err)}
		if s.m.Entries[0].Hash!=sha256.Sum256([]byte("test")){cleanup();t.Fatal("FTPS snapshot mismatch")}
		cleanup()
	}
}
