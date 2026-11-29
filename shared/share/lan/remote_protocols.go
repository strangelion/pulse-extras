package main

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"crypto/x509"
	"errors"
	"io"
	"net"
	"net/netip"
	"net/url"
	"strconv"
	"strings"
	"time"

	"github.com/jlaffaye/ftp"
	"github.com/pkg/sftp"
	"golang.org/x/crypto/ssh"
)

var errRemoteProtocol = errors.New("remote protocol connection or read failed")
const ftpsControlBudget = 1024 * 1024

func remoteDefaultPort(scheme string)string{
	switch scheme{case "sftp":return "22";case "ftps":return "21";default:return "443"}
}
func remoteSourceURL(raw string)(*url.URL,string,error){
	scheme,rest,ok:=strings.Cut(raw,"://")
	if !ok||len(raw)>=2048||(scheme!="https"&&scheme!="sftp"&&scheme!="ftps"){return nil,"",errors.New("remote source requires HTTPS, SFTP or FTPS file URL")}
	u,leaf,err:=remoteFileURL("https://"+rest);if err!=nil{return nil,"",err}
	u.Scheme=scheme
	if u.Port()!=""{p,e:=strconv.ParseUint(u.Port(),10,16);if e!=nil||p==0{return nil,"",errRemoteProtocol}}
	return u,leaf,nil
}
func remoteHostPin(u *url.URL,raw string)([32]byte,error){
	var zero [32]byte
	if u==nil{return zero,errRemoteProtocol}
	if u.Scheme!="sftp"{if raw!=""{return zero,errRemoteProtocol};return zero,nil}
	pin,err:=parsePin(raw);if err!=nil||pin==zero{return zero,errors.New("SFTP requires a verified SHA-256 host key fingerprint")}
	return pin,nil
}
func remoteAddress(u *url.URL)string{
	p:=u.Port();if p==""{p=remoteDefaultPort(u.Scheme)}
	return net.JoinHostPort(u.Hostname(),p)
}
func matchesSSHHostKey(pin [32]byte,key ssh.PublicKey)bool{
	if key==nil||pin==([32]byte{}){return false}
	got:=sha256.Sum256(key.Marshal())
	return subtle.ConstantTimeCompare(got[:],pin[:])==1
}

func materializeRemoteProtocol(ctx context.Context,u *url.URL,leaf string,pin [32]byte,auth *remoteBasic,create remoteCacheFactory)(batchSource,func(),error){
	if u==nil||auth==nil||!validRemoteAccount(auth.user)||len(auth.pass)==0||len(auth.pass)>128{return batchSource{},nil,errCredential}
	for _,c:=range auth.pass{if c<32||c==127{return batchSource{},nil,errCredential}}
	ctx,cancel:=context.WithTimeout(ctx,30*time.Minute);defer cancel()
	switch u.Scheme{
	case "sftp":return materializeSFTP(ctx,u,leaf,pin,auth,create)
	case "ftps":return materializeFTPS(ctx,u,leaf,auth,create)
	default:return batchSource{},nil,errRemoteProtocol
	}
}

func materializeSFTP(ctx context.Context,u *url.URL,leaf string,pin [32]byte,auth *remoteBasic,create remoteCacheFactory)(batchSource,func(),error){
	raw,err:=(&net.Dialer{Timeout:10*time.Second}).DialContext(ctx,"tcp",remoteAddress(u))
	if err!=nil{return batchSource{},nil,errRemoteProtocol};defer raw.Close()
	stop:=context.AfterFunc(ctx,func(){_ = raw.Close()});defer stop()
	handshakeDeadline:=time.Now().Add(20*time.Second)
	if d,ok:=ctx.Deadline();ok&&d.Before(handshakeDeadline){handshakeDeadline=d}
	if raw.SetDeadline(handshakeDeadline)!=nil{return batchSource{},nil,errRemoteProtocol}
	config:=&ssh.ClientConfig{
		User:string(auth.user),Auth:[]ssh.AuthMethod{ssh.Password(string(auth.pass))},
		HostKeyAlgorithms:[]string{ssh.KeyAlgoED25519,ssh.KeyAlgoECDSA256,ssh.KeyAlgoECDSA384,ssh.KeyAlgoECDSA521,ssh.KeyAlgoRSASHA256,ssh.KeyAlgoRSASHA512},
		HostKeyCallback:func(_ string,_ net.Addr,key ssh.PublicKey)error{
			if !matchesSSHHostKey(pin,key){return errRemoteProtocol};return nil
		},
	}
	conn,chans,reqs,err:=ssh.NewClientConn(raw,remoteAddress(u),config)
	if err!=nil{return batchSource{},nil,errRemoteProtocol}
	client:=ssh.NewClient(conn,chans,reqs);defer client.Close()
	if d,ok:=ctx.Deadline();ok{if raw.SetDeadline(d)!=nil{return batchSource{},nil,errRemoteProtocol}}
	files,err:=sftp.NewClient(client,sftp.UseConcurrentReads(false))
	if err!=nil{return batchSource{},nil,errRemoteProtocol};defer files.Close()
	info,err:=files.Lstat(u.Path)
	if err!=nil||!info.Mode().IsRegular()||info.Size()<0||info.Size()>remoteCacheLimit{return batchSource{},nil,errRemoteProtocol}
	f,err:=files.Open(u.Path);if err!=nil{return batchSource{},nil,errRemoteProtocol};defer f.Close()
	before,err:=f.Stat();if err!=nil||!before.Mode().IsRegular()||before.Size()!=info.Size()||!before.ModTime().Equal(info.ModTime()){return batchSource{},nil,errRemoteProtocol}
	return snapshotRemote(ctx,leaf,before.Size(),f,func()error{
		after,err:=f.Stat()
		if err!=nil||!after.Mode().IsRegular()||after.Size()!=before.Size()||!after.ModTime().Equal(before.ModTime()){return errRemoteProtocol}
		return f.Close()
	},create)
}

