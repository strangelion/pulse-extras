package main

import (
	"context"
	"crypto/sha256"
	"path/filepath"
	"strings"
)

type serviceQueue struct {
	ID string `json:"id"`
	Digest [32]byte `json:"digest"`
}
type webQueueStatus struct{
	ID string `json:"id"`
	State string `json:"state"`
	Peer string `json:"peer,omitempty"`
}
func validOwnerControlName(name string,stop bool)bool{
	return validGrantName(name)||(stop&&strings.HasPrefix(name,"queue-")&&validQueueID(strings.TrimPrefix(name,"queue-")))
}
func readServiceQueue(root,store string,q serviceQueue,local [32]byte)(queuedBatch,error){
	if !validQueueID(q.ID)||auditPrivateDirectory(root)!=nil{return queuedBatch{},errServiceGrant}
	dir:=filepath.Join(root,q.ID)
	if auditPrivateDirectory(dir)!=nil{return queuedBatch{},errServiceGrant}
	data,err:=readStoreFile(filepath.Join(dir,"job.json"),queueRecordLimit)
	if err!=nil||sha256.Sum256(data)!=q.Digest{return queuedBatch{},errServiceGrant}
	j,err:=decodeQueuedBatch(data,q.ID)
	if err!=nil||j.Local!=local{return queuedBatch{},errServiceGrant}
	pin,err:=loadPeer(store,j.Label);if err!=nil||pin!=j.Peer{return queuedBatch{},errServiceGrant}
	return j,nil
}
func captureServiceQueue(root,store,id string,local [32]byte)(serviceQueue,error){
	if !validQueueID(id){return serviceQueue{},errServiceGrant}
	dir:=filepath.Join(root,id)
	if auditPrivateDirectory(dir)!=nil{return serviceQueue{},errServiceGrant}
	data,err:=readStoreFile(filepath.Join(dir,"job.json"),queueRecordLimit);if err!=nil{return serviceQueue{},err}
	q:=serviceQueue{id,sha256.Sum256(data)}
	if _,err:=readServiceQueue(root,store,q,local);err!=nil{return serviceQueue{},err}
	state,err:=queueState(dir);if err!=nil||state!="pending"{return serviceQueue{},errServiceGrant}
	return q,nil
}
func(w *webSession) approvedQueue(id string)(serviceQueue,bool){
	for _,q:=range w.grant.Queue{if q.ID==id{return q,true}}
	return serviceQueue{},false
}
func(w *webSession) queueList()[]webQueueStatus{
	out:=make([]webQueueStatus,0,len(w.grant.Queue))
	if w.owner==nil||len(w.grant.Queue)==0{return out}
	root,err:=queueRoot(w.owner.store)
	for _,q:=range w.grant.Queue{
		s:=webQueueStatus{ID:q.ID,State:"unavailable"}
		if err==nil{
			if j,e:=readServiceQueue(root,w.owner.store,q,w.grant.Local);e==nil{
				s.Peer=j.Label
				if state,e:=queueState(filepath.Join(root,q.ID));e==nil{s.State=state}
			}
		}
		w.owner.mu.Lock();_,active:=w.owner.jobs["queue-"+q.ID];w.owner.mu.Unlock()
		if active{s.State="active"}
		out=append(out,s)
	}
	return out
}
func(w *webSession) queueStart(requestCtx context.Context,id string)error{
	q,ok:=w.approvedQueue(id);if !ok||w.owner==nil||w.serviceCtx==nil||w.serviceCtx.Err()!=nil{return errServiceGrant}
	if err:=w.check(requestCtx);err!=nil{return err}
	root,err:=queueRoot(w.owner.store);if err!=nil{return err}
	j,err:=readServiceQueue(root,w.owner.store,q,w.grant.Local);if err!=nil{return err}
	state,err:=queueState(filepath.Join(root,id));if err!=nil||state!="pending"{return errServiceGrant}
	lanes,_,err:=batchChannelLimit(j.Channels);if err!=nil{return err}
	return w.owner.reserve(serviceGrant{Name:"queue-"+id,Kind:"queue",Channels:lanes},func(ctx context.Context)error{
		ctx,cancel:=context.WithCancel(ctx);defer cancel()
		stop:=context.AfterFunc(w.serviceCtx,cancel);defer stop()
		check:=func(ctx context.Context)error{
			if err:=w.check(ctx);err!=nil{return err}
			_,err:=readServiceQueue(root,w.owner.store,q,w.grant.Local);return err
		}
		ctx,stopGrant:=watchServiceGrant(ctx,check);defer stopGrant()
		if err:=check(ctx);err!=nil{return err}
		state,err:=queueState(filepath.Join(root,id));if err!=nil||state!="pending"{return errServiceGrant}
		return runQueuedBatchChecked(ctx,root,w.owner.store,j,check)
	})
}
func(w *webSession) queueStop(id string)error{
	if _,ok:=w.approvedQueue(id);!ok||w.owner==nil{return errServiceGrant}
	return w.owner.stop("queue-"+id)
}
func(w *webSession) drainQueue(){
	if w.owner==nil{return}
	jobs:=make([]*ownerJob,0,len(w.grant.Queue))
	w.owner.mu.Lock()
	for _,q:=range w.grant.Queue{if j:=w.owner.jobs["queue-"+q.ID];j!=nil{j.cancel();jobs=append(jobs,j)}}
	w.owner.mu.Unlock()
	for _,j:=range jobs{<-j.done}
}
