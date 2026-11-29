// Pulse Share experimental LAN developer tool. No automatic listener,
// firewall changes, shell commands or Pulse UI launch. Persistent device
// identities are opt-in and protected by Windows DPAPI.
package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/tls"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"net/netip"
	"os"
	"os/signal"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

type console struct {
	ctx context.Context
	scanner *bufio.Scanner
}

func (c console) prompt(s string) (string,error) {
	fmt.Println(s)
	type answer struct {text string; err error}
	done:=make(chan answer,1)
	go func(){
		if c.scanner.Scan(){done<-answer{text:strings.TrimSpace(c.scanner.Text())};return}
		err:=c.scanner.Err()
		if err==nil{err=io.EOF}
		done<-answer{err:err}
	}()
	timer := time.NewTimer(90*time.Second)
	defer timer.Stop()
	select {
	case <-c.ctx.Done():return "",c.ctx.Err()
	case <-timer.C:return "",errors.New("confirmation timed out")
	case a:=<-done:return a.text,a.err
	}
}

func (c console) pair(id identity) ([32]byte,error) {
	fmt.Printf("FINGERPRINT %x\n",id.pin)
	line,err:=c.prompt("Enter the other device's full fingerprint from its own console (not discovery):")
	if err!=nil{return [32]byte{},err}
	pin,err:=parsePin(line)
	if err==nil && pin==id.pin{return pin,errors.New("cannot pair with this session's own identity")}
	return pin,err
}

// A saved peer is selected explicitly for each session. It does not
// authorize automatic receiving, directory access, or new peer enrollment.
func sessionIdentity(c console, store, label string) (identity, [32]byte, error) {
	if store == "" && label == "" {
		id, err := newIdentity()
		if err != nil { return identity{}, [32]byte{}, err }
		pin, err := c.pair(id)
		return id, pin, err
	}
	if store == "" || label == "" { return identity{}, [32]byte{}, errors.New("use both --store and --paired") }
	root, err := storeRoot(store)
	if err != nil { return identity{}, [32]byte{}, err }
	if isManaged(c.ctx){if err:=auditPrivateDirectory(root);err!=nil{return identity{},[32]byte{},err}}
	id, err := loadStoredIdentity(root)
	if err != nil { return identity{}, [32]byte{}, err }
	pin, err := loadPeer(root, label)
	if err != nil { return identity{}, [32]byte{}, err }
	if pin == id.pin { return identity{}, [32]byte{}, errors.New("cannot select own identity") }
	fmt.Printf("PAIRED %s %x\n", label, pin)
	return id, pin, nil
}

func manageTrust(c console, operation string, args []string) error {
	f := flags(operation)
	store := f.String("store", "", "existing absolute user-private device store")
	label := f.String("name", "", "local peer label")
	if err := noExtra(f, args); err != nil { return err }
	root, err := storeRoot(*store)
	if err != nil { return err }
	if isManaged(c.ctx){if err:=auditPrivateDirectory(root);err!=nil{return err}}
	if operation == "identity-init" {
		id, err := initStoredIdentity(root)
		if err != nil { return err }
		fmt.Printf("FINGERPRINT %x\n", id.pin)
		return nil
	}
	id, err := loadStoredIdentity(root)
	if err != nil { return err }
	switch operation {
	case "identity-show":
		fmt.Printf("FINGERPRINT %x\n", id.pin)
		return nil
	case "peer-add":
		if _, err := peerFile(root, *label); err != nil { return err }
		pin, err := c.pair(id)
		if err != nil { return err }
		answer, err := c.prompt(fmt.Sprintf("Trust %s fingerprint %x? Enter yes:", *label, pin))
		if err != nil { return err }
		if answer != "yes" { return errors.New("pairing declined") }
		return addPeer(root, *label, pin)
	case "peer-list":
		return listPeers(root)
	case "peer-revoke":
		pin, err := loadPeer(root, *label)
		if err != nil { return err }
		answer, err := c.prompt(fmt.Sprintf("Revoke %s fingerprint %x? Enter yes:", *label, pin))
		if err != nil { return err }
		if answer != "yes" { return errors.New("revocation declined") }
		return revokePeer(root, *label)
	}
	return errors.New("unknown trust operation")
}

func flags(name string) *flag.FlagSet {
	return flag.NewFlagSet(name,flag.ContinueOnError)
}

