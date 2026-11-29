package main

import (
	"bytes"
	"context"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"sort"
	"strings"
	"time"
)

const webDAVMaxBytes = 256 * 1024
const webDAVMaxEntries = 128
const webDAVPageSize = 10
const webDAVPageBytes = 2600

var errWebDAVResponse = errors.New("invalid or oversized WebDAV response")

// Only collection URLs with a trailing slash, admitted by the same URL
// policy as file GET. The synthetic filename is never requested.
func webDAVCollection(raw string) (*url.URL, *url.URL, error) {
	reject := errors.New("WebDAV requires an explicit HTTPS collection URL")
	if !strings.HasSuffix(raw, "/") {
		return nil, nil, reject
	}
	scope, _, err := remoteFileURL(raw + "pulse-scope")
	if err != nil {
		return nil, nil, reject
	}
	u, err := url.Parse(raw)
	if err != nil {
		return nil, nil, reject
	}
	return u, scope, nil
}

type davResourceType struct {
	Collections []struct{} `xml:"DAV: collection"`
	Other []struct{} `xml:",any"`
}
type davPropstat struct {
	Status []string `xml:"DAV: status"`
	Properties []struct {
		Types []davResourceType `xml:"DAV: resourcetype"`
	} `xml:"DAV: prop"`
}
type davResponse struct {
	Hrefs []string `xml:"DAV: href"`
	Status []string `xml:"DAV: status"`
	Props []davPropstat `xml:"DAV: propstat"`
}
type davMulti struct {
	XMLName xml.Name `xml:"DAV: multistatus"`
	Responses []davResponse `xml:"DAV: response"`
}
type webDAVEntry struct {
	Name string
	Directory bool
}

// Bound XML nesting and token count before typed decoding. No DTD, entity
// declarations, custom processing instructions or multiple document roots.
func checkWebDAVXML(data []byte) error {
	if len(data) == 0 || len(data) > webDAVMaxBytes {
		return errWebDAVResponse
	}
	d := xml.NewDecoder(bytes.NewReader(data))
	depth, roots, tokens := 0, 0, 0
	for {
		t, err := d.Token()
		if err == io.EOF {
			break
		}
		if err != nil {
			return errWebDAVResponse
		}
		tokens++
		if tokens > 32768 {
			return errWebDAVResponse
		}
		switch v := t.(type) {
		case xml.StartElement:
			if depth == 0 {
				roots++
				if roots != 1 || v.Name.Space != "DAV:" || v.Name.Local != "multistatus" {
					return errWebDAVResponse
				}
			}
			depth++
			if depth > 16 || len(v.Attr) > 32 {
				return errWebDAVResponse
			}
		case xml.EndElement:
			depth--
		case xml.Directive:
			return errWebDAVResponse
		case xml.ProcInst:
			if v.Target != "xml" || roots != 0 || tokens != 1 {
				return errWebDAVResponse
			}
		case xml.CharData:
			if depth == 0 && len(bytes.TrimSpace(v)) != 0 {
				return errWebDAVResponse
			}
		}
	}
	if depth != 0 || roots != 1 {
		return errWebDAVResponse
	}
	return nil
}

func webDAVResourceType(r davResponse) (bool,error) {
	if len(r.Status) != 0 {
		return false, errWebDAVResponse
	}
	found, directory := false, false
	for _, p := range r.Props {
		if len(p.Status) != 1 || len(p.Properties) != 1 {
			return false, errWebDAVResponse
		}
		status := strings.Fields(p.Status[0])
		if len(status) < 2 || (status[0] != "HTTP/1.1" && status[0] != "HTTP/1.0" && status[0] != "HTTP/2") {
			return false, errWebDAVResponse
		}
		if status[1] != "200" {
			continue
		}
		for _, typ := range p.Properties[0].Types {
			if found || len(typ.Collections) > 1 || len(typ.Other) != 0 {
				return false, errWebDAVResponse
			}
			found = true
			directory = len(typ.Collections) == 1
		}
	}
	if !found {
		return false, errWebDAVResponse
	}
	return directory,nil
}

