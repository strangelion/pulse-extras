package main

import (
	"context"
	"crypto/tls"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"os"
	"path"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"pulse-extras/share-lan/sharecore"
)

// A single explicit remote file, never a remote browse capability or peer
// supplied URL. The original address stays on the local side of the wire.
const remoteCacheLimit int64 = 4 << 30
const remoteCacheReserve uint64 = 64 << 20

func remoteFileURL(raw string)(*url.URL,string,error){
	reject:=errors.New("remote source requires a plain remote file URL")
	if len(raw)==0||len(raw)>=2048||!strings.HasPrefix(raw,"https://")||strings.ContainsAny(raw,"?#@\\"){return nil,"",reject}
	u,err:=url.Parse(raw)
	if err!=nil||u.Scheme!="https"||u.Hostname()==""||u.User!=nil||u.Opaque!=""||u.RawQuery!=""||u.ForceQuery||u.Fragment!=""||u.Path==""||strings.HasSuffix(u.Path,"/"){return nil,"",reject}
	escaped:=strings.ToLower(u.EscapedPath())
	if strings.Contains(escaped,"%2f")||strings.Contains(escaped,"%5c"){return nil,"",reject}
	for _,part:=range strings.Split(strings.TrimPrefix(u.Path,"/"),"/"){
		if part==""||part=="."||part==".."{return nil,"",reject}
		for _,c:=range part{if unicode.IsControl(c)||c=='\\'{return nil,"",reject}}
	}
	leaf:=path.Base(u.Path)
	if !validName(leaf)||strings.Contains(leaf,"~"){return nil,"",reject}
	return u,leaf,nil
}

func remoteHTTPClient()(*http.Client,func()){
	transport:=&http.Transport{
		// Do not implicitly forward the selected address through inherited
		// proxy settings, credentials, redirects, or plaintext HTTP.
		DialContext:(&net.Dialer{Timeout:10*time.Second}).DialContext,
		TLSClientConfig:&tls.Config{MinVersion:tls.VersionTLS12},
		TLSHandshakeTimeout:10*time.Second,
		ResponseHeaderTimeout:20*time.Second,
		DisableCompression:true,
		DisableKeepAlives:true,
		MaxResponseHeaderBytes:64<<10,
	}
	client:=&http.Client{
		Transport:transport,
		Timeout:30*time.Minute,
		CheckRedirect:func(*http.Request,[]*http.Request)error{return http.ErrUseLastResponse},
	}
	return client,transport.CloseIdleConnections
}

// A single bounded credential frame from the managed private stdin pipe.
// Never include either field, URL or a server response in returned errors.
type remoteBasic struct{user,pass []byte}
func(a *remoteBasic)clear(){clear(a.user);clear(a.pass);a.user=nil;a.pass=nil}
func parseRemoteBasic(line string)(remoteBasic,error){
	bad:=errors.New("remote source authentication input invalid")
	if len(line)>513{return remoteBasic{},bad}
	u,p,ok:=strings.Cut(line,":")
	if !ok||len(u)==0||len(p)==0||len(u)>256||len(p)>256{return remoteBasic{},bad}
	user,err:=hex.DecodeString(u);if err!=nil{return remoteBasic{},bad}
	pass,err:=hex.DecodeString(p)
	a:=remoteBasic{user,pass}
	valid:=func(v []byte)bool{
		if !utf8.Valid(v){return false}
		for _,b:=range v{if b<32||b==127{return false}}
		return len(v)>0
	}
	if err!=nil||!valid(user)||!valid(pass)||strings.ContainsRune(string(user),':'){a.clear();return remoteBasic{},bad}
	return a,nil
}

type remoteCacheFactory func(int64)(*os.File,func(),error)
type borrowedRemoteFile struct{}
func(borrowedRemoteFile)Close()error{return nil}

