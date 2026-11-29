package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net"
	"net/netip"
	"net/url"
	"os"
	"path"
	"path/filepath"
	"strconv"
	"strings"
	"unicode/utf8"

	"pulse-extras/share-lan/secretprotect"
)

const credentialPrefix = "remote-credential-v1-"
const credentialLimit = 4096
const credentialCount = 64

var errCredential = errors.New("remote credential unavailable or invalid")

func validRemoteAccount(b []byte) bool {
	if len(b)==0 || len(b)>128 || !utf8.Valid(b) || bytes.ContainsRune(b, ':') { return false }
	for _,c:=range b { if c<32 || c==127 { return false } }
	return true
}

func parseRemoteAccount(line string) ([]byte,error) {
	u,p,ok:=strings.Cut(line,":")
	if !ok || p!="" || len(u)>256 { return nil,errCredential }
	b,err:=hex.DecodeString(u)
	if err!=nil || !validRemoteAccount(b) { clear(b); return nil,errCredential }
	return b,nil
}

// Called only with an admitted remoteFileURL; exact directory scope avoids
// credential reuse across unrelated WebDAV collections on the same server.
func credentialScope(u *url.URL, account []byte, pins ...[32]byte) ([32]byte,error) {
	var zero [32]byte
	if u==nil || !validRemoteAccount(account) { return zero,errCredential }
	parsed,_,err:=remoteSourceURL(u.String()); if err!=nil { return zero,errCredential }
	var pin [32]byte
	if len(pins)>1{return zero,errCredential}
	if len(pins)==1{pin=pins[0]}
	if (parsed.Scheme=="sftp")!=(pin!=zero){return zero,errCredential}
	host:=strings.ToLower(parsed.Hostname())
	if ip,err:=netip.ParseAddr(host);err==nil {
		if ip.Zone()!="" { return zero,errCredential }
		host=ip.String()
	}else{
		host=strings.TrimSuffix(host,".")
		if host=="" || len(host)>253 { return zero,errCredential }
		for _,part:=range strings.Split(host,".") {
			if len(part)==0 || len(part)>63 || part[0]=='-' || part[len(part)-1]=='-' { return zero,errCredential }
			for _,c:=range part { if !(c>='a'&&c<='z'||c>='0'&&c<='9'||c=='-') { return zero,errCredential } }
		}
	}
	port:=parsed.Port(); if port=="" { port=remoteDefaultPort(parsed.Scheme) }
	n,err:=strconv.ParseUint(port,10,16);if err!=nil||n==0 { return zero,errCredential }
	h:=sha256.New()
	parts:=[][]byte{[]byte("pulse-share/remote-https-basic/v1"),[]byte(net.JoinHostPort(host,strconv.FormatUint(n,10))),[]byte(path.Dir(parsed.Path)),account}
	if parsed.Scheme!="https"{parts[0]=[]byte("pulse-share/remote-"+parsed.Scheme+"/v1");parts=append(parts,pin[:])}
	for _,part:=range parts {
		var size [4]byte;binary.BigEndian.PutUint32(size[:],uint32(len(part)));h.Write(size[:]);h.Write(part)
	}
	copy(zero[:],h.Sum(nil));return zero,nil
}

func credentialPath(root string, scope [32]byte) string {
	return filepath.Join(root,credentialPrefix+hex.EncodeToString(scope[:])+".dpapi")
}
func credentialPurpose(scope [32]byte) string { return "pulse-share/remote-https-basic/v1/"+hex.EncodeToString(scope[:]) }

func checkedCredentialRoot(root string) (string,error) {
	p,err:=storeRoot(root);if err!=nil||auditPrivateDirectory(p)!=nil { return "",errCredential };return p,nil
}

