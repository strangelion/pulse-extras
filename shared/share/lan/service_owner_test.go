package main

import (
	"context"
	"crypto/sha256"
	"net"
	"net/http"
	"net/http/httptest"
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
