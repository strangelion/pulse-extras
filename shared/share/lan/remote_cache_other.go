//go:build !windows

package main

import (
	"errors"
	"os"
)

func createRemoteCache(string,int64)(*os.File,func(),error){
	return nil,nil,errors.New("remote source cache unavailable")
}
