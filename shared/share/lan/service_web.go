package main

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"embed"
	"errors"
	"fmt"
	"io"
	"math/big"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
)

//go:embed webui/index.html webui/style.css webui/app.js
var webAssets embed.FS

const webFileLimit=32*1024*1024
const webUploadLimit=256*1024*1024
const webEntriesLimit=256
const webDepthLimit=8

type webSession struct{
	grant serviceGrant
	owner *serviceOwner
	serviceCtx context.Context
	hash [32]byte
	codeHash [32]byte
	codeUntil time.Time
	codeAttempts int
	check batchCheck
	slots chan struct{}
	mu sync.Mutex
	uploaded int64
	uploadCount int
}
func newWebSession(g serviceGrant,hash [32]byte,check batchCheck)*webSession{
	return &webSession{grant:g,hash:hash,check:check,slots:make(chan struct{},g.Channels)}
}
// A short code is only an enrollment credential, not an API bearer.
// One globally counted window per service, including simultaneous requests.
const webCodeLifetime=2*time.Minute
const webCodeAttempts=5
func newWebCodeSession(g serviceGrant,check batchCheck)(*webSession,string,error){
	n,err:=rand.Int(rand.Reader,big.NewInt(100000000));if err!=nil{return nil,"",err}
	code:=fmt.Sprintf("%08d",n.Int64())
	w:=newWebSession(g,[32]byte{},check)
	w.codeHash=sha256.Sum256([]byte(code));w.codeUntil=time.Now().Add(webCodeLifetime)
	return w,code,nil
}
func(w *webSession) redeem(code string,now time.Time)(string,error){
	w.mu.Lock();defer w.mu.Unlock()
	if w.codeHash==([32]byte{})||!now.Before(w.codeUntil)||w.codeAttempts>=webCodeAttempts{return "",errServiceGrant}
	w.codeAttempts++
	h:=sha256.Sum256([]byte(code))
	valid:=len(code)==8
	for _,c:=range code{if c<'0'||c>'9'{valid=false}}
	if !valid||subtle.ConstantTimeCompare(h[:],w.codeHash[:])!=1{
		if w.codeAttempts>=webCodeAttempts{clear(w.codeHash[:])}
		return "",errServiceGrant
	}
	clear(w.codeHash[:])
	token,hash,err:=newServiceToken();if err!=nil{return "",err}
	w.hash=hash
	return token,nil
}
func(w *webSession) authorized(r *http.Request)bool{
	w.mu.Lock();hash:=w.hash;w.mu.Unlock()
	return hash!=([32]byte{})&&serviceAuthorized(r,hash)
}
type webEntry struct{
	ID string `json:"id"`
	Name string `json:"name"`
	Directory bool `json:"directory"`
	Size int64 `json:"size"`
	Download bool `json:"download"`
	path string
	info os.FileInfo
}
func webEntryID(root int,relative string)string{return fmt.Sprintf("%x",sha256.Sum256([]byte(fmt.Sprintf("%d:%s",root,relative))))}
func(w *webSession) catalog(ctx context.Context)([]webEntry,error){
	out:=make([]webEntry,0)
	for i,root:=range w.grant.Roots{
		var walk func(string,string,int)error
		walk=func(path,relative string,depth int)error{
			if err:=ctx.Err();err!=nil{return err}
			if depth>webDepthLimit||len(out)>=webEntriesLimit||len(relative)>1024{return errors.New("web directory budget exceeded")}
			if err:=auditFixedSource(path);err!=nil{return err}
			info,err:=os.Lstat(path);if err!=nil{return err}
			if !info.IsDir()&&!info.Mode().IsRegular(){return errServiceGrant}
			out=append(out,webEntry{webEntryID(i,relative),relative,info.IsDir(),info.Size(),!info.IsDir()&&info.Size()>=0&&info.Size()<=webFileLimit,path,info})
			if !info.IsDir(){return nil}
			f,err:=os.Open(path);if err!=nil{return err}
			opened,err:=f.Stat();if err!=nil||!os.SameFile(opened,info){f.Close();return errServiceGrant}
			children,err:=f.ReadDir(webEntriesLimit+1);_ = f.Close()
			if err!=nil&&err!=io.EOF{return err}
			if len(children)>webEntriesLimit-len(out){return errors.New("web directory budget exceeded")}
			sort.Slice(children,func(i,j int)bool{return children[i].Name()<children[j].Name()})
			for _,child:=range children{
				if !validName(child.Name())||strings.Contains(child.Name(),"~"){return errServiceGrant}
				if err:=walk(filepath.Join(path,child.Name()),relative+"/"+child.Name(),depth+1);err!=nil{return err}
			}
			return nil
		}
		if err:=w.check(ctx);err!=nil{return nil,err}
		if err:=walk(root.Path,filepath.Base(root.Path),1);err!=nil{return nil,err}
	}
	if err:=w.check(ctx);err!=nil{return nil,err}
	return out,nil
}
func(w *webSession) download(ctx context.Context,rw http.ResponseWriter,id string)error{
	entries,err:=w.catalog(ctx);if err!=nil{return err}
	for _,e:=range entries{
		if e.ID!=id||!e.Download{continue}
		if err:=auditFixedSource(e.path);err!=nil{return err}
		f,err:=os.Open(e.path);if err!=nil{return err};defer f.Close()
		info,err:=f.Stat();if err!=nil||!os.SameFile(info,e.info)||!info.Mode().IsRegular()||info.Size()!=e.Size{return errServiceGrant}
		data,err:=io.ReadAll(io.LimitReader(f,webFileLimit+1));if err!=nil||int64(len(data))!=e.Size||len(data)>webFileLimit{return errServiceGrant};defer clear(data)
		after,err:=f.Stat();if err!=nil||!os.SameFile(info,after)||after.Size()!=info.Size()||!after.ModTime().Equal(info.ModTime()){return errServiceGrant}
		if err:=w.check(ctx);err!=nil{return err}
		rw.Header().Set("Content-Type","application/octet-stream")
		rw.Header().Set("Content-Disposition","attachment; filename=\"download\"")
		rw.Header().Set("Content-Length",fmt.Sprint(len(data)))
		rw.Header().Set("X-Share-SHA256",fmt.Sprintf("%x",sha256.Sum256(data)))
		for len(data)>0{
			if err:=ctx.Err();err!=nil{return nil}
			n:=min(len(data),256*1024)
			if _,err:=rw.Write(data[:n]);err!=nil{return nil};data=data[n:]
		}
		return nil
	}
	return errServiceGrant
}
type checkedWebReader struct{ctx context.Context;r io.Reader}
func(r checkedWebReader)Read(b []byte)(int,error){if err:=r.ctx.Err();err!=nil{return 0,err};return r.r.Read(b)}
func(w *webSession) upload(rw http.ResponseWriter,r *http.Request)error{
	if w.grant.Inbox==nil||r.ContentLength<0||r.ContentLength>webFileLimit||r.Header.Get("Content-Type")!="application/octet-stream"{return errServiceGrant}
	name,err:=url.PathUnescape(r.Header.Get("X-Share-Name"));if err!=nil||!validName(name)||strings.Contains(name,"~"){return errServiceGrant}
	expected,err:=hex.DecodeString(r.Header.Get("X-Share-SHA256"));if err!=nil||len(expected)!=32{return errServiceGrant}
	w.mu.Lock()
	if w.uploadCount>=128||r.ContentLength>webUploadLimit-w.uploaded{w.mu.Unlock();return errOwnerBusy}
	// A failed attempt still consumes its session byte budget.
	w.uploaded+=r.ContentLength;w.uploadCount++
	w.mu.Unlock()
	ctx:=r.Context()
	if err:=w.check(ctx);err!=nil{return err}
	root:=w.grant.Inbox.Path
	f,err:=os.CreateTemp(root,".share-upload-");if err!=nil{return err}
	temp:=f.Name();defer os.Remove(temp);defer f.Close()
	hash:=sha256.New()
	n,err:=io.CopyBuffer(io.MultiWriter(f,hash),checkedWebReader{ctx,http.MaxBytesReader(rw,r.Body,webFileLimit)},make([]byte,256*1024))
	if err!=nil||n!=r.ContentLength||subtle.ConstantTimeCompare(hash.Sum(nil),expected)!=1{return errServiceGrant}
	if err:=f.Sync();err!=nil{return err}
	if err:=f.Close();err!=nil{return err}
	if err:=w.check(ctx);err!=nil{return err}
	if err:=publishServiceUpload(temp,filepath.Join(root,name));err!=nil{return err}
	serviceJSON(rw,map[string]any{"name":name,"bytes":n,"sha256":fmt.Sprintf("%x",hash.Sum(nil))})
	return nil
}
func(w *webSession) handler(host string)http.Handler{
	return http.HandlerFunc(func(rw http.ResponseWriter,r *http.Request){
		serviceHeaders(rw)
		if !serviceRequestOK(r,host){http.Error(rw,"refused",403);return}
		if r.Method=="GET"{
			assets:=map[string]string{"/":"index.html","/style.css":"style.css","/app.js":"app.js"}
			if asset,ok:=assets[r.URL.Path];ok{
				data,err:=webAssets.ReadFile("webui/"+asset);if err!=nil{http.NotFound(rw,r);return}
				mime:=map[string]string{"index.html":"text/html; charset=utf-8","style.css":"text/css; charset=utf-8","app.js":"text/javascript; charset=utf-8"}
				rw.Header().Set("Content-Type",mime[asset]);_,_=rw.Write(data);return
			}
		}
		if r.Method=="POST"&&r.URL.Path=="/api/session"{
			var req struct{Code string `json:"code"`}
			if r.Header.Get("Origin")!="http://"+host||serviceDecode(rw,r,&req,128)!=nil||w.check(r.Context())!=nil{http.Error(rw,"session unavailable",403);return}
			token,err:=w.redeem(req.Code,time.Now());if err!=nil{http.Error(rw,"session unavailable",403);return}
			serviceJSON(rw,map[string]string{"token":token});return
		}
		if !w.authorized(r)||w.check(r.Context())!=nil{http.Error(rw,"session or grant unavailable",403);return}
		select{case w.slots<-struct{}{}:defer func(){<-w.slots}();default:http.Error(rw,"busy",429);return}
		if r.Method=="GET"&&r.URL.Path=="/api/queue"{
			serviceJSON(rw,w.queueList());return
		}
		if r.Method=="POST"&&(r.URL.Path=="/api/queue/start"||r.URL.Path=="/api/queue/stop"){
			var req struct{ID string `json:"id"`}
			if serviceDecode(rw,r,&req,256)!=nil||!validQueueID(req.ID)||r.Header.Get("Origin")!="http://"+host{http.Error(rw,"invalid queue selection",400);return}
			var err error
			if r.URL.Path=="/api/queue/start"{err=w.queueStart(r.Context(),req.ID)}else{err=w.queueStop(req.ID)}
			if err!=nil{http.Error(rw,"queue operation refused",409);return}
			serviceJSON(rw,map[string]bool{"accepted":true});return
		}
		if r.Method=="GET"&&r.URL.Path=="/api/files"{
			entries,err:=w.catalog(r.Context());if err!=nil{http.Error(rw,"catalog refused",409);return}
			serviceJSON(rw,struct{Entries []webEntry `json:"entries"`; Upload bool `json:"upload"`; Limit int `json:"limit"`; Expires int64 `json:"expires"`}{entries,w.grant.Inbox!=nil,webFileLimit,w.grant.Expires});return
		}
		if r.Method=="POST"&&r.URL.Path=="/api/download"{
			var req struct{ID string `json:"id"`}
			if serviceDecode(rw,r,&req,256)!=nil||len(req.ID)!=64{http.Error(rw,"invalid selection",400);return}
			if err:=w.download(r.Context(),rw,req.ID);err!=nil{http.Error(rw,"download refused",409)};return
		}
		if r.Method=="POST"&&r.URL.Path=="/api/upload"{
			if err:=w.upload(rw,r);err!=nil{http.Error(rw,"upload refused",409)};return
		}
		http.NotFound(rw,r)
	})
}
func(w *webSession) run(ctx context.Context,l net.Listener)error{
	ctx,stop:=watchServiceGrant(ctx,w.check);defer stop()
	w.serviceCtx=ctx
	defer w.drainQueue()
	return serveLocal(ctx,l,w.handler(l.Addr().String()))
}
