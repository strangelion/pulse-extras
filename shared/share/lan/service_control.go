package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"runtime"
	"strings"
	"sync"
	"time"
)

func serviceHeaders(w http.ResponseWriter){
	w.Header().Set("Cache-Control","no-store")
	w.Header().Set("X-Content-Type-Options","nosniff")
	w.Header().Set("Referrer-Policy","no-referrer")
	w.Header().Set("X-Frame-Options","DENY")
	w.Header().Set("Content-Security-Policy","default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")
}
func serviceRequestOK(r *http.Request,host string)bool{
	if r.Host!=host||r.URL.RawQuery!=""||r.URL.ForceQuery||r.URL.IsAbs(){return false}
	if origin:=r.Header.Get("Origin");origin!=""&&origin!="http://"+host{return false}
	if site:=r.Header.Get("Sec-Fetch-Site");site=="cross-site"||site=="same-site"{return false}
	return true
}
func serviceAuthorized(r *http.Request,hash [32]byte)bool{
	s,ok:=strings.CutPrefix(r.Header.Get("Authorization"),"Bearer ")
	if !ok||len(s)!=64{return false}
	if _,err:=hex.DecodeString(s);err!=nil{return false}
	h:=sha256.Sum256([]byte(s));return subtle.ConstantTimeCompare(h[:],hash[:])==1
}
func serviceJSON(w http.ResponseWriter,v any){w.Header().Set("Content-Type","application/json");_ = json.NewEncoder(w).Encode(v)}
func serviceDecode(w http.ResponseWriter,r *http.Request,v any,limit int64)error{
	if r.Header.Get("Content-Type")!="application/json"||r.ContentLength<0||r.ContentLength>limit{return errServiceGrant}
	d:=json.NewDecoder(http.MaxBytesReader(w,r.Body,limit));d.DisallowUnknownFields()
	if d.Decode(v)!=nil||d.Decode(new(any))!=io.EOF{return errServiceGrant};return nil
}
func loopbackEndpoint(raw string)(string,error){
	a,err:=netip.ParseAddrPort(raw);if err!=nil||a.Addr()!=netip.MustParseAddr("127.0.0.1")||a.Port()==0{return "",errors.New("use numeric loopback endpoint")}
	return a.String(),nil
}
// Close active handlers and listener, then wait for all request work to exit.
// Bound admitted connections as well as application handler concurrency.
type limitedServiceListener struct{net.Listener; slots chan struct{}; done chan struct{}; once sync.Once}
func(l *limitedServiceListener)Close()error{l.once.Do(func(){close(l.done)});return l.Listener.Close()}
type limitedServiceConn struct{net.Conn; release func()}
func(c *limitedServiceConn)Close()error{err:=c.Conn.Close();c.release();return err}
func(l *limitedServiceListener)Accept()(net.Conn,error){
	select{case l.slots<-struct{}{}:case <-l.done:return nil,net.ErrClosed}
	c,err:=l.Listener.Accept();if err!=nil{<-l.slots;return nil,err}
	return &limitedServiceConn{c,onceClose(func(){<-l.slots})},nil
}
func serveLocal(ctx context.Context,l net.Listener,h http.Handler)error{
	ctx,cancel:=context.WithCancel(ctx);defer cancel()
	limited:=&limitedServiceListener{Listener:l,slots:make(chan struct{},12),done:make(chan struct{})}
	var mu sync.Mutex
	var handlers sync.WaitGroup
	closing:=false
	wrapped:=http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		mu.Lock()
		if closing||ctx.Err()!=nil{mu.Unlock();http.Error(w,"stopping",503);return}
		handlers.Add(1);mu.Unlock()
		defer handlers.Done()
		h.ServeHTTP(w,r)
	})
	s:=&http.Server{Handler:wrapped,ReadHeaderTimeout:5*time.Second,ReadTimeout:45*time.Second,WriteTimeout:45*time.Second,IdleTimeout:15*time.Second,MaxHeaderBytes:8192,BaseContext:func(net.Listener)context.Context{return ctx}}
	closeServer:=func(){
		mu.Lock();closing=true;mu.Unlock()
		cancel();_ = limited.Close();_ = s.Close()
	}
	stop:=context.AfterFunc(ctx,closeServer)
	err:=s.Serve(limited)
	stop()
	closeServer()
	// No new Add after closing; budget is held until admitted handlers exit.
	handlers.Wait()
	if errors.Is(err,http.ErrServerClosed)||errors.Is(err,net.ErrClosed){return nil};return err
}
func serviceCLI(ctx context.Context,c console,args []string)error{
	if runtime.GOOS!="windows"{return errors.New("Share owner requires Windows")}
	f:=flags("service")
	store:=f.String("store","","private device store")
	if err:=noExtra(f,args);err!=nil{return err}
	root,err:=storeRoot(*store);if err!=nil||auditPrivateDirectory(root)!=nil{return errServiceGrant}
	if _,err:=loadStoredIdentity(root);err!=nil{return err}
	answer,err:=c.prompt("OFFER start local Share service owner? No service starts until explicitly requested. Enter yes:")
	if err!=nil||answer!="yes"{return errServiceGrant}
	release,err:=acquireTransferOwner();if err!=nil{return err};defer release()
	owner:=newServiceOwner(ctx,root);defer owner.close()
	token,hash,err:=newServiceToken();if err!=nil{return err}
	l,err:=net.Listen("tcp4","127.0.0.1:0");if err!=nil{return err}
	host:=l.Addr().String()
	if isManaged(ctx){fmt.Printf("OWNERREADY %s %s\n",host,token)}else{fmt.Printf("OWNER %s\nCONTROL TOKEN %s\n",host,token)}
	h:=http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		serviceHeaders(w)
		if !serviceRequestOK(r,host)||!serviceAuthorized(r,hash){http.Error(w,"refused",403);return}
		if r.URL.Path=="/status"&&r.Method=="GET"{jobs,lanes:=owner.status();serviceJSON(w,struct{Jobs []ownerStatus `json:"jobs"`; Lanes int `json:"lanes"`}{jobs,lanes});return}
		if r.Method!="POST"||(r.URL.Path!="/start"&&r.URL.Path!="/stop"){http.NotFound(w,r);return}
		var req struct{Name string `json:"name"`}
		if serviceDecode(w,r,&req,256)!=nil||!validOwnerControlName(req.Name,r.URL.Path=="/stop"){http.Error(w,"invalid request",400);return}
		if r.URL.Path=="/stop"{if owner.stop(req.Name)!=nil{http.Error(w,"not active",409);return};serviceJSON(w,map[string]bool{"stopping":true});return}
		result,err:=owner.start(req.Name);if err!=nil{http.Error(w,"grant or resource admission refused",409);return}
		serviceJSON(w,result)
	})
	return serveLocal(ctx,l,h)
}
func serviceControlCLI(ctx context.Context,c console,args []string)error{
	if runtime.GOOS!="windows"{return errServiceGrant}
	f:=flags("service-control")
	endpoint:=f.String("owner","","numeric loopback owner address")
	action:=f.String("action","status","status, start or stop")
	name:=f.String("name","","local grant name")
	if err:=noExtra(f,args);err!=nil{return err}
	host,err:=loopbackEndpoint(*endpoint);if err!=nil{return err}
	if *action!="status"&&*action!="start"&&*action!="stop"{return errServiceGrant}
	if *action!="status"&&!validOwnerControlName(*name,*action=="stop"){return errServiceGrant}
	prompt:="Enter local owner control token (not the browser token):"
	if isManaged(ctx){
		if *action!="status"{answer,err:=c.prompt("OFFER explicitly "+*action+" the named local service? Enter yes:");if err!=nil||answer!="yes"{return errServiceGrant}}
		prompt="OWNERINPUT"
	}
	token,err:=c.prompt(prompt);if err!=nil||len(token)!=64{return errServiceGrant}
	if _,err:=hex.DecodeString(token);err!=nil{return errServiceGrant}
	method:="GET";var body io.Reader
	if *action!="status"{method="POST";b,_:=json.Marshal(map[string]string{"name":*name});body=bytes.NewReader(b)}
	req,err:=http.NewRequestWithContext(ctx,method,"http://"+host+"/"+*action,body);if err!=nil{return err}
	req.Header.Set("Authorization","Bearer "+token);req.Header.Set("Content-Type","application/json")
	client:=&http.Client{Transport:&http.Transport{Proxy:nil},Timeout:10*time.Second,CheckRedirect:func(*http.Request,[]*http.Request)error{return http.ErrUseLastResponse}}
	defer client.CloseIdleConnections()
	resp,err:=client.Do(req);req.Header.Del("Authorization");if err!=nil{return err};defer resp.Body.Close()
	if resp.StatusCode!=200{return errServiceGrant}
	data,err:=io.ReadAll(io.LimitReader(resp.Body,2801));if err!=nil||len(data)>2800{return errServiceGrant}
	fmt.Println(string(data));return nil
}
