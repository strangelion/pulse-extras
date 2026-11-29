package main

import (
	"context"
	"errors"
	"time"
)

// A long-lived service must not retain authorization while waiting for a
// client or stalled stream. This watcher complements the existing checks
// at connection and block boundaries, and never grants authority itself.
// Stop waits for the sole bounded watcher before the owner releases resources.
func watchServiceGrant(parent context.Context,check batchCheck)(context.Context,func()){
	return watchServiceGrantInterval(parent,check,2*time.Second)
}
func watchServiceGrantInterval(parent context.Context,check batchCheck,interval time.Duration)(context.Context,func()){
	ctx,cancel:=context.WithCancelCause(parent)
	done:=make(chan struct{})
	go func(){
		defer close(done)
		if check==nil||interval<=0{cancel(errors.New("invalid service grant watcher"));return}
		tick:=time.NewTicker(interval);defer tick.Stop()
		for{
			if err:=check(ctx);err!=nil{cancel(err);return}
			select{case <-ctx.Done():return;case <-tick.C:}
		}
	}()
	return ctx,func(){cancel(context.Canceled);<-done}
}