// Complete a bounded immutable local snapshot before offering it to a peer.
// The cache owner stays alive until all transfer lanes have drained.
func materializeRemote(ctx context.Context,client *http.Client,u *url.URL,leaf string,create remoteCacheFactory)(batchSource,func(),error){
	return materializeRemoteAuth(ctx,client,u,leaf,create,nil)
}
func materializeRemoteAuth(ctx context.Context,client *http.Client,u *url.URL,leaf string,create remoteCacheFactory,auth *remoteBasic)(batchSource,func(),error){
	req,err:=http.NewRequestWithContext(ctx,http.MethodGet,u.String(),nil)
	if err!=nil{return batchSource{},nil,errors.New("remote source requires a plain remote file URL")}
	req.Header.Set("Accept-Encoding","identity")
	// All source fetches are no-redirect even with an injected HTTP client.
	copyClient:=*client
	copyClient.CheckRedirect=func(*http.Request,[]*http.Request)error{return http.ErrUseLastResponse}
	client=&copyClient
	if auth!=nil{
		if u.Scheme!="https"||len(auth.user)==0||len(auth.pass)==0{return batchSource{},nil,errors.New("remote source authentication input invalid")}
		req.SetBasicAuth(string(auth.user),string(auth.pass))
	}
	resp,err:=client.Do(req)
	req.Header.Del("Authorization")
	if err!=nil{
		if ctx.Err()!=nil{return batchSource{},nil,ctx.Err()}
		return batchSource{},nil,errors.New("remote source HTTPS request failed")
	}
	defer resp.Body.Close()
	if resp.StatusCode!=http.StatusOK{return batchSource{},nil,fmt.Errorf("remote source HTTP status %d",resp.StatusCode)}
	encoding:=resp.Header.Get("Content-Encoding")
	if resp.ContentLength<0||resp.ContentLength>remoteCacheLimit||resp.Uncompressed||(encoding!=""&&!strings.EqualFold(encoding,"identity"))||resp.Header.Get("Content-Range")!=""{
		return batchSource{},nil,errors.New("remote source size or encoding unsupported")
	}
	return snapshotRemote(ctx,leaf,resp.ContentLength,resp.Body,nil,create)
}

// All remote transports share one bounded, verified, private snapshot.
func snapshotRemote(ctx context.Context,leaf string,size int64,body io.Reader,finish func()error,create remoteCacheFactory)(batchSource,func(),error){
	if size<0||size>remoteCacheLimit||!validName(leaf){return batchSource{},nil,errors.New("remote source size or encoding unsupported")}
	f,cleanup,err:=create(size)
	if err!=nil{return batchSource{},nil,err}
	ok:=false
	defer func(){if !ok{cleanup()}}()
	n,err:=io.CopyBuffer(f,io.LimitReader(body,size+1),make([]byte,sharecore.BufferSize))
	if ctx.Err()!=nil{return batchSource{},nil,ctx.Err()}
	if err!=nil||n!=size{return batchSource{},nil,errors.New("remote source body incomplete")}
	if finish!=nil&&finish()!=nil{return batchSource{},nil,errors.New("remote source completion unconfirmed")}
	if err:=f.Sync();err!=nil{return batchSource{},nil,errors.New("remote source cache unavailable")}
	entry,err:=sharecore.InspectFile(ctx,leaf,uint64(n),f)
	if ctx.Err()!=nil{return batchSource{},nil,ctx.Err()}
	if err!=nil{return batchSource{},nil,errors.New("remote source body incomplete")}
	m:=sharecore.Manifest{Entries:[]sharecore.Entry{entry}}
	if err:=m.Validate();err!=nil{return batchSource{},nil,errors.New("remote source size or encoding unsupported")}
	ok=true
	return batchSource{m,func(ctx context.Context,i uint32)(io.ReaderAt,io.Closer,error){
		if err:=ctx.Err();err!=nil{return nil,nil,err}
		if i!=0{return nil,nil,errors.New("invalid remote source index")}
		return f,borrowedRemoteFile{},nil
	}},cleanup,nil
}