func sealRemoteCredential(scope [32]byte, a remoteBasic) ([]byte,error) {
	if !validRemoteAccount(a.user)||len(a.pass)==0||len(a.pass)>128||!utf8.Valid(a.pass){return nil,errCredential}
	for _,c:=range a.pass{if c<32||c==127{return nil,errCredential}}
	plain:=make([]byte,34+len(a.user)+len(a.pass));defer clear(plain)
	copy(plain,scope[:]);plain[32]=byte(len(a.user));plain[33]=byte(len(a.pass));copy(plain[34:],a.user);copy(plain[34+len(a.user):],a.pass)
	sealed,err:=secretprotect.Seal(plain,credentialPurpose(scope),credentialLimit);if err!=nil{return nil,errCredential};return sealed,nil
}
func openRemoteCredential(scope [32]byte, account, sealed []byte) (remoteBasic,error) {
	plain,err:=secretprotect.Open(sealed,credentialPurpose(scope),credentialLimit);if err!=nil{return remoteBasic{},errCredential};defer clear(plain)
	if len(plain)<34||!bytes.Equal(plain[:32],scope[:]) { return remoteBasic{},errCredential }
	n,m:=int(plain[32]),int(plain[33])
	if n==0||m==0||n>128||m>128||len(plain)!=34+n+m||!bytes.Equal(plain[34:34+n],account)||!validRemoteAccount(account)||!utf8.Valid(plain[34+n:]) { return remoteBasic{},errCredential }
	for _,c:=range plain[34+n:]{if c<32||c==127{return remoteBasic{},errCredential}}
	return remoteBasic{bytes.Clone(account),bytes.Clone(plain[34+n:])},nil
}
func loadRemoteCredential(root string,u *url.URL,account []byte,pins ...[32]byte)(remoteBasic,error){
	root,err:=checkedCredentialRoot(root);if err!=nil{return remoteBasic{},err}
	scope,err:=credentialScope(u,account,pins...);if err!=nil{return remoteBasic{},err}
	blob,err:=readStoreFile(credentialPath(root,scope),credentialLimit);if err!=nil{return remoteBasic{},errCredential}
	return openRemoteCredential(scope,account,blob)
}

func saveRemoteCredential(root string,u *url.URL,a remoteBasic,pins ...[32]byte)error{
	root,err:=checkedCredentialRoot(root);if err!=nil{return err}
	scope,err:=credentialScope(u,a.user,pins...);if err!=nil{return err}
	target:=credentialPath(root,scope)
	dir,err:=os.Open(root);if err!=nil{return errCredential}
	entries,err:=dir.ReadDir(1025);_ = dir.Close()
	if err!=nil&&err!=io.EOF||len(entries)>1024{return errCredential}
	count:=0
	for _,e:=range entries{if strings.HasPrefix(e.Name(),credentialPrefix)&&strings.HasSuffix(e.Name(),".dpapi"){count++}}
	info,err:=os.Lstat(target)
	if err==nil{
		if !info.Mode().IsRegular(){return errCredential}
	}else if !os.IsNotExist(err)||count>=credentialCount{return errCredential}
	blob,err:=sealRemoteCredential(scope,a);if err!=nil{return err}
	// Managed owner serializes operations. Same-directory replacement avoids
	// truncating the old record before the new protected bytes are flushed.
	f,err:=os.CreateTemp(root,".remote-credential-*.tmp");if err!=nil{return errCredential}
	tmp:=f.Name();defer os.Remove(tmp)
	err=writeAll(f,blob);if err==nil{err=f.Sync()};closeErr:=f.Close();if err==nil{err=closeErr}
	if err!=nil||os.Rename(tmp,target)!=nil{return errCredential}
	return nil
}
func deleteRemoteCredential(root string,u *url.URL,account []byte,pins ...[32]byte)error{
	root,err:=checkedCredentialRoot(root);if err!=nil{return err}
	scope,err:=credentialScope(u,account,pins...);if err!=nil{return err}
	target:=credentialPath(root,scope)
	info,err:=os.Lstat(target);if err!=nil||!info.Mode().IsRegular(){return errCredential}
	if os.Remove(target)!=nil{return errCredential};return nil
}
func deleteRemoteCredentialCLI(ctx context.Context,c console,root,raw,hostKey string)error{
	var u *url.URL
	var err error
	if strings.HasPrefix(raw,"https://")&&strings.HasSuffix(raw,"/"){_,u,err=webDAVCollection(raw)}else{u,_,err=remoteSourceURL(raw)}
	if err!=nil{return err}
	pin,err:=remoteHostPin(u,hostKey);if err!=nil{return err}
	if !isManaged(ctx){return errCredential}
	answer,err:=c.prompt("OFFER delete the saved credential for this remote directory and account? Enter yes:")
	if err!=nil{return err};if answer!="yes"{return errors.New("credential deletion declined")}
	line,err:=c.prompt("REMOTEINPUT");if err!=nil{return err}
	account,err:=parseRemoteAccount(line);if err!=nil{return err};defer clear(account)
	if err:=ctx.Err();err!=nil{return err}
	if err:=deleteRemoteCredential(root,u,account,pin);err!=nil{return err}
	fmt.Println("COMPLETED remote credential deleted");return nil
}
