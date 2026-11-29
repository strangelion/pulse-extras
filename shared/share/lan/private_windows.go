//go:build windows

package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
	"unicode"
	"unicode/utf8"
	"unsafe"
)

var advapi = syscall.NewLazyDLL("advapi32.dll")
var convertSD = advapi.NewProc("ConvertStringSecurityDescriptorToSecurityDescriptorW")
var createDir = kernel32.NewProc("CreateDirectoryW")
var attrsW = kernel32.NewProc("GetFileAttributesW")
var driveTypeW = kernel32.NewProc("GetDriveTypeW")

type securityAttributes struct {
	length uint32
	descriptor uintptr
	inherit uint32
}

// Source spellings may be drive-based or ordinary UNC file shares. Keep
// the original spelling for I/O, and use this validated alias only for
// volume classification and identity comparisons. Reject ambiguous Win32
// names before doing any filesystem/network I/O.
func sourceComponent(part string)bool{
	if part==""||part=="."||part==".."||strings.HasSuffix(part,".")||strings.HasSuffix(part," ")||strings.ContainsAny(part,"\\/:*?\"<>|"){return false}
	for _,c:=range part{if unicode.IsControl(c){return false}}
	stem:=strings.ToUpper(strings.TrimRight(strings.SplitN(part,".",2)[0]," "))
	switch stem{
	case "CON","PRN","AUX","NUL","CONIN$","CONOUT$":return false
	}
	rs:=[]rune(stem)
	return !(len(rs)==4&&(string(rs[:3])=="COM"||string(rs[:3])=="LPT")&&((rs[3]>='0'&&rs[3]<='9')||strings.ContainsRune("¹²³",rs[3])))
}

func sourceDOSPath(path string)(string,error){
	dos:=path
	if !utf8.ValidString(path){return "",errors.New("invalid source encoding")}
	extended:=strings.HasPrefix(path,"\\\\?\\")
	if extended{
		dos=path[4:]
		if len(dos)>=4&&strings.EqualFold(dos[:4],"UNC\\"){dos="\\\\"+dos[4:]}
	}else{
		dos=strings.ReplaceAll(dos,"/","\\")
	}
	var tail string
	if strings.HasPrefix(dos,"\\\\"){
		parts:=strings.Split(dos[2:],"\\")
		if len(parts)<2||!sourceComponent(parts[0])||!sourceComponent(parts[1]){
			return "",errors.New("expected UNC server and file share")
		}
		switch strings.ToUpper(parts[1]){
		case "IPC$","PIPE","MAILSLOT","PRINT$":return "",errors.New("non-file UNC share rejected")
		}
		tail=strings.Join(parts[2:],"\\")
		if len(parts)>2&&parts[2]==""&&len(parts)>3{return "",errors.New("ambiguous UNC source path")}
	}else{
		if len(dos)<3||!((dos[0]>='A'&&dos[0]<='Z')||(dos[0]>='a'&&dos[0]<='z'))||dos[1]!=':'||dos[2]!='\\'{return "",errors.New("expected absolute drive or UNC source path")}
		tail=dos[3:]
	}
	if !filepath.IsAbs(dos){return "",errors.New("absolute source path required")}
	if tail!=""{
		for _,part:=range strings.Split(strings.TrimSuffix(tail,"\\"),"\\"){
			if !sourceComponent(part){return "",errors.New("ambiguous or unsupported source path component")}
		}
	}
	return dos,nil
}

func sourceVolume(path string)(string,error){
	dos,err:=sourceDOSPath(path)
	if err!=nil{return "",err}
	return filepath.VolumeName(dos),nil
}

func sourceKindAllowed(kind uintptr)bool{
	// removable, fixed, remote, CD-ROM, RAM disk; unknown/no-root fail closed
	return kind>=2&&kind<=6
}

func volumeKind(volume string)(uintptr,error){
	drive,err:=syscall.UTF16PtrFromString(strings.TrimRight(volume,"\\")+"\\")
	if err!=nil{return 0,err}
	kind,_,_:=driveTypeW.Call(uintptr(unsafe.Pointer(drive)))
	return kind,nil
}

// Windows may expand an 8.3 DOS alias or normalize case when resolving
// an ordinary directory. A string difference is not evidence of a junction.
// Check every existing component explicitly before and after normalization;
// require the same directory identity and a fixed local drive. This is an
// admission check, not an atomic path lock against same-user mutations.
func plainDirectoryPath(path string) (string,error) {
	return auditPlainDirectory(path,false)
}

