package main

import (
	"context"
	"errors"
	"io"
	"net/http"
	"net/url"
	"os"
	"strings"
	"time"

	"pulse-extras/share-lan/sharecore"
)

const webDAVTreeDepth = 8
const webDAVTreeEntries = 128

var errWebDAVTreeBudget = errors.New("WebDAV folder exceeds snapshot budget")

func webDAVChildURL(parent *url.URL,e webDAVEntry)(*url.URL,error){
	if parent==nil||!strings.HasSuffix(parent.Path,"/")||!validName(e.Name)||strings.Contains(e.Name,"~"){return nil,errWebDAVResponse}
	next:=*parent
	escaped:=strings.ReplaceAll(url.PathEscape(e.Name),"@","%40")
	next.Path=parent.Path+e.Name
	next.RawPath=parent.EscapedPath()+escaped
	if e.Directory{next.Path+="/";next.RawPath+="/"}
	if e.Directory{if _,_,err:=webDAVCollection(next.String());err!=nil{return nil,err}}else{if _,_,err:=remoteFileURL(next.String());err!=nil{return nil,err}}
	return &next,nil
}

// Snapshot one explicitly selected collection, with independent aggregate
// bounds. All child locations are constructed locally from admitted names;
// no server-provided URI is ever followed. The original root/account consent
// authorizes only descendants of this collection during this one task.
func materializeWebDAVTree(ctx context.Context,client *http.Client,root *url.URL,leaf string,auth *remoteBasic,create remoteCacheFactory)(batchSource,func(),error){
	if root==nil||!validName(leaf)||strings.Contains(leaf,"~"){return batchSource{},nil,errWebDAVResponse}
	ctx,cancel:=context.WithTimeout(ctx,30*time.Minute);defer cancel()
	var manifest sharecore.Manifest
	var sources []batchSource
	var cleanups []func()
	cleanup:=func(){for i:=len(cleanups)-1;i>=0;i--{cleanups[i]()};cleanups=nil}
	ok:=false
	defer func(){if !ok{cleanup()}}()
	var total uint64
	add:=func(entry sharecore.Entry,source batchSource)error{
		if len(manifest.Entries)>=webDAVTreeEntries||len(entry.Path)>sharecore.MaxPath{return errWebDAVTreeBudget}
		manifest.Entries=append(manifest.Entries,entry);sources=append(sources,source)
		return nil
	}
	var visit func(*url.URL,string,int)error
	visit=func(u *url.URL,relative string,depth int)error{
		if err:=ctx.Err();err!=nil{return err}
		if depth>webDAVTreeDepth{return errWebDAVTreeBudget}
		if err:=add(sharecore.Entry{Path:relative,Directory:true},batchSource{});err!=nil{return err}
		children,err:=fetchWebDAV(ctx,client,u,auth);if err!=nil{return err}
		if len(children)>webDAVTreeEntries-len(manifest.Entries){return errWebDAVTreeBudget}
		for _,e:=range children{
			if err:=ctx.Err();err!=nil{return err}
			child,err:=webDAVChildURL(u,e);if err!=nil{return err}
			name:=relative+"/"+e.Name
			if len(name)>sharecore.MaxPath||len(manifest.Entries)>=webDAVTreeEntries{return errWebDAVTreeBudget}
			if e.Directory{
				if err:=visit(child,name,depth+1);err!=nil{return err};continue
			}
			if depth>=webDAVTreeDepth{return errWebDAVTreeBudget}
			source,closeFile,err:=materializeRemoteAuth(ctx,client,child,e.Name,func(size int64)(*os.File,func(),error){
				if size<0||uint64(size)>uint64(remoteCacheLimit)-total{return nil,nil,errWebDAVTreeBudget}
				return create(size)
			},auth)
			if err!=nil{return err}
			cleanups=append(cleanups,closeFile)
			entry:=source.m.Entries[0];entry.Path=name;total+=entry.Size
			if err:=add(entry,source);err!=nil{return err}
		}
		return nil
	}
	if err:=visit(root,leaf,1);err!=nil{return batchSource{},nil,err}
	if err:=manifest.Validate();err!=nil{return batchSource{},nil,errWebDAVResponse}
	ok=true
	return batchSource{manifest,func(ctx context.Context,i uint32)(io.ReaderAt,io.Closer,error){
		if uint64(i)>=uint64(len(sources))||manifest.Entries[i].Directory{return nil,nil,errors.New("invalid remote tree file index")}
		return sources[i].open(ctx,0)
	}},cleanup,nil
}
