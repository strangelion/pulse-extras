package main

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func davRow(href string, directory bool) string {
	typ:="";if directory {typ="<d:collection/>"}
	return "<d:response><d:href>"+href+"</d:href><d:propstat><d:prop><d:resourcetype>"+typ+"</d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>"
}
func davDoc(rows ...string) string {
	return `<d:multistatus xmlns:d="DAV:">`+strings.Join(rows,"")+"</d:multistatus>"
}

func TestWebDAVDirectChildren(t *testing.T){
	u,scope,err:=webDAVCollection("https://example.test/dav/");if err!=nil{t.Fatal(err)}
	a,_:=credentialScope(scope,[]byte("user"))
	file,_,_:=remoteFileURL("https://example.test/dav/file.bin")
	b,_:=credentialScope(file,[]byte("user"))
	if a!=b{t.Fatal("credential scope mismatch")}
	body:=davDoc(davRow("/dav/",true),davRow("/dav/%E6%B5%8B%E8%AF%95.bin",false),davRow("https://example.test/dav/folder/",true))
	entries,err:=parseWebDAV([]byte(body),u)
	if err!=nil||len(entries)!=2||entries[0].Name!="folder"||!entries[0].Directory||entries[1].Name!="测试.bin"{t.Fatal("valid listing rejected",err,entries)}
	for _,href:=range []string{"/outside/file","https://other.test/dav/file","//other.test/dav/file","/dav/dir/file","/dav/../file","/dav/a%2fb","/dav/%0aPROMPT","/dav/NUL.txt","/dav/file?secret=x","file"}{
		if _,err:=parseWebDAV([]byte(davDoc(davRow("/dav/",true),davRow(href,false))),u);err==nil{t.Fatal("accepted unsafe href",href)}
	}
	if _,err:=parseWebDAV([]byte(davDoc(davRow("/dav/",true),davRow("/dav/File",false),davRow("/dav/file",false))),u);err==nil{t.Fatal("accepted duplicate")}
	for _,raw:=range []string{"http://example.test/dav/","https://example.test/dav","https://example.test/a/../dav/","https://example.test/dav/?x/"}{if _,_,err:=webDAVCollection(raw);err==nil{t.Fatal("accepted invalid collection")}}
}
func TestWebDAVParserBudgets(t *testing.T){
	u,_,_:=webDAVCollection("https://example.test/dav/")
	rows:=[]string{davRow("/dav/",true)}
	for i:=0;i<=webDAVMaxEntries;i++{rows=append(rows,davRow(fmt.Sprintf("/dav/%d",i),false))}
	for _,body:=range []string{
		strings.Repeat("x",webDAVMaxBytes+1),
		davDoc(rows...),
		`<!DOCTYPE d:multistatus [<!ENTITY bad "x">]>`+davDoc(davRow("/dav/",true)),
		davDoc(strings.Repeat("<x>",17)+strings.Repeat("</x>",17)),
		davDoc(davRow("/dav/",true))+davDoc(davRow("/dav/",true)),
		davDoc(davRow("/dav/file",false)),
		`<multistatus><response/></multistatus>`,
	}{if _,err:=parseWebDAV([]byte(body),u);err==nil{t.Fatal("accepted malformed or excessive XML")}}
}
func TestWebDAVHTTPAdmission(t *testing.T){
	var redirected bool
	srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		if r.URL.Path=="/other/"{redirected=true;return}
		if r.Method!="PROPFIND"||r.Header.Get("Depth")!="1"||r.Header.Get("Accept-Encoding")!="identity"{t.Error("wrong request")}
		user,pass,ok:=r.BasicAuth();if !ok||user!="user"||pass!="secret"{w.WriteHeader(401);return}
		if r.URL.Path=="/redirect/"{http.Redirect(w,r,"/other/",302);return}
		w.WriteHeader(207)
		_,_=fmt.Fprint(w,davDoc(davRow("/dav/",true),davRow("/dav/file.bin",false)))
	}))
	defer srv.Close()
	u,_,_:=webDAVCollection(srv.URL+"/dav/")
	auth:=remoteBasic{[]byte("user"),[]byte("secret")};defer auth.clear()
	entries,err:=fetchWebDAV(context.Background(),srv.Client(),u,&auth)
	if err!=nil||len(entries)!=1{t.Fatal("authenticated listing failed",err)}
	u,_,_ = webDAVCollection(srv.URL+"/redirect/")
	if _,err:=fetchWebDAV(context.Background(),srv.Client(),u,&auth);err==nil||redirected{t.Fatal("redirect followed")}
	u,_,_ = webDAVCollection(srv.URL+"/dav/")
	client,closeHTTP:=remoteHTTPClient();defer closeHTTP()
	if _,err:=fetchWebDAV(context.Background(),client,u,&auth);err==nil{t.Fatal("untrusted certificate accepted")}
}
func FuzzWebDAVResponse(f *testing.F){
	u,_,_:=webDAVCollection("https://example.test/dav/")
	f.Add([]byte(davDoc(davRow("/dav/",true),davRow("/dav/file.bin",false))))
	f.Add([]byte("<x>"))
	f.Fuzz(func(t *testing.T,data []byte){
		entries,err:=parseWebDAV(data,u)
		if err==nil&&len(entries)>webDAVMaxEntries{t.Fatal("entry bound exceeded")}
	})
}