// Never follow a server-provided URL. Admit only a direct child under the
// requested collection and expose a single escaped relative path segment.
func webDAVChild(collection *url.URL, href string, directory bool) (string,bool,error) {
	if len(href)==0 || len(href)>=2048 || strings.ContainsAny(href,"?#@\\") {
		return "",false,errWebDAVResponse
	}
	ref,err:=url.Parse(href)
	if err!=nil || ref.User!=nil || ref.Opaque!="" || ref.RawQuery!="" || ref.ForceQuery || ref.Fragment!="" {
		return "",false,errWebDAVResponse
	}
	if ref.IsAbs() {
		if ref.Scheme!="https" || !strings.EqualFold(ref.Host,collection.Host) {
			return "",false,errWebDAVResponse
		}
	}else if ref.Host!="" || !strings.HasPrefix(href,"/") || strings.HasPrefix(href,"//") {
		return "",false,errWebDAVResponse
	}
	if strings.Contains(strings.ToLower(ref.EscapedPath()),"%2f") || strings.Contains(strings.ToLower(ref.EscapedPath()),"%5c") {
		return "",false,errWebDAVResponse
	}
	if ref.Path==collection.Path {
		if !directory { return "",false,errWebDAVResponse }
		return "",true,nil
	}
	if !strings.HasPrefix(ref.Path,collection.Path) {
		return "",false,errWebDAVResponse
	}
	name:=strings.TrimPrefix(ref.Path,collection.Path)
	if directory {
		// Some servers omit a collection's trailing slash.
		name=strings.TrimSuffix(name,"/")
	}else if strings.HasSuffix(name,"/") {
		return "",false,errWebDAVResponse
	}
	if !validName(name)||strings.Contains(name,"~")||name=="."||name==".." {
		return "",false,errWebDAVResponse
	}
	return name,false,nil
}

func parseWebDAV(data []byte, collection *url.URL) ([]webDAVEntry,error) {
	if collection==nil || checkWebDAVXML(data)!=nil {
		return nil,errWebDAVResponse
	}
	var m davMulti
	if xml.Unmarshal(data,&m)!=nil || len(m.Responses)==0 || len(m.Responses)>webDAVMaxEntries+1 {
		return nil,errWebDAVResponse
	}
	seen:=make(map[string]bool)
	entries:=make([]webDAVEntry,0,len(m.Responses))
	self:=false
	for _,r:=range m.Responses {
		if len(r.Hrefs)!=1 { return nil,errWebDAVResponse }
		dir,err:=webDAVResourceType(r)
		if err!=nil { return nil,err }
		name,isSelf,err:=webDAVChild(collection,r.Hrefs[0],dir)
		if err!=nil { return nil,err }
		if isSelf {
			if self { return nil,errWebDAVResponse }
			self=true
			continue
		}
		// Names are displayed for Windows consumers; refuse case aliases.
		key:=strings.ToLower(name)
		if seen[key] || len(entries)>=webDAVMaxEntries {
			return nil,errWebDAVResponse
		}
		seen[key]=true
		entries=append(entries,webDAVEntry{name,dir})
	}
	if !self { return nil,errWebDAVResponse }
	sort.Slice(entries,func(i,j int)bool{return entries[i].Name<entries[j].Name})
	return entries,nil
}

