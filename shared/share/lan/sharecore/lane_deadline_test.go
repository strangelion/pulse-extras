package sharecore

import (
	"context"
	"errors"
	"testing"
	"time"
)

type blockDeadlineProbe struct{
	deadline time.Time
	reads,writes int
}
func(p *blockDeadlineProbe) SetDeadline(d time.Time)error{p.deadline=d;return nil}
func(p *blockDeadlineProbe) Read(b []byte)(int,error){p.reads++;return len(b),nil}
func(p *blockDeadlineProbe) Write(b []byte)(int,error){p.writes++;return len(b),nil}
func(p *blockDeadlineProbe) Close()error{return nil}

func TestBlockLaneRollingIdleAndHardLimit(t *testing.T){
	start:=time.Now()
	now:=start
	p:=&blockDeadlineProbe{}
	b:=&blockLane{LaneStream:p,ctx:context.Background(),hard:start.Add(laneBlockLimit),now:func()time.Time{return now}}
	var data [1]byte
	if _,err:=b.Read(data[:]);err!=nil||!p.deadline.Equal(start.Add(laneIdle)){t.Fatal("initial deadline",p.deadline,err)}
	now=start.Add(25*time.Second)
	if _,err:=b.Write(data[:]);err!=nil||!p.deadline.Equal(now.Add(laneIdle)){t.Fatal("progress did not renew deadline",p.deadline,err)}
	now=start.Add(110*time.Second)
	if _,err:=b.Read(data[:]);err!=nil||!p.deadline.Equal(b.hard){t.Fatal("hard deadline not enforced",p.deadline,err)}
	now=b.hard
	if _,err:=b.Read(data[:]);!errors.Is(err,ErrLaneDisconnected)||p.reads!=2{t.Fatal("expired block admitted",err)}
}
func TestBlockLaneContextCeiling(t *testing.T){
	ctx,cancel:=context.WithTimeout(context.Background(),time.Second);defer cancel()
	p:=&blockDeadlineProbe{}
	b:=newBlockLane(ctx,p)
	d,_:=ctx.Deadline()
	if !b.hard.Equal(d){t.Fatal("session deadline not preserved")}
	cancel()
	if _,err:=b.Write([]byte{1});!errors.Is(err,context.Canceled)||p.writes!=0{t.Fatal("cancelled I/O admitted",err)}
}
