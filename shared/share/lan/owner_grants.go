package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"time"

	"pulse-extras/share-lan/secretprotect"
)

const serviceGrantLimit=64*1024
const maxServiceGrants=32
var errServiceGrant=errors.New("service grant unavailable, expired or changed")

type serviceRoot struct{
	Path string `json:"path"`
	ID string `json:"id"`
}
type serviceGrant struct{
	Version int `json:"version"`
	Name string `json:"name"`
	Kind string `json:"kind"`
	Local [32]byte `json:"local"`
	Peer [32]byte `json:"peer"`
	Label string `json:"label,omitempty"`
	Expires int64 `json:"expires"`
	Bind string `json:"bind,omitempty"`
	Endpoint string `json:"endpoint,omitempty"`
	AllowedSource string `json:"allowed_source,omitempty"`
	Port uint16 `json:"port,omitempty"`
	QUIC bool `json:"quic,omitempty"`
	Routed bool `json:"routed,omitempty"`
	Channels int `json:"channels"`
	Clipboard string `json:"clipboard,omitempty"`
	Roots []serviceRoot `json:"roots,omitempty"`
	Inbox *serviceRoot `json:"inbox,omitempty"`
	Queue []serviceQueue `json:"queue,omitempty"`
}
func validGrantName(s string)bool{
	if len(s)==0||len(s)>32{return false}
	for _,c:=range s{if !(c>='a'&&c<='z'||c>='0'&&c<='9'||c=='-'){return false}}
	return true
}
func grantPath(store,name string)string{return filepath.Join(store,"service-grant-"+name+".dpapi")}
func grantPurpose(name string)string{return "pulse-share/service-grant/v1/"+name}
func grantReceiver(kind string)bool{return kind=="directory"||kind=="clipboard-receive"||kind=="clipboard-duplex-listen"}
func grantClipboard(kind string)bool{return strings.HasPrefix(kind,"clipboard-")}
func(g serviceGrant) validate(now time.Time)error{
	if g.Version!=1||!validGrantName(g.Name)||g.Local==([32]byte{})||g.Expires<=now.Unix()||g.Expires>now.Add(7*24*time.Hour).Unix()||g.Channels<1||g.Channels>32||len(g.Roots)>maxServiceRoots||len(g.Queue)>16{return errServiceGrant}
	switch g.Kind{
	case "web":
		if g.Channels>2||g.Label!=""||g.Peer!=([32]byte{})||g.Bind!=""||g.Endpoint!=""||g.Port!=0||g.AllowedSource!=""||g.QUIC||g.Routed||g.Clipboard!=""||(len(g.Roots)==0&&g.Inbox==nil&&len(g.Queue)==0){return errServiceGrant}
	case "directory","clipboard-send","clipboard-receive","clipboard-duplex-connect","clipboard-duplex-listen":
		if !validPeerName(g.Label)||g.Peer==([32]byte{})||g.Peer==g.Local||g.Bind==""||g.Inbox!=nil||len(g.Queue)!=0{return errServiceGrant}
		if grantReceiver(g.Kind){if g.Port==0||g.Endpoint!=""||g.Routed!=(g.AllowedSource!=""){return errServiceGrant}}else if g.Port!=0||g.Endpoint==""||g.AllowedSource!=""{return errServiceGrant}
		if g.Kind=="directory"{if len(g.Roots)==0||g.Clipboard!=""{return errServiceGrant}}else{
			if len(g.Roots)!=0||g.Channels!=1{return errServiceGrant}
			if _,_,err:=syncKind(g.Clipboard);err!=nil{return errServiceGrant}
		}
	default:return errServiceGrant
	}
	seen:=make(map[string]bool)
	for _,q:=range g.Queue{if !validQueueID(q.ID)||q.Digest==([32]byte{})||seen[q.ID]{return errServiceGrant};seen[q.ID]=true}
	for _,r:=range g.Roots{if !filepath.IsAbs(r.Path)||r.ID==""||len(r.Path)>2047||len(r.ID)>128{return errServiceGrant}}
	if g.Inbox!=nil&&(!filepath.IsAbs(g.Inbox.Path)||g.Inbox.ID==""||len(g.Inbox.Path)>2047||len(g.Inbox.ID)>128){return errServiceGrant}
	return nil
}
func captureServiceRoot(path,store string,private bool)(serviceRoot,error){
	if !filepath.IsAbs(path)||directoryOverlaps(path,store)||len(path)>2047{return serviceRoot{},errServiceGrant}
	if private{if err:=auditPrivateDirectory(path);err!=nil{return serviceRoot{},err}}else if err:=auditFixedSource(path);err!=nil{return serviceRoot{},err}
	path=filepath.Clean(path)
	id,err:=serviceDirectoryIdentity(path);if err!=nil{return serviceRoot{},err}
	return serviceRoot{path,id},nil
}
func checkServiceRoot(r serviceRoot,store string,private bool)error{
	now,err:=captureServiceRoot(r.Path,store,private)
	if err!=nil||now!=r{return errServiceGrant};return nil
}
func checkGrantRoots(g serviceGrant,store string)error{
	for _,r:=range g.Roots{if err:=checkServiceRoot(r,store,false);err!=nil{return err}}
	if g.Inbox!=nil{
		if err:=checkServiceRoot(*g.Inbox,store,true);err!=nil{return err}
		for _,r:=range g.Roots{if directoryOverlaps(r.Path,g.Inbox.Path){return errServiceGrant}}
	}
	return nil
}
func loadServiceGrant(store,name string)(serviceGrant,[32]byte,error){
	var g serviceGrant
	var zero [32]byte
	if !validGrantName(name)||auditPrivateDirectory(store)!=nil{return g,zero,errServiceGrant}
	data,err:=readStoreFile(grantPath(store,name),serviceGrantLimit);if err!=nil{return g,zero,errServiceGrant}
	plain,err:=secretprotect.Open(data,grantPurpose(name),serviceGrantLimit);if err!=nil{return g,zero,errServiceGrant};defer clear(plain)
	d:=json.NewDecoder(bytes.NewReader(plain));d.DisallowUnknownFields()
	if d.Decode(&g)!=nil||d.Decode(new(any))!=io.EOF||g.Name!=name||g.validate(time.Now())!=nil{return serviceGrant{},zero,errServiceGrant}
	return g,sha256.Sum256(data),nil
}
func checkServiceRecord(ctx context.Context,store string,g serviceGrant,digest [32]byte,id identity)error{
	if err:=ctx.Err();err!=nil{return err}
	if g.validate(time.Now())!=nil||auditPrivateDirectory(store)!=nil{return errServiceGrant}
	data,err:=readStoreFile(grantPath(store,g.Name),serviceGrantLimit)
	if err!=nil||sha256.Sum256(data)!=digest{return errServiceGrant}
	if g.Kind=="web"{
		current,err:=loadStoredIdentity(store);if err!=nil||current.pin!=g.Local{return errServiceGrant}
	}else if err:=batchGrant(ctx,store,g.Label,id,g.Peer);err!=nil{return err}
	return checkGrantRoots(g,store)
}
func listGrantNames(store string)([]string,error){
	f,err:=os.Open(store);if err!=nil{return nil,err};defer f.Close()
	entries,err:=f.ReadDir(2049)
	if err!=nil&&err!=io.EOF||len(entries)>2048{return nil,errServiceGrant}
	var names []string
	for _,e:=range entries{
		n:=e.Name()
		if strings.HasPrefix(n,"service-grant-")&&strings.HasSuffix(n,".dpapi"){
			name:=strings.TrimSuffix(strings.TrimPrefix(n,"service-grant-"),".dpapi")
			if !validGrantName(name)||len(names)>=maxServiceGrants{return nil,errServiceGrant}
			names=append(names,name)
		}
	}
	return names,nil
}
func serviceGrantCLI(ctx context.Context,c console,op string,args []string)error{
	if runtime.GOOS!="windows"{return errors.New("service grant management requires Windows")}
	f:=flags(op)
	store:=f.String("store","","private device store")
	name:=f.String("name","","local grant name: lowercase letters, numbers, hyphen")
	kind:=f.String("kind","","directory, clipboard-send, clipboard-receive, clipboard-duplex-connect, clipboard-duplex-listen, web")
	label:=f.String("paired","","saved peer label")
	bind:=f.String("bind","","local numeric interface")
	endpoint:=f.String("peer","","numeric peer endpoint")
	allowed:=f.String("allowed-source","","exact routed listener source")
	port:=f.Uint("port",0,"fixed listener port")
	quic:=f.Bool("quic",false,"QUIC")
	routed:=f.Bool("routed",false,"explicit routed mode")
	channels:=f.Int("channels",1,"reserved channels")
	typ:=f.String("clipboard","","text or image")
	roots:=f.String("roots","","explicit | separated fixed directories")
	inbox:=f.String("inbox","","existing separate private upload inbox")
	queueIDsRaw:=f.String("queue-ids","","explicit | separated pending local outbox job IDs")
	hours:=f.Int("hours",24,"authorization lifetime (1..168 hours)")
	if err:=noExtra(f,args);err!=nil{return err}
	root,err:=storeRoot(*store);if err!=nil||auditPrivateDirectory(root)!=nil{return errServiceGrant}
	if op=="grant-list"{
		names,err:=listGrantNames(root);if err!=nil{return err}
		for _,n:=range names{g,_,err:=loadServiceGrant(root,n);if err!=nil{fmt.Printf("GRANT %s unavailable or expired\n",n);continue};fmt.Printf("GRANT %s %s expires %s\n",g.Name,g.Kind,time.Unix(g.Expires,0).UTC().Format(time.RFC3339))}
		return nil
	}
	if !validGrantName(*name){return errServiceGrant}
	if op=="grant-revoke"{
		answer,err:=c.prompt(fmt.Sprintf("Revoke service grant %q? Enter yes:",*name));if err!=nil||answer!="yes"{return errServiceGrant}
		if err:=ctx.Err();err!=nil{return err}
		return os.Remove(grantPath(root,*name))
	}
	if *hours<1||*hours>168||*port>65535{return errServiceGrant}
	id,err:=loadStoredIdentity(root);if err!=nil{return err}
	g:=serviceGrant{Version:1,Name:*name,Kind:*kind,Local:id.pin,Label:*label,Expires:time.Now().Add(time.Duration(*hours)*time.Hour).Unix(),Bind:*bind,Endpoint:*endpoint,AllowedSource:*allowed,Port:uint16(*port),QUIC:*quic,Routed:*routed,Channels:*channels,Clipboard:*typ}
	if g.Kind!="web"{g.Peer,err=loadPeer(root,*label);if err!=nil{return err}
		b,err:=bindLocalMode(g.Bind,g.Routed);if err!=nil{return err}
		if grantReceiver(g.Kind){if err:=b.setAllowedSource(g.AllowedSource);err!=nil{return err}}else{if _,err:=b.peer(g.Endpoint);err!=nil{return err}}
	}
	if *roots!=""{
		selected,err:=admitDirectoryRoots(strings.Split(*roots,"|"));if err!=nil{return err}
		for _,r:=range selected{v,err:=captureServiceRoot(r.path,root,false);if err!=nil{return err};g.Roots=append(g.Roots,v)}
	}
	if *inbox!=""{v,err:=captureServiceRoot(*inbox,root,true);if err!=nil{return err};g.Inbox=&v}
	if *queueIDsRaw!=""{
		if g.Kind!="web"||len(*queueIDsRaw)>16*46{return errServiceGrant}
		ids:=strings.Split(*queueIDsRaw,"|");if len(ids)>16{return errServiceGrant}
		qroot,err:=queueRoot(root);if err!=nil{return err}
		for _,qid:=range ids{q,err:=captureServiceQueue(qroot,root,qid,g.Local);if err!=nil{return err};g.Queue=append(g.Queue,q)}
	}
	if err:=g.validate(time.Now());err!=nil{return err}
	if err:=checkGrantRoots(g,root);err!=nil{return err}
	names,err:=listGrantNames(root);if err!=nil||len(names)>=maxServiceGrants{return errServiceGrant}
	fmt.Printf("Grant %s: %s, peer %x, expires %s, lanes %d\n",g.Name,g.Kind,g.Peer,time.Unix(g.Expires,0).UTC().Format(time.RFC3339),g.Channels)
	fmt.Printf("Bind %q endpoint %q port %d allowed-source %q QUIC %t routed %t clipboard %q\n",g.Bind,g.Endpoint,g.Port,g.AllowedSource,g.QUIC,g.Routed,g.Clipboard)
	for _,r:=range g.Roots{fmt.Printf("Read-only root %q\n",r.Path)}
	if g.Inbox!=nil{fmt.Printf("Private upload inbox %q\n",g.Inbox.Path)}
	for _,q:=range g.Queue{fmt.Printf("Explicit pending LAN queue job %s\n",q.ID)}
	prompt:="OFFER save exactly this grant (does not start a service)? Enter yes:"
	if isManaged(ctx){
		// The desktop displays one current prompt, not the preceding console
		// lines. Bind approval to the complete human-readable scope.
		scope:=fmt.Sprintf("OFFER save grant %q (%s), peer %q, %d hours, %d lanes, bind %q, endpoint %q, port %d, source %q, QUIC %t, routed %t, clipboard %q, roots %q, inbox %q, queue IDs %q; no service starts. Enter yes:",g.Name,g.Kind,g.Label,*hours,g.Channels,g.Bind,g.Endpoint,g.Port,g.AllowedSource,g.QUIC,g.Routed,g.Clipboard,*roots,*inbox,*queueIDsRaw)
		if len(scope)>3500{return errServiceGrant}
		prompt=scope
	}
	answer,err:=c.prompt(prompt);if err!=nil||answer!="yes"{return errServiceGrant}
	if err:=ctx.Err();err!=nil{return err}
	plain,err:=json.Marshal(g);if err!=nil{return err};defer clear(plain)
	sealed,err:=secretprotect.Seal(plain,grantPurpose(g.Name),serviceGrantLimit);if err!=nil{return err}
	return createStoreFile(grantPath(root,g.Name),sealed)
}
