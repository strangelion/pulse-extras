package main

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"sort"
	"sync"
)

const ownerServiceLimit=4
const ownerLaneLimit=32
var errOwnerBusy=errors.New("service owner resource budget exhausted")

type ownerJob struct{
	grant serviceGrant
	cancel context.CancelFunc
	done chan struct{}
}
type ownerStatus struct{
	Name string `json:"name"`
	Kind string `json:"kind"`
	Channels int `json:"channels"`
	State string `json:"state"`
}
type serviceOwner struct{
	ctx context.Context
	store string
	mu sync.Mutex
	jobs map[string]*ownerJob
	lanes int
	closed bool
}
func newServiceOwner(ctx context.Context,store string)*serviceOwner{
	return &serviceOwner{ctx:ctx,store:store,jobs:make(map[string]*ownerJob)}
}
func newServiceToken()(string,[32]byte,error){
	var key [32]byte
	if _,err:=rand.Read(key[:]);err!=nil{return "",[32]byte{},err}
	token:=hex.EncodeToString(key[:]);clear(key[:])
	return token,sha256.Sum256([]byte(token)),nil
}
func(o *serviceOwner) reserve(g serviceGrant,work func(context.Context)error)error{
	o.mu.Lock()
	if o.closed||o.ctx.Err()!=nil||o.jobs[g.Name]!=nil||len(o.jobs)>=ownerServiceLimit||g.Channels<1||g.Channels>ownerLaneLimit-o.lanes{
		o.mu.Unlock();return errOwnerBusy
	}
	dirs:=0
	for _,j:=range o.jobs{
		if j.grant.Kind=="directory"{dirs++}
		if (g.Kind=="web"&&j.grant.Kind=="web")||(grantClipboard(g.Kind)&&grantClipboard(j.grant.Kind)){
			o.mu.Unlock();return errOwnerBusy
		}
		if grantReceiver(g.Kind)&&grantReceiver(j.grant.Kind)&&g.Port==j.grant.Port&&g.Bind==j.grant.Bind{
			o.mu.Unlock();return errOwnerBusy
		}
	}
	if g.Kind=="directory"&&dirs>=2{o.mu.Unlock();return errOwnerBusy}
	ctx,cancel:=context.WithCancel(o.ctx)
	j:=&ownerJob{grant:g,cancel:cancel,done:make(chan struct{})}
	o.jobs[g.Name]=j;o.lanes+=g.Channels
	o.mu.Unlock()
	go func(){
		defer func(){
			cancel()
			o.mu.Lock();delete(o.jobs,g.Name);o.lanes-=g.Channels;close(j.done);o.mu.Unlock()
		}()
		if err:=work(ctx);err!=nil&&ctx.Err()==nil{fmt.Printf("SERVICE %s stopped: operation refused or failed\n",g.Name)}
	}()
	return nil
}
type ownerStart struct{
	URL string `json:"url,omitempty"`
	Code string `json:"code,omitempty"`
	CodeSeconds int `json:"code_seconds,omitempty"`
}
func(o *serviceOwner) start(name string)(ownerStart,error){
	g,digest,err:=loadServiceGrant(o.store,name);if err!=nil{return ownerStart{},err}
	id,err:=loadStoredIdentity(o.store);if err!=nil||id.pin!=g.Local{return ownerStart{},errServiceGrant}
	check:=func(ctx context.Context)error{return checkServiceRecord(ctx,o.store,g,digest,id)}
	if err:=check(o.ctx);err!=nil{return ownerStart{},err}
	if g.Kind=="web"{
		w,code,err:=newWebCodeSession(g,check);if err!=nil{return ownerStart{},err}
		w.owner=o
		l,err:=net.Listen("tcp4","127.0.0.1:0");if err!=nil{return ownerStart{},err}
		err=o.reserve(g,func(ctx context.Context)error{return w.run(ctx,l)})
		if err!=nil{l.Close();return ownerStart{},err}
		return ownerStart{URL:"http://"+l.Addr().String()+"/",Code:code,CodeSeconds:int(webCodeLifetime.Seconds())},nil
	}
	b,err:=bindLocalMode(g.Bind,g.Routed);if err!=nil{return ownerStart{},err}
	var addr netip.AddrPort
	if grantReceiver(g.Kind){if err:=b.setAllowedSource(g.AllowedSource);err!=nil{return ownerStart{},err}}else{addr,err=b.peer(g.Endpoint);if err!=nil{return ownerStart{},err}}
	var paths []string
	for _,r:=range g.Roots{paths=append(paths,r.Path)}
	err=o.reserve(g,func(ctx context.Context)error{
		if g.Kind=="directory"{return runDirectoryService(ctx,b,g.Port,id,g.Peer,g.QUIC,g.Channels,paths,check)}
		duplex:=g.Kind=="clipboard-duplex-connect"||g.Kind=="clipboard-duplex-listen"
		return runClipboardService(ctx,b,addr,g.Port,id,g.Peer,g.Clipboard,g.QUIC,grantReceiver(g.Kind),duplex,check)
	})
	return ownerStart{},err
}
func(o *serviceOwner) stop(name string)error{
	o.mu.Lock();defer o.mu.Unlock()
	j:=o.jobs[name];if j==nil{return errServiceGrant}
	j.cancel();return nil
}
func(o *serviceOwner) status()([]ownerStatus,int){
	o.mu.Lock();defer o.mu.Unlock()
	s:=make([]ownerStatus,0,len(o.jobs))
	for _,j:=range o.jobs{s=append(s,ownerStatus{j.grant.Name,j.grant.Kind,j.grant.Channels,"active or draining"})}
	sort.Slice(s,func(i,j int)bool{return s[i].Name<s[j].Name})
	return s,o.lanes
}
func(o *serviceOwner) close(){
	o.mu.Lock();o.closed=true
	jobs:=make([]*ownerJob,0,len(o.jobs))
	for _,j:=range o.jobs{j.cancel();jobs=append(jobs,j)}
	o.mu.Unlock()
	for _,j:=range jobs{<-j.done}
}