func fetchWebDAV(ctx context.Context, client *http.Client, collection *url.URL, auth *remoteBasic) ([]webDAVEntry,error) {
	if collection==nil { return nil,errWebDAVResponse }
	u,_,err:=webDAVCollection(collection.String())
	if err!=nil { return nil,err }
	// Revalidate the destination at the request boundary.
	ctx,cancel:=context.WithTimeout(ctx,45*time.Second)
	defer cancel()
	req,err:=http.NewRequestWithContext(ctx,"PROPFIND",u.String(),strings.NewReader(`<?xml version="1.0" encoding="utf-8"?><d:propfind xmlns:d="DAV:"><d:prop><d:resourcetype/></d:prop></d:propfind>`))
	if err!=nil { return nil,errWebDAVResponse }
	req.Header.Set("Depth","1")
	req.Header.Set("Content-Type","application/xml; charset=utf-8")
	req.Header.Set("Accept-Encoding","identity")
	if auth!=nil {
		if len(auth.user)==0||len(auth.pass)==0 { return nil,errCredential }
		req.SetBasicAuth(string(auth.user),string(auth.pass))
	}
	copyClient:=*client
	copyClient.CheckRedirect=func(*http.Request,[]*http.Request)error{return http.ErrUseLastResponse}
	resp,err:=copyClient.Do(req)
	req.Header.Del("Authorization")
	if err!=nil {
		if ctx.Err()!=nil{return nil,ctx.Err()}
		return nil,errors.New("WebDAV listing request failed")
	}
	defer resp.Body.Close()
	encoding:=resp.Header.Get("Content-Encoding")
	if resp.StatusCode!=207 { return nil,errors.New("WebDAV listing request failed") }
	if resp.ContentLength>webDAVMaxBytes||resp.Uncompressed||(encoding!=""&&!strings.EqualFold(encoding,"identity"))||resp.Header.Get("Content-Range")!="" {
		return nil,errWebDAVResponse
	}
	data,err:=io.ReadAll(io.LimitReader(resp.Body,webDAVMaxBytes+1))
	if ctx.Err()!=nil{return nil,ctx.Err()}
	if err!=nil||len(data)>webDAVMaxBytes{return nil,errWebDAVResponse}
	return parseWebDAV(data,u)
}

func printWebDAVPage(entries []webDAVEntry, offset int) error {
	if offset<0 || offset>len(entries) || len(entries)>webDAVMaxEntries {
		return errors.New("WebDAV listing offset out of range")
	}
	end,used:=offset,0
	lines:=make([]string,0,webDAVPageSize)
	for _,e:=range entries[offset:min(offset+webDAVPageSize,len(entries))] {
		// Prefix every line. No raw server text, newline or control sequence
		// can become a supervisor prompt, progress or credential request.
		escaped:=strings.ReplaceAll(url.PathEscape(e.Name),"@","%40")
		if e.Directory {escaped+="/"}
		line:="WEBDAV CHILD "+escaped
		if used+len(line)+2>webDAVPageBytes {break}
		lines=append(lines,line);used+=len(line)+2;end++
	}
	fmt.Printf("WEBDAV %d/%d entries (offset %d)\n",end,len(entries),offset)
	for _,line:=range lines{fmt.Println(line)}
	if end<len(entries) {fmt.Printf("WEBDAV NEXT OFFSET %d\n",end)}
	return nil
}

func listWebDAVCLI(ctx context.Context,c console,store,raw string,basic bool,credentialMode string,offset int)error{
	u,scope,err:=webDAVCollection(raw);if err!=nil{return err}
	if !isManaged(ctx){return errCredential}
	prompt:="OFFER list only the direct children of the entered HTTPS WebDAV directory? Enter yes:"
	if credentialMode=="saved"{prompt="OFFER use the saved credential to list only the entered HTTPS WebDAV directory? Enter yes:"}
	answer,err:=c.prompt(prompt);if err!=nil{return err}
	if answer!="yes"{return errors.New("WebDAV listing declined")}
	var auth *remoteBasic
	if basic{
		line,err:=c.prompt("REMOTEINPUT");if err!=nil{return err}
		var parsed remoteBasic
		if credentialMode=="saved"{
			account,e:=parseRemoteAccount(line);if e!=nil{return e};defer clear(account)
			parsed,err=loadRemoteCredential(store,scope,account)
		}else{parsed,err=parseRemoteBasic(line)}
		if err!=nil{return err}
		auth=&parsed;defer auth.clear()
	}
	client,closeHTTP:=remoteHTTPClient();defer closeHTTP()
	entries,err:=fetchWebDAV(ctx,client,u,auth);if err!=nil{return err}
	if err:=ctx.Err();err!=nil{return err}
	return printWebDAVPage(entries,offset)
}