func noExtra(f *flag.FlagSet,args []string) error {
	if err:=f.Parse(args);err!=nil{return err}
	if f.NArg()!=0{return errors.New("unexpected positional arguments")}
	return nil
}

func openSource(path string) (*os.File,error) {
	info,err:=os.Lstat(path)
	if err!=nil{return nil,err}
	if !info.Mode().IsRegular(){return nil,errors.New("choose a regular local file")}
	f,err:=os.Open(path)
	if err!=nil{return nil,err}
	opened,err:=f.Stat()
	if err!=nil || !os.SameFile(info,opened) || !opened.Mode().IsRegular(){
		f.Close()
		return nil,errors.New("source changed during open")
	}
	return f,nil
}

func sender(ctx context.Context,c console,args []string) error {
	f:=flags("send")
	queue:=f.String("queue-action","","enqueue/list/run/discard/prune local outbound jobs")
	queueID:=f.String("queue-id","","optional exact local job ID")
	queueOffset:=f.Int("queue-offset",0,"queue listing offset")
	rootService:=f.Bool("root-service",false,"explicit long-lived read-only directory service")
	duplexClip:=f.Bool("sync-duplex",false,"explicit bidirectional clipboard synchronization")
	syncClip:=f.Bool("sync-clipboard",false,"send new clipboard changes until cancelled")
	port:=f.Uint("port",0,"fixed directory service port")
	allowedSource:=f.String("allowed-source","","exact routed directory client address")
	batch:=f.Bool("batch",false,"explicit batch transfer")
	sources:=f.String("sources","","explicit | separated local paths")
	clip:=f.String("clipboard","","explicit clipboard text/image/files")
	browse:=f.Bool("share-root",false,"offer selected read-only directory to saved peer")
	channels:=f.Int("channels",0,"0 adaptive, 1..32 fixed")
	useQUIC:=f.Bool("quic",false,"explicit QUIC transport; numeric endpoint, no fallback")
	local:=f.String("bind","","local interface IP")
	routed:=f.Bool("routed",false,"explicit routed connection to a saved peer")
	peer:=f.String("peer","","numeric receiver IP:port")
	source:=f.String("source","","explicit local source file")
	remoteSource:=f.String("remote-source","","explicit HTTPS, SFTP or FTPS file URL; no credentials or query")
	remoteHostKey:=f.String("remote-host-key","","explicit SSH host public key SHA-256 hex fingerprint")
	remoteAuth:=f.Bool("remote-basic-auth",false,"HTTPS Basic credential input via managed pipe")
	remoteCredential:=f.String("remote-credential-mode","session","session, save, saved, or delete; explicit managed action")
	remoteList:=f.Bool("remote-list",false,"explicit read-only HTTPS WebDAV directory listing")
	remoteTree:=f.Bool("remote-tree",false,"explicit bounded WebDAV folder send")
	remoteOffset:=f.Int("remote-list-offset",0,"WebDAV directory result offset")
	sourceCache:=f.String("source-cache","","existing protected local spool for a remote source")
	store:=f.String("store","","existing user-private device store")
	paired:=f.String("paired","","explicit saved peer label")
	if err:=noExtra(f,args);err!=nil{return err}
	if *duplexClip&&!*syncClip{return errors.New("duplex requires clipboard synchronization")}
	if *remoteCredential!="session"&&*remoteCredential!="save"&&*remoteCredential!="saved"&&*remoteCredential!="delete"{return errors.New("invalid credential action")}
	if *remoteCredential!="session"&&(!*remoteAuth||*remoteSource==""||!isManaged(ctx)){return errors.New("credential action requires explicit managed input")}
	if *remoteHostKey!=""&&*remoteSource==""{return errors.New("host key requires remote source")}
	if *remoteTree&&(*remoteList||*remoteSource==""||!strings.HasPrefix(*remoteSource,"https://")||!strings.HasSuffix(*remoteSource,"/")||*remoteCredential=="save"||*remoteCredential=="delete"||!isManaged(ctx)){return errors.New("invalid WebDAV folder options")}
	if *remoteList{
		if *remoteHostKey!=""{return errors.New("SSH host key not applicable to WebDAV")}
		if !isManaged(ctx)||!*batch||*remoteSource==""||*source!=""||*sources!=""||*queue!=""||*rootService||*syncClip||*clip!=""||*browse||*sourceCache!=""||*peer!=""||*local!=""||*paired!=""||*routed||*useQUIC||(*remoteCredential!="session"&&*remoteCredential!="saved")||*remoteOffset<0||*remoteOffset>webDAVMaxEntries{return errors.New("invalid WebDAV listing options")}
		return listWebDAVCLI(ctx,c,*store,*remoteSource,*remoteAuth,*remoteCredential,*remoteOffset)
	}
	if *remoteOffset!=0{return errors.New("WebDAV offset requires listing")}
	if *remoteCredential=="delete"{
		if !*batch||*source!=""||*sources!=""||*queue!=""||*rootService||*syncClip||*clip!=""||*browse||*sourceCache!=""{return errors.New("invalid local credential action")}
		return deleteRemoteCredentialCLI(ctx,c,*store,*remoteSource,*remoteHostKey)
	}
	if *remoteSource!=""{
		if !*batch||*sourceCache==""||*source!=""||*sources!=""||*queue!=""||*rootService||*syncClip||*clip!=""||*browse{
			return errors.New("remote source requires an exclusive batch send and private cache")
		}
	}else if *sourceCache!=""||*remoteAuth{return errors.New("source cache and authentication require a remote source")}
	if *remoteAuth&&!isManaged(ctx){return errors.New("remote authentication requires managed input")}
	if *queue!=""{
		if *rootService||*syncClip||*clip!=""||*browse{return errors.New("queue accepts only ordinary file selections")}
		selected:=*sources;if selected==""{selected=*source}else if *source!=""{return errors.New("ambiguous queue source")}
		return queueAction(ctx,*queue,*store,*queueID,*queueOffset,queuedBatch{Bind:*local,Endpoint:*peer,Label:*paired,Sources:selected,Routed:*routed,QUIC:*useQUIC,Channels:*channels})
	}
	if *routed&&(*store==""||*paired==""){return errors.New("routed transfer requires an explicitly saved peer")}
	b,err:=bindLocalMode(*local,*routed)
	if err!=nil{return err}
	if *rootService{
		if !*batch||*syncClip||*browse||*clip!=""||*port>65535{return errors.New("invalid directory service options")}
		if err=b.setAllowedSource(*allowedSource);err!=nil{return err}
		selected:=*sources;if selected==""{selected=*source}else if *source!=""{return errors.New("ambiguous directory selection")}
		return directoryServiceCLI(ctx,c,b,uint16(*port),*store,*paired,selected,*useQUIC,*channels)
	}
	addr,err:=b.peer(*peer)
	if err!=nil{return err}
	if *syncClip{
		if !*batch||*source!=""||*sources!=""||*browse{return errors.New("invalid clipboard sync options")}
		return clipboardSyncCLI(ctx,c,b,addr,0,*store,*paired,*clip,*useQUIC,false,*duplexClip)
	}
	if *remoteSource!=""{return sendRemoteBatchCLI(ctx,c,b,addr,*store,*paired,*remoteSource,*sourceCache,*remoteAuth,*remoteCredential,*remoteHostKey,*remoteTree,*useQUIC,*channels)}
	if *batch{return sendBatchCLI(ctx,c,b,addr,*store,*paired,*source,*sources,*clip,*browse,*useQUIC,*channels)}
	if *sources!=""||*clip!=""||*browse{return errors.New("content options require --batch")}
	if err:=auditBatchSource(*source);err!=nil{return err}
	file,err:=openSource(*source)
	if err!=nil{return err}
	defer file.Close()
	name:=filepath.Base(*source)
	if !validName(name){return errors.New("unsupported Windows filename")}
	size,digest,err:=digestFile(file)
	if err!=nil{return err}
	id,pin,err:=sessionIdentity(c,*store,*paired)
	if err!=nil{return err}
	if *useQUIC{
		if err:=sendQUICFile(ctx,b,addr,id,pin,file,offer{name:name,size:size,digest:digest});err!=nil{return err}
		fmt.Println("COMPLETED remote commit acknowledged")
		return nil
	}
	dialer:=net.Dialer{Timeout:10*time.Second,LocalAddr:net.TCPAddrFromAddrPort(netip.AddrPortFrom(b.ip,0))}
	raw,err:=dialer.DialContext(ctx,b.network(),addr.String())
	if err!=nil{return err}
	defer raw.Close()
	stop:=context.AfterFunc(ctx,func(){raw.Close()})
	defer stop()
	conn:=tls.Client(raw,tlsConfig(id,pin,false))
	if err:=raw.SetDeadline(time.Now().Add(10*time.Second));err!=nil{return err}
	if err:=conn.HandshakeContext(ctx);err!=nil{return fmt.Errorf("pairing failed: %w",err)}
	fmt.Println("TLS",conn.ConnectionState().CurveID)
	if err:=sendFileProgress(conn,file,offer{name:name,size:size,digest:digest},consoleProgress);err!=nil{return err}
	fmt.Println("COMPLETED remote commit acknowledged")
	return nil
}

