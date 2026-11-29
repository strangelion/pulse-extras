package main

import (
	"context"
	"encoding/json"
	"sync"
	"crypto/sha256"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

func TestServiceOwnerReservationsAndDrain(t *testing.T){
	ctx,cancel:=context.WithCancel(context.Background());defer cancel()
	o:=newServiceOwner(ctx,"");defer o.close()
	drain:=make(chan struct{});started:=make(chan struct{})
	work:=func(ctx context.Context)error{close(started);<-ctx.Done();<-drain;return ctx.Err()}
	g:=serviceGrant{Name:"dir",Kind:"directory",Bind:"127.0.0.1",Port:3333,Channels:31}
	if err:=o.reserve(g,work);err!=nil{t.Fatal(err)}
	defer close(drain)
	<-started
	if err:=o.reserve(serviceGrant{Name:"web",Kind:"web",Channels:2},func(context.Context)error{return nil});err==nil{t.Fatal("aggregate budget exceeded")}
	if err:=o.reserve(g,func(context.Context)error{return nil});err==nil{t.Fatal("duplicate admitted")}
	if err:=o.stop("dir");err!=nil{t.Fatal(err)}
	if _,lanes:=o.status();lanes!=31{t.Fatal("released before drain")}
	if err:=o.reserve(serviceGrant{Name:"web",Kind:"web",Channels:1},func(context.Context)error{return nil});err!=nil{t.Fatal(err)}
}
func TestServiceGrantScope(t *testing.T){
	now:=time.Now()
	g:=serviceGrant{Version:1,Name:"web",Kind:"web",Local:[32]byte{1},Expires:now.Add(time.Hour).Unix(),Channels:2,Roots:[]serviceRoot{{Path:mustAbsoluteTestPath(t),ID:"fake"}}}
	if err:=g.validate(now);err!=nil{t.Fatal(err)}
	for _,change:=range []func(*serviceGrant){
		func(v *serviceGrant){v.Expires=now.Unix()},
		func(v *serviceGrant){v.Peer=[32]byte{1}},
		func(v *serviceGrant){v.Channels=3},
		func(v *serviceGrant){v.Name="../bad"},
		func(v *serviceGrant){v.Clipboard="text"},
	}{v:=g;change(&v);if v.validate(now)==nil{t.Fatal("invalid grant accepted")}}
}
func mustAbsoluteTestPath(t *testing.T)string{return t.TempDir()}
func TestWebAuthorizationAndStaticAssets(t *testing.T){
	token:=strings.Repeat("ab",32);hash:=sha256.Sum256([]byte(token))
	w:=newWebSession(serviceGrant{Channels:1,Expires:time.Now().Add(time.Hour).Unix()},hash,func(ctx context.Context)error{return ctx.Err()})
	h:=w.handler("127.0.0.1:1234")
	for _,tc:=range []struct{path,host,origin,token string;code int}{
		{"/","127.0.0.1:1234","","",200},
		{"/style.css","127.0.0.1:1234","","",200},
		{"/app.js","127.0.0.1:1234","","",200},
		{"/api/files","127.0.0.1:1234","","",403},
		{"/api/files","127.0.0.1:1234","","wrong",403},
		{"/api/files","evil.test","",""+token,403},
		{"/api/files","127.0.0.1:1234","https://evil.test",token,403},
		{"/api/files?token=secret","127.0.0.1:1234","",token,403},
		{"/api/files","127.0.0.1:1234","",token,200},
		{"/status","127.0.0.1:1234","",token,404},
	}{
		r:=httptest.NewRequest("GET",tc.path,nil);r.Host=tc.host
		if tc.origin!=""{r.Header.Set("Origin",tc.origin)}
		if tc.token!=""{r.Header.Set("Authorization","Bearer "+tc.token)}
		rw:=httptest.NewRecorder();h.ServeHTTP(rw,r)
		if rw.Code!=tc.code{t.Fatalf("%s: got %d, want %d",tc.path,rw.Code,tc.code)}
		if rw.Header().Get("Content-Security-Policy")==""||rw.Header().Get("Cache-Control")!="no-store"{t.Fatal("missing security headers")}
	}
	r:=httptest.NewRequest("POST","/api/upload",strings.NewReader("data"));r.Host="127.0.0.1:1234";r.Header.Set("Authorization","Bearer "+token);r.Header.Set("Content-Type","application/octet-stream");rw:=httptest.NewRecorder();h.ServeHTTP(rw,r)
	if rw.Code!=409{t.Fatal("upload without inbox admitted")}
}
func TestLocalServiceShutdownWithSaturatedListener(t *testing.T){
	ctx,cancel:=context.WithCancel(context.Background());defer cancel()
	l,err:=net.Listen("tcp4","127.0.0.1:0");if err!=nil{t.Fatal(err)}
	done:=make(chan error,1)
	go func(){done<-serveLocal(ctx,l,http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){<-r.Context().Done()}))}()
	var conns []net.Conn
	defer func(){for _,c:=range conns{c.Close()}}()
	for i:=0;i<12;i++{
		c,err:=net.DialTimeout("tcp4",l.Addr().String(),time.Second);if err!=nil{t.Fatal(err)};conns=append(conns,c)
	}
	cancel()
	select{case err:=<-done:if err!=nil{t.Fatal(err)};case <-time.After(3*time.Second):t.Fatal("listener shutdown blocked")}
}