// Only explicit source admission opts in to additional volume types/spellings.
// Private directory creation and audit retain the existing DOS-only policy.
func auditPlainDirectory(path string,extendedSource bool) (string,error) {
	volumeOf:=func(candidate string)(string,error){
		if extendedSource{
			return sourceVolume(candidate)
		}
		volume:=filepath.VolumeName(candidate)
		if len(volume)!=2 || volume[1]!=':' || !filepath.IsAbs(candidate){
			return "",errors.New("expected absolute local DOS directory")
		}
		return volume,nil
	}
	originalVolume,err:=volumeOf(path)
	if err!=nil{return "",err}
	originalKind,err:=volumeKind(originalVolume)
	if err!=nil{return "",err}
	path=filepath.Clean(path)
	check:=func(candidate string)error{
		volume,err:=volumeOf(candidate)
		if err!=nil{return err}
		kind,err:=volumeKind(volume)
		if err!=nil{return err}
		if extendedSource{
			if !sourceKindAllowed(kind)||kind!=originalKind{return errors.New("source volume unavailable or type changed")}
		}else if kind!=3{return errors.New("private directory requires a fixed local drive")}
		for current:=candidate;;current=filepath.Dir(current){
			if extendedSource{
				// Go's Lstat supports long local paths and returns raw Win32
				// attributes without following directory reparse points.
				info,err:=os.Lstat(current)
				if err!=nil{return err}
				raw,ok:=info.Sys().(*syscall.Win32FileAttributeData)
				if !ok||!info.IsDir(){return errors.New("expected an existing directory component")}
				if raw.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT!=0{return errors.New("reparse directory component not supported")}
			}else{
				w,err:=syscall.UTF16PtrFromString(current)
				if err!=nil{return err}
				attrs,_,err:=attrsW.Call(uintptr(unsafe.Pointer(w)))
				if uint32(attrs)==^uint32(0){return err}
				if attrs&0x10==0{return errors.New("expected an existing directory component")}
				if attrs&0x400!=0{return errors.New("reparse directory component not supported")}
			}
			if filepath.Dir(current)==current{break}
		}
		return nil
	}
	if err:=check(path);err!=nil{return "",err}
	before,err:=os.Stat(path)
	if err!=nil{return "",err}
	canonicalInput:=path
	if extendedSource&&len(filepath.VolumeName(path))==2{
		// EvalSymlinks uses Win32 name lookup internally. Use the extended
		// spelling only when the ordinary spelling has unambiguous components.
		candidate:="\\\\?\\"+path
		if _,err:=sourceDOSPath(candidate);err==nil{canonicalInput=candidate}
	}
	canonical,err:=filepath.EvalSymlinks(canonicalInput)
	if err!=nil{return "",err}
	canonical=filepath.Clean(canonical)
	canonicalVolume,err:=volumeOf(canonical)
	if err!=nil{return "",err}
	if !equalLocalPath(originalVolume,canonicalVolume){
		// Windows can canonicalize an explicit mapped drive to its UNC share.
		// No cross-volume exception for local media or direct UNC selections.
		// Both paths must still pass all checks and name the same directory.
		if !extendedSource||originalKind!=4||len(originalVolume)!=2||!strings.HasPrefix(canonicalVolume,"\\\\"){
			return "",errors.New("directory resolved to a different volume")
		}
	}
	if err:=check(canonical);err!=nil{return "",err}
	after,err:=os.Stat(canonical)
	if err!=nil{return "",err}
	if !os.SameFile(before,after){return "",errors.New("directory identity changed during normalization")}
	return canonical,nil
}