// The FTP library reads control responses via textproto. Bound the whole
// control stream, including handshake bytes, before the parser sees it.
type boundedFTPControl struct{net.Conn; remaining int}
func(c *boundedFTPControl)Read(p []byte)(int,error){
	if len(p)==0{return 0,nil}
	if c.remaining<=0{return 0,errRemoteProtocol}
	if len(p)>c.remaining{p=p[:c.remaining]}
	n,err:=c.Conn.Read(p);c.remaining-=n;return n,err
}
func sameFTPSDataHost(control netip.Addr,addr string)(bool,error){
	host,port,err:=net.SplitHostPort(addr);if err!=nil{return false,errRemoteProtocol}
	ip,err:=netip.ParseAddr(host);if err!=nil{return false,errRemoteProtocol}
	p,err:=strconv.ParseUint(port,10,16);if err!=nil||p==0{return false,errRemoteProtocol}
	return control.IsValid()&&ip.Unmap()==control.Unmap(),nil
}

func materializeFTPS(ctx context.Context,u *url.URL,leaf string,auth *remoteBasic,create remoteCacheFactory)(batchSource,func(),error){
	return materializeFTPSWithRoots(ctx,u,leaf,auth,create,nil)
}
func materializeFTPSWithRoots(ctx context.Context,u *url.URL,leaf string,auth *remoteBasic,create remoteCacheFactory,roots *x509.CertPool)(batchSource,func(),error){
	// Explicit TLS only. Credentials are sent after AUTH TLS and a verified
	// handshake; PBSZ 0 / PROT P must succeed before any data connection.
	tlsConfig:=&tls.Config{ServerName:u.Hostname(),RootCAs:roots,MinVersion:tls.VersionTLS12,ClientSessionCache:tls.NewLRUClientSessionCache(4)}
	dialer:=net.Dialer{Timeout:10*time.Second}
	var conns []net.Conn
	var stops []func()bool
	defer func(){for _,stop:=range stops{stop()};for _,conn:=range conns{_ = conn.Close()}}()
	var control netip.Addr
	dial:=func(network,addr string)(net.Conn,error){
		first:=len(conns)==0
		if !first{
			if len(conns)!=1{return nil,errRemoteProtocol}
			ok,e:=sameFTPSDataHost(control,addr);if e!=nil||!ok{return nil,errRemoteProtocol}
		}
		raw,e:=dialer.DialContext(ctx,"tcp",addr);if e!=nil{return nil,errRemoteProtocol}
		conns=append(conns,raw)
		stops=append(stops,context.AfterFunc(ctx,func(){_ = raw.Close()}))
		if d,ok:=ctx.Deadline();ok{if raw.SetDeadline(d)!=nil{return nil,errRemoteProtocol}}
		if first{
			peer,ok:=raw.RemoteAddr().(*net.TCPAddr);if !ok{return nil,errRemoteProtocol}
			control=peer.AddrPort().Addr().Unmap()
			deadline:=time.Now().Add(30*time.Second);if d,ok:=ctx.Deadline();ok&&d.Before(deadline){deadline=d}
			if raw.SetDeadline(deadline)!=nil{return nil,errRemoteProtocol}
			return &boundedFTPControl{Conn:raw,remaining:ftpsControlBudget},nil
		}
		// The library's dial callback owns data TLS when supplied. Never
		// return the raw data socket, even for a zero-byte download.
		return tls.Client(raw,tlsConfig),nil
	}
	c,err:=ftp.Dial(remoteAddress(u),ftp.DialWithExplicitTLS(tlsConfig),ftp.DialWithDialFunc(dial),ftp.DialWithTrustPasvIP(false),ftp.DialWithShutTimeout(10*time.Second))
	if err!=nil{return batchSource{},nil,errRemoteProtocol}
	defer c.Quit()
	if err=c.Login(string(auth.user),string(auth.pass));err!=nil{return batchSource{},nil,errRemoteProtocol}
	size,err:=c.FileSize(u.Path);if err!=nil||size<0||size>remoteCacheLimit{return batchSource{},nil,errRemoteProtocol}
	if d,ok:=ctx.Deadline();ok{if conns[0].SetDeadline(d)!=nil{return batchSource{},nil,errRemoteProtocol}}
	r,err:=c.Retr(u.Path);if err!=nil{return batchSource{},nil,errRemoteProtocol}
	closed:=false
	defer func(){if !closed{_ = r.Close()}}()
	return snapshotRemote(ctx,leaf,size,r,func()error{closed=true;return r.Close()},create)
}

var _ io.Reader = (*boundedFTPControl)(nil)