func TestWebOneTimeCode(t *testing.T){
	g:=serviceGrant{Channels:1,Expires:time.Now().Add(time.Hour).Unix()}
	check:=func(ctx context.Context)error{return ctx.Err()}
	w,code,err:=newWebCodeSession(g,check);if err!=nil||len(code)!=8{t.Fatal("code generation failed",err)}
	h:=w.handler("127.0.0.1:1234")
	redeem:=func(code,origin string)*httptest.ResponseRecorder{
		body,_:=json.Marshal(map[string]string{"code":code})
		r:=httptest.NewRequest("POST","/api/session",strings.NewReader(string(body)));r.Host="127.0.0.1:1234";r.Header.Set("Origin",origin);r.Header.Set("Content-Type","application/json")
		rw:=httptest.NewRecorder();h.ServeHTTP(rw,r);return rw
	}
	if r:=redeem(code,"http://evil.test");r.Code!=403{t.Fatal("wrong origin admitted")}
	if w.codeAttempts!=0{t.Fatal("wrong origin consumed attempts")}
	r:=redeem(code,"http://127.0.0.1:1234");if r.Code!=200{t.Fatal("valid code rejected",r.Code)}
	var result map[string]string
	if json.Unmarshal(r.Body.Bytes(),&result)!=nil||len(result["token"])!=64{t.Fatal("no session token")}
	req:=httptest.NewRequest("GET","/api/files",nil);req.Host="127.0.0.1:1234";req.Header.Set("Authorization","Bearer "+result["token"])
	rw:=httptest.NewRecorder();h.ServeHTTP(rw,req);if rw.Code!=200{t.Fatal("issued token refused")}
	if r:=redeem(code,"http://127.0.0.1:1234");r.Code!=403{t.Fatal("code replay admitted")}
	w,code,err=newWebCodeSession(g,check);if err!=nil{t.Fatal(err)}
	for i:=0;i<webCodeAttempts;i++{if _,err:=w.redeem("invalid",time.Now());err==nil{t.Fatal("wrong code admitted")}}
	if _,err:=w.redeem(code,time.Now());err==nil{t.Fatal("exhausted code admitted")}
	w,code,err=newWebCodeSession(g,check);if err!=nil{t.Fatal(err)}
	if _,err:=w.redeem(code,w.codeUntil);err==nil{t.Fatal("expired code admitted")}
	w,code,err=newWebCodeSession(g,check);if err!=nil{t.Fatal(err)}
	var wg sync.WaitGroup
	success:=make(chan bool,16)
	for i:=0;i<16;i++{wg.Add(1);go func(){defer wg.Done();_,err:=w.redeem(code,time.Now());success<-err==nil}()}
	wg.Wait();close(success);n:=0;for ok:=range success{if ok{n++}}
	if n!=1{t.Fatal("concurrent redemption count",n)}
}