// Create only a new directory with a protected current-user DACL. Never
// change permissions on an existing directory or follow a selected junction.
func createPrivateDirectory(path string) error {
	if !filepath.IsAbs(path) || len(filepath.VolumeName(path)) != 2 {
		return errors.New("choose a new absolute local directory")
	}
	path = filepath.Clean(path)
	leaf:=filepath.Base(path)
	if !validName(leaf){return errors.New("invalid private directory name")}
	parent,err:=plainDirectoryPath(filepath.Dir(path))
	if err!=nil{return err}
	path=filepath.Join(parent,leaf)
	token, err := syscall.OpenCurrentProcessToken()
	if err != nil { return err }
	defer token.Close()
	user, err := token.GetTokenUser()
	if err != nil { return err }
	sid, err := user.User.Sid.String()
	if err != nil { return err }
	sddl, err := syscall.UTF16PtrFromString("O:"+sid+"D:P(A;OICI;FA;;;"+sid+")")
	if err != nil { return err }
	var descriptor uintptr
	ok, _, err := convertSD.Call(uintptr(unsafe.Pointer(sddl)),1,uintptr(unsafe.Pointer(&descriptor)),0)
	if ok == 0 { return err }
	defer localFree.Call(descriptor)
	sa := securityAttributes{uint32(unsafe.Sizeof(securityAttributes{})),descriptor,0}
	name, err := syscall.UTF16PtrFromString(path)
	if err != nil { return err }
	ok, _, err = createDir.Call(uintptr(unsafe.Pointer(name)),uintptr(unsafe.Pointer(&sa)))
	runtime.KeepAlive(sa)
	runtime.KeepAlive(name)
	if ok == 0 { return err }
	fmt.Println("PRIVATE DIRECTORY CREATED", path)
	return nil
}


// Require the protected current-user directory policy created by private-init.
// This is an admission check, not a hostile same-user containment boundary.
var namedSecurity = advapi.NewProc("GetNamedSecurityInfoW")
var descriptorControl = advapi.NewProc("GetSecurityDescriptorControl")
var aclInformation = advapi.NewProc("GetAclInformation")
var getACE = advapi.NewProc("GetAce")
var equalSID = advapi.NewProc("EqualSid")
var validSID = advapi.NewProc("IsValidSid")
var lengthSID = advapi.NewProc("GetLengthSid")

func auditPrivateDirectory(path string)error{
	reject:=errors.New("managed mode requires a protected current-user private directory; use private-init with a new path")
	path,err:=plainDirectoryPath(path)
	if err!=nil{return fmt.Errorf("private directory path rejected: %w",err)}
	w,err:=syscall.UTF16PtrFromString(path)
	if err!=nil{return err}
	token,err:=syscall.OpenCurrentProcessToken()
	if err!=nil{return err}
	defer token.Close()
	user,err:=token.GetTokenUser()
	if err!=nil{return err}
	var owner,dacl,sd unsafe.Pointer
	status,_,_:=namedSecurity.Call(uintptr(unsafe.Pointer(w)),1,5,uintptr(unsafe.Pointer(&owner)),0,uintptr(unsafe.Pointer(&dacl)),0,uintptr(unsafe.Pointer(&sd)))
	if sd!=nil{defer localFree.Call(uintptr(sd))}
	if status!=0{return syscall.Errno(status)}
	if sd==nil || dacl==nil || owner==nil{return fmt.Errorf("%w: missing security descriptor",reject)}
	var control uint16
	var revision uint32
	ok,_,_:=descriptorControl.Call(uintptr(sd),uintptr(unsafe.Pointer(&control)),uintptr(unsafe.Pointer(&revision)))
	if ok==0 || control&0x1000==0{return fmt.Errorf("%w: DACL not protected",reject)}
	sid:=uintptr(unsafe.Pointer(user.User.Sid))
	ok,_,_=equalSID.Call(uintptr(owner),sid)
	if ok==0{return fmt.Errorf("%w: owner mismatch",reject)}
	var info [3]uint32
	ok,_,_=aclInformation.Call(uintptr(dacl),uintptr(unsafe.Pointer(&info[0])),12,2)
	if ok==0 || info[0]!=1{return fmt.Errorf("%w: expected exactly one ACE",reject)}
	var ace unsafe.Pointer
	ok,_,_=getACE.Call(uintptr(dacl),0,uintptr(unsafe.Pointer(&ace)))
	if ok==0 || ace==nil{return reject}
	header:=unsafe.Slice((*byte)(ace),8)
	size:=uint32(header[2])|uint32(header[3])<<8
	mask:=uint32(header[4])|uint32(header[5])<<8|uint32(header[6])<<16|uint32(header[7])<<24
	if header[0]!=0 || header[1]!=3 || size<16 || size>76 || mask!=0x1f01ff{
		return fmt.Errorf("%w: unexpected ACE type, inheritance or access mask",reject)
	}
	aceSID:=uintptr(unsafe.Add(ace,8))
	ok,_,_=validSID.Call(aceSID)
	if ok==0{return reject}
	n,_,_:=lengthSID.Call(aceSID)
	if n!=uintptr(size-8){return reject}
	ok,_,_=equalSID.Call(aceSID,sid)
	runtime.KeepAlive(user)
	if ok==0{return reject}
	return nil
}
