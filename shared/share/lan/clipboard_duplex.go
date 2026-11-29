package main

import (
	"context"
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"io"
	"time"

	"pulse-extras/share-lan/sharecore"
)

// PSC5 is deliberately incompatible with PSC4 one-way synchronization.
// The connector sends then receives; the listener receives then sends.
// Only one payload is allocated by each side at a time. A local edit during
// receive refuses the write and ends the session; no last-writer-wins race.
type duplexClipboard struct {
	kind sharecore.ContentKind
	typ string
	limit int
	sequence uint32
	last [32]byte
	haveLast bool
	local clipboardSyncIO
	check batchCheck
}

func(d *duplexClipboard) send(ctx context.Context,s sharecore.LaneStream)error{
	if err:=d.check(ctx);err!=nil{return err}
	if err:=syncDeadline(s);err!=nil{return err}
	now,err:=d.local.sequence();if err!=nil{return err}
	if now!=d.sequence{
		p,e:=d.local.read(d.typ)
		defer clear(p.data)
		after,err:=d.local.sequence();if err!=nil{return err}
		// Do not acknowledge an unstable capture: try again next round.
		if e==nil&&after==now&&p.kind==d.kind&&len(p.data)<=d.limit{
			h:=sha256.Sum256(p.data)
			if !d.haveLast||h!=d.last{
				if err:=d.check(ctx);err!=nil{return err}
				var header [37]byte;header[0]=1;binary.BigEndian.PutUint32(header[1:5],uint32(len(p.data)));copy(header[5:],h[:])
				if err:=writeAll(s,header[:]);err!=nil{return err}
				if err:=writeAll(s,p.data);err!=nil{return err}
				if err:=readStatus(s,1);err!=nil{return err}
				d.last=h;d.haveLast=true;d.sequence=now
				return nil
			}
			d.sequence=now
		}
	}
	if err:=writeAll(s,[]byte{0});err!=nil{return err}
	return readStatus(s,1)
}

func(d *duplexClipboard) receive(ctx context.Context,s sharecore.LaneStream)error{
	if err:=d.check(ctx);err!=nil{return err}
	if err:=syncDeadline(s);err!=nil{return err}
	var command [1]byte
	if _,err:=io.ReadFull(s,command[:]);err!=nil{return err}
	if command[0]==0{return writeAll(s,[]byte{1})}
	if command[0]!=1{return errors.New("invalid duplex clipboard frame")}
	var header [36]byte
	if _,err:=io.ReadFull(s,header[:]);err!=nil{return err}
	n:=binary.BigEndian.Uint32(header[:4]);if n>uint32(d.limit){return errors.New("clipboard sync payload exceeds limit")}
	var hash [32]byte;copy(hash[:],header[4:])
	p:=make([]byte,int(n));defer clear(p)
	if _,err:=io.ReadFull(s,p);err!=nil{return err}
	if sha256.Sum256(p)!=hash{return errors.New("clipboard sync digest mismatch")}
	if err:=d.check(ctx);err!=nil{return err}
	// A duplicate may not acknowledge a different local sequence. In that
	// case stop, preserving the local user's pending edit.
	now,err:=d.local.sequence();if err!=nil{return err}
	if now!=d.sequence{return errors.New("local clipboard changed during duplex synchronization")}
	if !d.haveLast||hash!=d.last{
		if err:=d.local.write(d.kind,p,nil,d.sequence,&d.sequence);err!=nil{return err}
		d.last=hash;d.haveLast=true
	}
	return writeAll(s,[]byte{1})
}

func syncDuplex(ctx context.Context,s sharecore.LaneStream,typ string,check batchCheck,local clipboardSyncIO,listener bool,interval time.Duration)error{
	kind,limit,err:=syncKind(typ);if err!=nil{return err}
	if interval<=0||local.sequence==nil||local.read==nil||local.write==nil||check==nil{return errors.New("invalid duplex clipboard adapter")}
	if err:=check(ctx);err!=nil{return err}
	seq,err:=local.sequence();if err!=nil{return err}
	d:=duplexClipboard{kind:kind,typ:typ,limit:limit,sequence:seq,local:local,check:check}
	hello:=[5]byte{'P','S','C','5',byte(kind)}
	if err:=syncDeadline(s);err!=nil{return err}
	if listener{
		var incoming [5]byte
		if _,err:=io.ReadFull(s,incoming[:]);err!=nil{return err}
		if incoming!=hello{return errors.New("duplex clipboard mode or type mismatch")}
		if err:=writeAll(s,[]byte{1});err!=nil{return err}
	}else{
		if err:=writeAll(s,hello[:]);err!=nil{return err}
		if err:=readStatus(s,1);err!=nil{return err}
	}
	tick:=time.NewTicker(interval);defer tick.Stop()
	for{
		if err:=ctx.Err();err!=nil{return err}
		if listener{
			if err:=d.receive(ctx,s);err!=nil{return err}
			if err:=d.send(ctx,s);err!=nil{return err}
		}else{
			select{case <-ctx.Done():return ctx.Err();case <-tick.C:}
			if err:=d.send(ctx,s);err!=nil{return err}
			if err:=d.receive(ctx,s);err!=nil{return err}
		}
	}
}