func sendRemoteBatchCLI(ctx context.Context,c console,b binding,addr netip.AddrPort,store,label,raw,cache string,basic bool,credentialMode,hostKey string,tree,quic bool,channels int)error{
	var u,scope *url.URL
	var leaf string
	var err error
	if tree {
		u,scope,err=webDAVCollection(raw)
		if err==nil{leaf=path.Base(strings.TrimSuffix(u.Path,"/"));if !validName(leaf)||strings.Contains(leaf,"~"){err=errWebDAVResponse}}
	}else{u,leaf,err=remoteSourceURL(raw);scope=u}
	if err!=nil{return err}
	hostPin,err:=remoteHostPin(u,hostKey);if err!=nil{return err}
	if u.Scheme!="https"&&!basic{return errCredential}
	if store==""||label==""{return errors.New("batch requires a saved peer")}
	limit,_,err:=batchChannelLimit(channels);if err!=nil{return err}
	id,pin,err:=sessionIdentity(c,store,label);if err!=nil{return err}
	check:=func(ctx context.Context)error{return batchGrant(ctx,store,label,id,pin)}
	if err:=check(ctx);err!=nil{return err}
	if err:=auditPrivateDirectory(cache);err!=nil{return errors.New("remote source cache unavailable")}
	// No URL path, token or server response in diagnostics.
	prompt:="OFFER fetch one explicitly entered remote file into private temporary storage and send to the selected paired device? Enter yes:"
	if credentialMode=="save"{prompt="OFFER fetch and verify the remote file, save or replace its scoped Windows-protected credential, then send to the selected paired device? Enter yes:"}
	if credentialMode=="saved"{prompt="OFFER use the saved credential for this remote directory/account, fetch and verify the file, then send to the selected paired device? Enter yes:"}
	if tree{prompt="OFFER recursively read this HTTPS WebDAV collection and its direct descendants, using the chosen account if supplied, verify a bounded local snapshot, and send it to the selected paired device? Enter yes:"}
	if tree&&credentialMode=="saved"{prompt="OFFER use the saved credential for this WebDAV collection and its descendants, verify a bounded local snapshot, then send to the selected paired device? Enter yes:"}
	if tree&&credentialMode=="save"{return errors.New("save credentials with an explicit file fetch before sending a WebDAV tree")}
	answer,err:=c.prompt(prompt)
	if err!=nil{return err}
	if answer!="yes"{return errors.New("remote source declined")}
	if err:=check(ctx);err!=nil{return err}
	var auth *remoteBasic
	if basic{
		if !isManaged(ctx){return errors.New("remote authentication requires managed input")}
		line,err:=c.prompt("REMOTEINPUT")
		if err!=nil{return err}
		var parsed remoteBasic
		if credentialMode=="saved"{
			account,e:=parseRemoteAccount(line);if e!=nil{return e}
			defer clear(account)
			parsed,err=loadRemoteCredential(store,scope,account,hostPin)
		}else{parsed,err=parseRemoteBasic(line)}
		if err!=nil{return err}
		auth=&parsed
		defer auth.clear()
	}
	client,closeHTTP:=remoteHTTPClient()
	defer closeHTTP()
	fmt.Println("REMOTE SOURCE fetching and verifying selected file")
	create:=func(size int64)(*os.File,func(),error){return createRemoteCache(cache,size)}
	var s batchSource
	var cleanup func()
	if tree{s,cleanup,err=materializeWebDAVTree(ctx,client,u,leaf,auth,create)}else if u.Scheme=="https"{s,cleanup,err=materializeRemoteAuth(ctx,client,u,leaf,create,auth)}else{s,cleanup,err=materializeRemoteProtocol(ctx,u,leaf,hostPin,auth,create)}
	if err!=nil{return err}
	defer cleanup()
	if err:=check(ctx);err!=nil{return err}
	if credentialMode=="save"{
		if auth==nil{return errors.New("missing remote credential")}
		if err:=saveRemoteCredential(store,scope,*auth,hostPin);err!=nil{return err}
		fmt.Println("REMOTE SOURCE credential saved")
	}
	if auth!=nil{auth.clear()}
	if err:=check(ctx);err!=nil{return err}
	link,err:=openBatchSender(ctx,b,addr,id,pin,quic);if err!=nil{return err}
	defer link.close()
	if err:=batchSend(ctx,link,s,sharecore.Files,pin,limit,check);err!=nil{return err}
	fmt.Println("COMPLETED batch session")
	return nil
}
