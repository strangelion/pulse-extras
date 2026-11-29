package main

import (
	"context"
	"crypto/sha256"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
)

func TestRemoteURLPolicy(t *testing.T){
	for _,v:=range []string{"http://example.test/file","https://user:pass@example.test/file","https://example.test/file?token=x","https://example.test/file#x","https://example.test/","https://example.test/../file","https://example.test/a%2fb","https://example.test/NUL.txt","sftp://example.test/file"}{
		if _,_,err:=remoteFileURL(v);err==nil{t.Fatalf("accepted %q",v)}
	}
	_,leaf,err:=remoteFileURL("https://example.test/d/%E6%B5%8B%E8%AF%95.bin")
	if err!=nil||leaf!="测试.bin"{t.Fatalf("unexpected leaf %q %v",leaf,err)}
}
func TestRemoteMaterializeAndVerify(t *testing.T){
	body:=[]byte("remote file snapshot")
	srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		if r.Method!="GET"||r.Header.Get("Accept-Encoding")!="identity"{t.Error("unexpected request")}
		w.Header().Set("Content-Length",fmt.Sprint(len(body)))
		_,_=w.Write(body)
	}))
	defer srv.Close()
	u,leaf,err:=remoteFileURL(srv.URL+"/file.bin");if err!=nil{t.Fatal(err)}
	cleaned:=false
	s,clean,err:=materializeRemote(context.Background(),srv.Client(),u,leaf,func(size int64)(*os.File,func(),error){
		if size!=int64(len(body)){t.Fatal("incorrect cache size")}
		f,e:=os.CreateTemp(t.TempDir(),"cache")
		return f,func(){cleaned=true;_ = f.Close()},e
	})
	if err!=nil{t.Fatal(err)}
	if len(s.m.Entries)!=1||s.m.Entries[0].Hash!=sha256.Sum256(body)||s.m.Entries[0].Path!="file.bin"{t.Fatal("incorrect verified manifest")}
	r,c,err:=s.open(context.Background(),0);if err!=nil{t.Fatal(err)}
	got:=make([]byte,len(body))
	if n,e:=r.ReadAt(got,0);e!=nil||n!=len(body)||string(got)!=string(body){t.Fatal("incorrect verified source bytes",e)}
	_ = c.Close()
	clean()
	if !cleaned{t.Fatal("cache owner not released")}
}

func TestRemoteRefusesUntrustedTLSAndRedirect(t *testing.T){
	var redirected bool
	srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		if r.URL.Path=="/target"{redirected=true;return}
		http.Redirect(w,r,"/target",http.StatusFound)
	}))
	defer srv.Close()
	u,leaf,err:=remoteFileURL(srv.URL+"/file.bin");if err!=nil{t.Fatal(err)}
	client,closeHTTP:=remoteHTTPClient();defer closeHTTP()
	create:=func(int64)(*os.File,func(),error){t.Fatal("unexpected cache allocation");return nil,nil,nil}
	if _,_,err:=materializeRemote(context.Background(),client,u,leaf,create);err==nil||!strings.Contains(err.Error(),"HTTPS request failed"){t.Fatal("accepted untrusted TLS",err)}
	client.Transport=srv.Client().Transport
	if _,_,err:=materializeRemote(context.Background(),client,u,leaf,create);err==nil||!strings.Contains(err.Error(),"HTTP status 302"){t.Fatal("accepted redirect",err)}
	if redirected{t.Fatal("followed redirect")}
}

func TestRemoteLengthLimitsAndIncompleteCleanup(t *testing.T){
	for _,tc:=range []struct{name string;size string;body string;want string;alloc bool}{
		{"over-budget",fmt.Sprint(remoteCacheLimit+1),"","size or encoding unsupported",false},
		{"incomplete","12","short","body incomplete",true},
	}{
		t.Run(tc.name,func(t *testing.T){
			srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
				w.Header().Set("Content-Length",tc.size)
				_,_=w.Write([]byte(tc.body))
			}))
			defer srv.Close()
			u,leaf,err:=remoteFileURL(srv.URL+"/file.bin");if err!=nil{t.Fatal(err)}
			allocated,cleaned:=false,false
			_,_,err=materializeRemote(context.Background(),srv.Client(),u,leaf,func(int64)(*os.File,func(),error){
				allocated=true
				f,e:=os.CreateTemp(t.TempDir(),"cache")
				return f,func(){cleaned=true;_ = f.Close()},e
			})
			if err==nil||!strings.Contains(err.Error(),tc.want)||allocated!=tc.alloc||cleaned!=tc.alloc{t.Fatalf("unexpected result %v %v %v",err,allocated,cleaned)}
		})
	}
}