func existingPath(path string, directory bool) (string,error) {
	if path==""{return "",errors.New("explicit local path required")}
	abs,err:=filepath.Abs(path)
	if err!=nil{return "",err}
	abs,err=filepath.EvalSymlinks(abs)
	if err!=nil{return "",err}
	info,err:=os.Stat(abs)
	if err!=nil{return "",err}
	if directory && !info.IsDir() || !directory && !info.Mode().IsRegular(){
		return "",errors.New("unexpected local path type")
	}
	return abs,nil
}

func verifyBinary(path string,pin [32]byte) error {
	f,err:=openSource(path)
	if err!=nil{return err}
	defer f.Close()
	_,digest,err:=digestFile(f)
	if err!=nil{return err}
	if !bytes.Equal(digest[:],pin[:]){return errors.New("local executable digest mismatch")}
	return nil
}

type nativeCommit struct {
	supervisor,worker,destination string
	supervisorPin,workerPin [32]byte
	ctx context.Context
}

func (n nativeCommit) commit(o offer,path string) error {
	if !validName(o.name){return errors.New("invalid destination leaf")}
	// All executable paths and digests were explicitly supplied by the
	// local operator. The remote peer controls only the checked basename.
	// P1 pins its own worker through CreateProcess. This developer tool
	// assumes its local supervisor installation is trusted and unchanged.
	if err:=verifyBinary(n.supervisor,n.supervisorPin);err!=nil{return err}
	if err:=verifyBinary(n.worker,n.workerPin);err!=nil{return err}
	ctx,cancel:=context.WithTimeout(n.ctx,10*time.Minute)
	defer cancel()
	return runNativeCommit(ctx,n.supervisor,n.worker,fmt.Sprintf("%x",n.workerPin),path,n.destination,o.name,fmt.Sprintf("%x",o.digest))
}

