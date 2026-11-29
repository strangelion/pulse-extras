package main

import (
	"crypto/tls"
	"net"
	"runtime"
	"testing"
	"time"
)

func TestIdentityAlgorithmPolicy(t *testing.T){
	legacy,err:=createIdentity(time.Hour);if err!=nil{t.Fatal(err)}
	legacy2,err:=createIdentity(time.Hour);if err!=nil{t.Fatal(err)}
	pq,err:=createPQIdentity(time.Hour);if err!=nil{t.Fatal(err)}
	pq2,err:=createPQIdentity(time.Hour);if err!=nil{t.Fatal(err)}
	for _,tc:=range []struct{a,b identity;ok bool}{{legacy,legacy2,true},{pq,pq2,true},{pq,legacy,false},{legacy,pq,false}}{
		a,b:=net.Pipe()
		_ = a.SetDeadline(time.Now().Add(3*time.Second));_ = b.SetDeadline(time.Now().Add(3*time.Second))
		client,server:=tls.Client(a,tlsConfig(tc.a,tc.b.pin,false)),tls.Server(b,tlsConfig(tc.b,tc.a.pin,true))
		done:=make(chan error,1);go func(){done<-server.Handshake()}()
		ce:=client.Handshake();_ = a.Close();se:=<-done;_ = b.Close()
		if tc.ok&&(ce!=nil||se!=nil){t.Fatal("same-mode TLS rejected",ce,se)}
		if !tc.ok&&ce==nil&&se==nil{t.Fatal("mixed identity downgrade admitted")}
	}
}
func TestLegacyIdentityRemainsReadable(t *testing.T){
	if runtime.GOOS!="windows"{t.Skip("Windows DPAPI")}
	root:=t.TempDir()
	old,err:=initLegacyStoredIdentity(root);if err!=nil{t.Fatal(err)}
	got,err:=loadStoredIdentity(root);if err!=nil||got.pin!=old.pin||pqIdentity(got){t.Fatal("legacy identity changed",err)}
	if _,err:=initStoredIdentity(root);err==nil{t.Fatal("legacy identity overwritten")}
}
