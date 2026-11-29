package main

import (
	"context"
	"crypto/tls"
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

	"pulse-extras/share-lan/sharecore"
)

// A single explicit remote file, never a remote browse capability or peer
// supplied URL. The original address stays on the local side of the wire.
const remoteCacheLimit int64 = 4 << 30
const remoteCacheReserve uint64 = 64 << 20

func remoteFileURL(raw string)(*url.URL,string,error){
	reject:=errors.New("remote source requires a plain HTTPS file URL")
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

type remoteCacheFactory func(int64)(*os.File,func(),error)
type borrowedRemoteFile struct{}
func(borrowedRemoteFile)Close()error{return nil}

// Complete a bounded immutable local snapshot before offering it to a peer.
// The cache owner stays alive until all transfer lanes have drained.
func materializeRemote(ctx context.Context,client *http.Client,u *url.URL,leaf string,create remoteCacheFactory)(batchSource,func(),error){
	req,err:=http.NewRequestWithContext(ctx,http.MethodGet,u.String(),nil)
	if err!=nil{return batchSource{},nil,errors.New("remote source requires a plain HTTPS file URL")}
	req.Header.Set("Accept-Encoding","identity")
	resp,err:=client.Do(req)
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
	f,cleanup,err:=create(resp.ContentLength)
	if err!=nil{return batchSource{},nil,err}
	ok:=false
	defer func(){if !ok{cleanup()}}()
	n,err:=io.CopyBuffer(f,io.LimitReader(resp.Body,resp.ContentLength+1),make([]byte,sharecore.BufferSize))
	if ctx.Err()!=nil{return batchSource{},nil,ctx.Err()}
	if err!=nil||n!=resp.ContentLength{return batchSource{},nil,errors.New("remote source body incomplete")}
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

func sendRemoteBatchCLI(ctx context.Context,c console,b binding,addr netip.AddrPort,store,label,raw,cache string,quic bool,channels int)error{
	u,leaf,err:=remoteFileURL(raw);if err!=nil{return err}
	if store==""||label==""{return errors.New("batch requires a saved peer")}
	limit,_,err:=batchChannelLimit(channels);if err!=nil{return err}
	id,pin,err:=sessionIdentity(c,store,label);if err!=nil{return err}
	check:=func(ctx context.Context)error{return batchGrant(ctx,store,label,id,pin)}
	if err:=check(ctx);err!=nil{return err}
	if err:=auditPrivateDirectory(cache);err!=nil{return errors.New("remote source cache unavailable")}
	// No URL path, token or server response in diagnostics.
	answer,err:=c.prompt("OFFER fetch one explicitly entered HTTPS file into private temporary storage and send to the selected paired device? Enter yes:")
	if err!=nil{return err}
	if answer!="yes"{return errors.New("remote source declined")}
	if err:=check(ctx);err!=nil{return err}
	client,closeHTTP:=remoteHTTPClient()
	defer closeHTTP()
	fmt.Println("REMOTE SOURCE fetching and verifying selected file")
	s,cleanup,err:=materializeRemote(ctx,client,u,leaf,func(size int64)(*os.File,func(),error){return createRemoteCache(cache,size)})
	if err!=nil{return err}
	defer cleanup()
	if err:=check(ctx);err!=nil{return err}
	link,err:=openBatchSender(ctx,b,addr,id,pin,quic);if err!=nil{return err}
	defer link.close()
	if err:=batchSend(ctx,link,s,sharecore.Files,pin,limit,check);err!=nil{return err}
	fmt.Println("COMPLETED batch session")
	return nil
}
