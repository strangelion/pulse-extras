package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"pulse-extras/share-lan/sharecore"
)

func directoryServiceCLI(ctx context.Context,c console,b binding,port uint16,store,label,source string,quic bool,channels int)error{
	if port==0{return errors.New("directory service requires a fixed port")}
	if store==""||label==""||source==""{return errors.New("directory service requires selected directories and a saved peer")}
	roots,err:=admitDirectoryRoots(strings.Split(source,"|"));if err!=nil{return err}
	paths:=make([]string,len(roots));for i,r:=range roots{paths[i]=r.path}
	limit,_,err:=batchChannelLimit(channels);if err!=nil{return err}
	id,pin,err:=sessionIdentity(c,store,label);if err!=nil{return err}
	check:=func(ctx context.Context)error{
		if err:=batchGrant(ctx,store,label,id,pin);err!=nil{return err}
		return checkDirectoryRoots(roots)
	}
	names:=make([]string,len(roots));for i,r:=range roots{names[i]=filepath.Base(r.path)}
	// Cap prompt text independently of the root count. Paths are already
	// visible in the local selection; show all names or refuse admission.
	prompt:=fmt.Sprintf("OFFER expose read-only directories %q to saved peer %x until cancelled? Enter yes:",names,pin)
	if len(prompt)>1023{return errors.New("directory service selection labels too long")}
	answer,err:=c.prompt(prompt)
	if err!=nil{return err};if answer!="yes"{return errors.New("directory service declined")}
	return runDirectoryService(ctx,b,port,id,pin,quic,limit,paths,check)
}

func runDirectoryService(ctx context.Context,b binding,port uint16,id identity,pin [32]byte,quic bool,limit int,paths []string,check batchCheck)error{
	ctx,stop:=watchServiceGrant(ctx,check);defer stop()
	for{
		if err:=check(ctx);err!=nil{return err}
		link,err:=openBatchReceiver(ctx,b,port,id,pin,quic,func(s string){fmt.Println("LISTEN",s)})
		if err==nil{
			// Rebuild the manifest for each authenticated session, but keep
			// root identity pinned. No remote filesystem path is resolved.
			s,scanErr:=scanBatch(ctx,paths)
			if scanErr==nil{scanErr=check(ctx)}
			if scanErr!=nil{link.close();return scanErr}
			err=batchSend(ctx,link,s,sharecore.RemoteDirectory,pin,limit,check)
			link.close()
			if err==nil{fmt.Println("DIRECTORY session complete; service remains active")}
		}
		if ctx.Err()!=nil{return context.Cause(ctx)}
		if err:=check(ctx);err!=nil{return err}
		if err!=nil{fmt.Println("DIRECTORY session ended; retrying listener")}
		// Bound retries even when bind fails or an incompatible client connects.
		timer:=time.NewTimer(time.Second)
		select{case <-ctx.Done():timer.Stop();return ctx.Err();case <-timer.C:}
	}
}

const maxServiceRoots=8
type directoryRoot struct{path string; info os.FileInfo}

func admitDirectoryRoots(paths []string)([]directoryRoot,error){
	if len(paths)==0||len(paths)>maxServiceRoots{return nil,errors.New("select 1 to 8 fixed local directories")}
	roots:=make([]directoryRoot,0,len(paths))
	names:=make(map[string]bool)
	for _,p:=range paths{
		if p==""||!filepath.IsAbs(p)||strings.Contains(p,"|"){return nil,errors.New("invalid directory selection")}
		if err:=auditFixedSource(p);err!=nil{return nil,err}
		root:=filepath.Clean(p)
		info,err:=os.Lstat(root);if err!=nil||!info.IsDir()||info.Mode()&os.ModeSymlink!=0{return nil,errors.New("select an ordinary directory")}
		name:=strings.ToUpper(filepath.Base(root));if !validName(filepath.Base(root))||names[name]{return nil,errors.New("directory roots need distinct valid names")}
		for _,r:=range roots{
			if os.SameFile(r.info,info)||directoryOverlaps(r.path,root){return nil,errors.New("overlapping directory roots")}
		}
		names[name]=true;roots=append(roots,directoryRoot{root,info})
	}
	return roots,nil
}
func directoryOverlaps(a,b string)bool{
	contains:=func(parent,child string)bool{
		rel,err:=filepath.Rel(strings.ToUpper(parent),strings.ToUpper(child))
		return err==nil&&(rel=="."||(!filepath.IsAbs(rel)&&rel!=".."&&!strings.HasPrefix(rel,".."+string(filepath.Separator))))
	}
	return contains(a,b)||contains(b,a)
}
func checkDirectoryRoots(roots []directoryRoot)error{
	for _,r:=range roots{
		if err:=auditFixedSource(r.path);err!=nil{return err}
		now,err:=os.Lstat(r.path);if err!=nil||!now.IsDir()||now.Mode()&os.ModeSymlink!=0||!os.SameFile(r.info,now){return errors.New("approved root changed")}
	}
	return nil
}
