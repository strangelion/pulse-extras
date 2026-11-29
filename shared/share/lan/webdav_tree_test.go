package main

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
)

func TestWebDAVTreeSnapshot(t *testing.T){
	for _,bad:=range []bool{false,true}{
		srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
			if r.Method=="PROPFIND"{
				w.WriteHeader(207)
				switch r.URL.Path{
				case "/root/":_,_=fmt.Fprint(w,davDoc(davRow("/root/",true),davRow("/root/a.bin",false),davRow("/root/z/",true)))
				case "/root/z/":
					if bad{_,_=fmt.Fprint(w,davDoc(davRow("/root/z/",true),davRow("/outside/file.bin",false)))}else{_,_=fmt.Fprint(w,davDoc(davRow("/root/z/",true),davRow("/root/z/b.bin",false)))}
				default:t.Error("unexpected collection")
				};return
			}
			if r.Method!="GET"||(r.URL.Path!="/root/a.bin"&&r.URL.Path!="/root/z/b.bin"){t.Error("unexpected fetch");w.WriteHeader(400);return}
			w.Header().Set("Content-Length","4");_,_=fmt.Fprint(w,"test")
		}))
		root,_,err:=webDAVCollection(srv.URL+"/root/");if err!=nil{t.Fatal(err)}
		allocated,closed:=0,0
		s,cleanup,err:=materializeWebDAVTree(context.Background(),srv.Client(),root,"root",nil,func(n int64)(*os.File,func(),error){
			allocated++;f,e:=os.CreateTemp(t.TempDir(),"snapshot");return f,func(){closed++;_ = f.Close()},e
		})
		srv.Close()
		if bad{if err==nil||allocated!=1||closed!=1{t.Fatal("invalid tree or cleanup",err,allocated,closed)};continue}
		if err!=nil||len(s.m.Entries)!=4||s.m.TotalBytes()!=8{t.Fatal("tree failed",err)}
		if s.m.Entries[0].Path!="root"||s.m.Entries[2].Path!="root/z"||s.m.Entries[3].Path!="root/z/b.bin"{t.Fatal("tree paths")}
		reader,closer,err:=s.open(context.Background(),3);if err!=nil{t.Fatal(err)}
		var b [4]byte;if _,err:=reader.ReadAt(b[:],0);err!=nil||string(b[:])!="test"{t.Fatal("snapshot read",err)};_ = closer.Close()
		cleanup();if allocated!=closed{t.Fatal("snapshot handle leak")}
	}
}

func TestWebDAVTreeDepthBudget(t *testing.T){
	srv:=httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter,r *http.Request){
		if r.Method!="PROPFIND"{t.Error("unexpected GET");return}
		w.WriteHeader(207)
		_,_=fmt.Fprint(w,davDoc(davRow(r.URL.Path,true),davRow(r.URL.Path+"d/",true)))
	}));defer srv.Close()
	root,_,_:=webDAVCollection(srv.URL+"/root/")
	if _,_,err:=materializeWebDAVTree(context.Background(),srv.Client(),root,"root",nil,func(int64)(*os.File,func(),error){t.Fatal("unexpected cache");return nil,nil,nil});err==nil||!strings.Contains(err.Error(),"budget"){t.Fatal("depth not bounded",err)}
}
