package main
import (
	"context"
	"errors"
	"sync/atomic"
	"testing"
	"time"
)
func TestServiceGrantRevocationWhileIdle(t *testing.T){
	parent,cancel:=context.WithTimeout(context.Background(),time.Second);defer cancel()
	var revoked atomic.Bool
	denied:=errors.New("test revoked")
	ctx,stop:=watchServiceGrantInterval(parent,func(ctx context.Context)error{if revoked.Load(){return denied};return ctx.Err()},5*time.Millisecond)
	defer stop()
	revoked.Store(true)
	select{case <-ctx.Done():if !errors.Is(context.Cause(ctx),denied){t.Fatal("unexpected cause",context.Cause(ctx))};case <-parent.Done():t.Fatal("idle grant not revoked")}
}
func TestServiceGrantWatcherStop(t *testing.T){
	ctx,stop:=watchServiceGrantInterval(context.Background(),func(ctx context.Context)error{return ctx.Err()},time.Hour)
	stop()
	if !errors.Is(context.Cause(ctx),context.Canceled){t.Fatal("watcher not cancelled")}
}