func receiver(ctx context.Context,c console,args []string) error {
	f:=flags("receive")
	rootConnect:=f.Bool("root-connect",false,"connect to explicitly offered read-only directory service")
	peer:=f.String("peer","","numeric directory service endpoint")
	duplexClip:=f.Bool("sync-duplex",false,"explicit bidirectional clipboard synchronization")
	syncClip:=f.Bool("sync-clipboard",false,"receive clipboard changes until cancelled")
	batch:=f.Bool("batch",false,"explicit batch receive")
	channels:=f.Int("channels",0,"0 adaptive, 1..32 fixed")
	resume:=f.String("resume","","explicit local stage path")
	allowClipboard:=f.Bool("accept-clipboard",false,"allow manually approved clipboard content")
	clipboardType:=f.String("clipboard-type","","restrict receive to text/image/files; empty permits all manual types")
	delivery:=f.String("delivery","folder","folder or clipboard")
	browse:=f.Bool("browse",false,"receive a read-only directory offer")
	remotePath:=f.String("remote-path","","exact offered relative path, . for all, empty for listing")
	offset:=f.Int("browse-offset",0,"listing offset")
	useQUIC:=f.Bool("quic",false,"explicit QUIC transport; no multicast advertising")
	local:=f.String("bind","","local interface IP")
	routed:=f.Bool("routed",false,"explicit routed receive from a saved peer")
	allowedSource:=f.String("allowed-source","","exact expected TCP source IP for routed receive")
	port:=f.Uint("port",0,"local TCP port (0 selects a free port)")
	advert:=f.Bool("advertise",false,"opt-in multicast discovery on selected interface")
	directory:=f.String("directory","","explicit destination directory")
	spool:=f.String("spool","","trusted, user-private local spool directory")
	prepareSpool:=f.Bool("prepare-spool",false,"create the explicitly selected private spool when missing")
	supervisor:=f.String("supervisor","","absolute local P1 supervisor executable")
	supervisorSHA:=f.String("supervisor-sha256","","locally verified supervisor SHA-256")
	worker:=f.String("worker","","absolute local P1 worker executable")
	workerSHA:=f.String("worker-sha256","","locally verified worker SHA-256")
	store:=f.String("store","","existing user-private device store")
	paired:=f.String("paired","","explicit saved peer label")
	if err:=noExtra(f,args);err!=nil{return err}
	if *duplexClip&&!*syncClip{return errors.New("duplex requires clipboard synchronization")}
	if runtime.GOOS!="windows"{return errors.New("native receiving commit requires Windows")}
	if *port>65535{return errors.New("invalid port")}
	if *batch&&*advert{return errors.New("batch requires explicit numeric endpoint")}
	if !*batch&&(*resume!=""||*allowClipboard||*delivery!="folder"||*browse||*remotePath!=""){return errors.New("content options require --batch")}
	if *useQUIC&&*advert{return errors.New("QUIC requires explicit endpoint; multicast advertises TCP only")}
	if *routed&&(*store==""||*paired==""||*advert){return errors.New("routed receive requires a saved peer and disables discovery")}
	b,err:=bindLocalMode(*local,*routed)
	if err!=nil{return err}
	if *rootConnect{
		if !*batch||!*browse||*syncClip||*allowedSource!=""||*advert{return errors.New("invalid directory service client options")}
	}else if err=b.setAllowedSource(*allowedSource);err!=nil{return err}
	if *prepareSpool&&(!isManaged(ctx)||*syncClip||*store==""||*paired==""||strings.EqualFold(filepath.Clean(*store),filepath.Clean(*spool))){
		return errors.New("spool preparation requires a managed receive with a separate identity directory")
	}
	if *syncClip{
		if !*batch||!*allowClipboard||*browse||*rootConnect||*resume!=""||*advert||*delivery!="clipboard"{return errors.New("invalid clipboard sync receive options")}
		return clipboardSyncCLI(ctx,c,b,netip.AddrPort{},uint16(*port),*store,*paired,*clipboardType,*useQUIC,true,*duplexClip)
	}
	dest,err:=existingPath(*directory,true)
	if err!=nil{return err}
	if isManaged(ctx){if err:=prepareReceiveSpool(ctx,*spool,*prepareSpool);err!=nil{return err}}
	sp,err:=existingPath(*spool,true)
	if err!=nil{return err}
	sup,err:=existingPath(*supervisor,false)
	if err!=nil{return err}
	work,err:=existingPath(*worker,false)
	if err!=nil{return err}
	supPin,err:=parsePin(*supervisorSHA)
	if err!=nil{return err}
	workPin,err:=parsePin(*workerSHA)
	if err!=nil{return err}
	if err:=verifyBinary(sup,supPin);err!=nil{return err}
	if err:=verifyBinary(work,workPin);err!=nil{return err}
	native:=nativeCommit{sup,work,dest,supPin,workPin,ctx}
	if *batch{
		o:=batchReceiveOptions{spool:sp,resume:*resume,channels:*channels,allowClipboard:*allowClipboard,clipboardType:*clipboardType,browse:*browse,remotePath:*remotePath,offset:*offset}
		if *rootConnect{
			addr,err:=b.peer(*peer);if err!=nil{return err}
			o.connect=addr
		}
		return receiveBatchCLI(ctx,c,b,uint16(*port),*store,*paired,native,o,*delivery,*useQUIC)
	}
	if *useQUIC{
		if err:=receiveQUICFile(ctx,c,b,uint16(*port),*store,*paired,sp,native.commit);err!=nil{return err}
		fmt.Println("COMPLETED local file committed")
		return nil
	}
	listener,err:=net.ListenTCP(b.network(),net.TCPAddrFromAddrPort(netip.AddrPortFrom(b.ip,uint16(*port))))
	if err!=nil{return err}
	defer listener.Close()
	stop:=context.AfterFunc(ctx,func(){listener.Close()})
	defer stop()
	bound:=listener.Addr().(*net.TCPAddr).AddrPort()
	fmt.Println("LISTEN",bound)
	announceCtx,stopAnnounce:=context.WithCancel(ctx)
	defer stopAnnounce()
	if *advert{
		go func(){
			if err:=advertise(announceCtx,b,bound.Port());err!=nil && announceCtx.Err()==nil{
				fmt.Fprintln(os.Stderr,"Discovery unavailable; use numeric address:",err)
			}
		}()
	}
	id,pin,err:=sessionIdentity(c,*store,*paired)
	if err!=nil{return err}
	if err:=listener.SetDeadline(time.Now().Add(2*time.Minute));err!=nil{return err}
	for attempts:=0;attempts<8;attempts++{
		raw,err:=listener.AcceptTCP()
		if err!=nil{return err}
		if !b.allowsRemote(raw.RemoteAddr().(*net.TCPAddr).AddrPort().Addr()){
			raw.Close()
			continue
		}
		conn:=tls.Server(raw,tlsConfig(id,pin,true))
		if err:=raw.SetDeadline(time.Now().Add(10*time.Second));err!=nil{raw.Close();return err}
		if err:=conn.HandshakeContext(ctx);err!=nil{
			raw.Close()
			fmt.Fprintln(os.Stderr,"Rejected unauthenticated connection")
			continue
		}
		fmt.Println("TLS",conn.ConnectionState().CurveID)
		defer raw.Close()
		stopTransfer:=context.AfterFunc(ctx,func(){raw.Close()})
		defer stopTransfer()
		stopAnnounce()
		listener.Close()
		err=receiveFileProgress(conn,sp,func(o offer)(bool,error){
			line,err:=c.prompt(fmt.Sprintf("OFFER %q (%d bytes), accept? Enter yes:",o.name,o.size))
			return line=="yes",err
		},native.commit,consoleProgress)
		if err!=nil{return err}
		fmt.Println("COMPLETED local file committed")
		return nil
	}
	return errors.New("too many unauthenticated connections")
}