func TestWebQueueGrantBinding(t *testing.T){
	id:="00000000000000000001-0123456789abcdef01234567"
	other:="00000000000000000002-0123456789abcdef01234567"
	q:=serviceQueue{id,[32]byte{3}}
	now:=time.Now()
	g:=serviceGrant{Version:1,Name:"web",Kind:"web",Local:[32]byte{1},Expires:now.Add(time.Hour).Unix(),Channels:1,Queue:[]serviceQueue{q}}
	if err:=g.validate(now);err!=nil{t.Fatal("queue-only grant rejected",err)}
	w:=newWebSession(g,[32]byte{1},func(ctx context.Context)error{return ctx.Err()})
	if _,ok:=w.approvedQueue(other);ok{t.Fatal("arbitrary valid queue ID admitted")}
	if err:=w.queueStart(context.Background(),other);err==nil{t.Fatal("unapproved start")}
	if err:=w.queueStop(other);err==nil{t.Fatal("unapproved stop")}
	if !validOwnerControlName("queue-"+id,true)||validOwnerControlName("queue-"+id,false){t.Fatal("internal owner job name admitted for start")}
	dup:=g;dup.Queue=[]serviceQueue{q,q};if dup.validate(now)==nil{t.Fatal("duplicate queue permission")}
	bad:=g;bad.Queue=[]serviceQueue{{ID:id}};if bad.validate(now)==nil{t.Fatal("missing queue digest")}
	if runtime.GOOS!="windows"{return}
	store:=filepath.Join(t.TempDir(),"private")
	if err:=createPrivateDirectory(store);err!=nil{t.Fatal(err)}
	pin:=[32]byte{2}
	if err:=addPeer(store,"peer",pin);err!=nil{t.Fatal(err)}
	root,err:=queueRoot(store);if err!=nil{t.Fatal(err)}
	dir:=filepath.Join(root,id)
	if err:=createPrivateDirectory(dir);err!=nil{t.Fatal(err)}
	j:=queuedBatch{Version:1,ID:id,Bind:"127.0.0.1",Endpoint:"127.0.0.1:45843",Label:"peer",Sources:filepath.Join(store,"synthetic"),Channels:3,Local:g.Local,Peer:pin,Manifest:[32]byte{4}}
	data,err:=json.Marshal(j);if err!=nil{t.Fatal(err)}
	path:=filepath.Join(dir,"job.json")
	if err:=createStoreFile(path,data);err!=nil{t.Fatal(err)}
	approved,err:=captureServiceQueue(root,store,id,g.Local);if err!=nil{t.Fatal(err)}
	if got,err:=readServiceQueue(root,store,approved,g.Local);err!=nil||got!=j{t.Fatal("approved record rejected",err)}
	j.Endpoint="127.0.0.1:45999";changed,err:=json.Marshal(j);if err!=nil{t.Fatal(err)}
	if err:=os.WriteFile(path,changed,0600);err!=nil{t.Fatal(err)}
	if _,err:=readServiceQueue(root,store,approved,g.Local);err==nil{t.Fatal("changed queue record admitted")}
	if err:=os.WriteFile(path,data,0600);err!=nil{t.Fatal(err)}
	if err:=markQueue(dir,"started");err!=nil{t.Fatal(err)}
	if _,err:=captureServiceQueue(root,store,id,g.Local);err==nil{t.Fatal("uncertain job granted for replay")}
	if err:=revokePeer(store,"peer");err!=nil{t.Fatal(err)}
	if _,err:=readServiceQueue(root,store,approved,g.Local);err==nil{t.Fatal("revoked queue peer admitted")}
}
