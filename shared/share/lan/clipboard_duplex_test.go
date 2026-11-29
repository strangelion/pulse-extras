package main

import (
	"context"
	"errors"
	"net"
	"sync"
	"testing"
	"time"

	"pulse-extras/share-lan/sharecore"
)

type testDuplexClipboard struct{
	mu sync.Mutex
	seq uint32
	data string
	writes int
	started chan struct{}
	events chan string
}
func(c *testDuplexClipboard) edit(data string){c.mu.Lock();defer c.mu.Unlock();c.seq++;c.data=data}
func(c *testDuplexClipboard) adapter()clipboardSyncIO{
	return clipboardSyncIO{
		sequence:func()(uint32,error){
			c.mu.Lock();defer c.mu.Unlock()
			select{case c.started<-struct{}{}:default:}
			return c.seq,nil
		},
		read:func(string)(clipboardPayload,error){
			c.mu.Lock();defer c.mu.Unlock()
			return clipboardPayload{kind:sharecore.ClipboardText,data:[]byte(c.data)},nil
		},
		write:func(k sharecore.ContentKind,p []byte,_ []string,expected uint32,next *uint32)error{
			c.mu.Lock();defer c.mu.Unlock()
			if k!=sharecore.ClipboardText||expected!=c.seq{return errors.New("clipboard changed")}
			c.seq++;c.data=string(p);c.writes++;*next=c.seq
			select{case c.events<-c.data:default:}
			return nil
		},
	}
}
func TestDuplexClipboardExchange(t *testing.T){
	ctx,cancel:=context.WithTimeout(context.Background(),4*time.Second);defer cancel()
	a,b:=net.Pipe();defer a.Close();defer b.Close()
	stop:=context.AfterFunc(ctx,func(){a.Close();b.Close()});defer stop()
	x:=&testDuplexClipboard{seq:1,data:"old x",started:make(chan struct{},1),events:make(chan string,8)}
	y:=&testDuplexClipboard{seq:1,data:"old y",started:make(chan struct{},1),events:make(chan string,8)}
	check:=func(ctx context.Context)error{return ctx.Err()}
	done:=make(chan error,2)
	go func(){defer a.Close();done<-syncDuplex(ctx,a,"text",check,x.adapter(),false,10*time.Millisecond)}()
	go func(){defer b.Close();done<-syncDuplex(ctx,b,"text",check,y.adapter(),true,10*time.Millisecond)}()
	for _,started:=range []chan struct{}{x.started,y.started}{select{case <-started:case <-ctx.Done():t.Fatal(ctx.Err())}}
	select{case <-x.events:t.Fatal("old clipboard sent");case <-y.events:t.Fatal("old clipboard sent");case <-time.After(40*time.Millisecond):}
	x.edit("from x")
	select{case got:=<-y.events:if got!="from x"{t.Fatal(got)};case <-ctx.Done():t.Fatal(ctx.Err())}
	select{case <-x.events:t.Fatal("echo loop");case <-time.After(40*time.Millisecond):}
	y.edit("from y")
	select{case got:=<-x.events:if got!="from y"{t.Fatal(got)};case <-ctx.Done():t.Fatal(ctx.Err())}
	select{case <-y.events:t.Fatal("echo loop");case <-time.After(40*time.Millisecond):}
	cancel()
	for i:=0;i<2;i++{select{case <-done:case <-time.After(time.Second):t.Fatal("duplex worker leaked")}}
}
func TestDuplexClipboardPreservesConflictingEdit(t *testing.T){
	ctx,cancel:=context.WithTimeout(context.Background(),time.Second);defer cancel()
	a,b:=net.Pipe();defer a.Close();defer b.Close()
	stop:=context.AfterFunc(ctx,func(){a.Close();b.Close()});defer stop()
	x:=&testDuplexClipboard{seq:1,data:"local",started:make(chan struct{},1),events:make(chan string,8)}
	y:=&testDuplexClipboard{seq:1,data:"remote",started:make(chan struct{},1),events:make(chan string,8)}
	check:=func(ctx context.Context)error{return ctx.Err()}
	d1:=duplexClipboard{kind:sharecore.ClipboardText,typ:"text",limit:maxClipboardText,sequence:1,local:x.adapter(),check:check}
	d2:=duplexClipboard{kind:sharecore.ClipboardText,typ:"text",limit:maxClipboardText,sequence:1,local:y.adapter(),check:check}
	x.edit("local edit");y.edit("remote edit")
	done:=make(chan error,1)
	go func(){defer a.Close();done<-d1.send(ctx,a)}()
	if err:=d2.receive(ctx,b);err==nil{t.Fatal("conflict admitted")}
	b.Close()
	select{case err:=<-done:if err==nil{t.Fatal("conflict acknowledged")};case <-ctx.Done():t.Fatal(ctx.Err())}
	y.mu.Lock();defer y.mu.Unlock()
	if y.data!="remote edit"||y.writes!=0{t.Fatal("local edit overwritten")}
}