func run(ctx context.Context,args []string) error {
	if len(args)==0{return errors.New("usage: pulse-share-lan {send|receive|discover|identity-init|identity-show|peer-add|peer-list|peer-revoke} [flags]")}
	scanner:=bufio.NewScanner(os.Stdin)
	scanner.Buffer(make([]byte,1024),1024)
	c:=console{ctx,scanner}
	switch args[0]{
	case "identity-init","identity-show","peer-add","peer-list","peer-revoke":return manageTrust(c,args[0],args[1:])
	case "pair-host","pair-join":return managedPair(c,args[0],args[1:])
	case "device-prepare":return prepareDeviceCLI(ctx,args[1:])
	case "service":return serviceCLI(ctx,c,args[1:])
	case "service-control":return serviceControlCLI(ctx,c,args[1:])
	case "grant-add","grant-list","grant-revoke":return serviceGrantCLI(ctx,c,args[0],args[1:])
	case "private-init","recovery-list":
		f:=flags(args[0])
		root:=f.String("store","","explicit absolute directory")
		if err:=noExtra(f,args[1:]);err!=nil{return err}
		if args[0]=="private-init"{return createPrivateDirectory(*root)}
		return inspectRecovery(*root)
	case "interfaces":
		f:=flags("interfaces")
		if err:=noExtra(f,args[1:]);err!=nil{return err}
		return listLocalInterfaces()
	case "send","receive":
		if isManaged(ctx){release,err:=acquireTransferOwner();if err!=nil{return err};defer release()}
		if args[0]=="send"{return sender(ctx,c,args[1:])};return receiver(ctx,c,args[1:])
	case "discover":
		f:=flags("discover")
		local:=f.String("bind","","local interface IP")
		if err:=noExtra(f,args[1:]);err!=nil{return err}
		b,err:=bindLocal(*local)
		if err!=nil{return err}
		return discover(ctx,b)
	default:return errors.New("unknown operation")
	}
}

type managedKey struct{}
func isManaged(ctx context.Context)bool{v,_:=ctx.Value(managedKey{}).(bool);return v}

func consoleProgress(done,total uint64){fmt.Printf("PROGRESS %d %d\n",done,total)}

func main(){
	ctx,cancel:=signal.NotifyContext(context.Background(),os.Interrupt)
	defer cancel()
	managed,args,closeManaged,err:=managedContext(ctx,os.Args[1:])
	if err==nil{
		if len(os.Args)>1 && os.Args[1]=="--managed-cancel-handle"{managed=context.WithValue(managed,managedKey{},true)}
		err=run(managed,args)
	}
	closeManaged()
	if err!=nil{
		fmt.Fprintln(os.Stderr,"Pulse Share:",err)
		os.Exit(1)
	}
}
