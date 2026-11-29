//go:build !windows

package main

func serviceDirectoryIdentity(string)(string,error){return "",errServiceGrant}
func publishServiceUpload(string,string)error{return errServiceGrant}
