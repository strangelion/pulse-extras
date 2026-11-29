package identity

import (
	"bytes"
	"testing"
)

func TestMLDSA65Identity(t *testing.T){
	k,err:=Generate();if err!=nil{t.Fatal(err)}
	seed,err:=k.Seed();if err!=nil{t.Fatal(err)};defer clear(seed)
	restored,err:=ImportSeed(seed);if err!=nil{t.Fatal(err)}
	pub,err:=k.Public();if err!=nil{t.Fatal(err)}
	pub2,err:=restored.Public();if err!=nil||!bytes.Equal(pub,pub2)||len(pub)!=PublicSize{t.Fatal("key mismatch")}
	msg:=[]byte("synthetic transcript")
	sig,err:=restored.Sign("pulse-share/test/v1",msg);if err!=nil{t.Fatal(err)}
	if err:=Verify(pub,"pulse-share/test/v1",msg,sig);err!=nil{t.Fatal(err)}
	if Verify(pub,"other-purpose",msg,sig)==nil||Verify(pub,"pulse-share/test/v1",[]byte("changed"),sig)==nil{t.Fatal("context or message substitution accepted")}
	sig[0]^=1
	if Verify(pub,"pulse-share/test/v1",msg,sig)==nil{t.Fatal("tampered signature accepted")}
	if _,err:=ImportSeed(seed[:31]);err==nil{t.Fatal("invalid seed accepted")}
	if _,err:=k.Sign("",msg);err==nil{t.Fatal("empty domain accepted")}
	if _,err:=k.Sign("x",make([]byte,MaxMessage+1));err==nil{t.Fatal("oversized message accepted")}
	if Verify(pub[:len(pub)-1],"x",msg,sig)==nil{t.Fatal("truncated key accepted")}
}
