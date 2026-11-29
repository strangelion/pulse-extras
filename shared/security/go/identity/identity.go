// Package identity provides reusable FIPS 204 ML-DSA-65 operations.
// It does not own peer trust, TLS negotiation, persistence, or authorization.
package identity

import (
	"crypto/mldsa"
	"errors"
)

const (
	SeedSize = mldsa.PrivateKeySize
	PublicSize = mldsa.MLDSA65PublicKeySize
	SignatureSize = mldsa.MLDSA65SignatureSize
	MaxMessage = 64 * 1024
)
var ErrInput = errors.New("invalid post-quantum identity input")
type PrivateKey struct { key *mldsa.PrivateKey }

func Generate() (*PrivateKey,error) {
	k,err:=mldsa.GenerateKey(mldsa.MLDSA65());if err!=nil{return nil,err};return &PrivateKey{k},nil
}
// ImportSeed copies a 32-byte secret seed into the standard-library key.
// Callers own and must clear their seed buffer; Go cannot promise erasure of
// all internal copies. Persistent callers must use a purpose-bound OS store.
func ImportSeed(seed []byte)(*PrivateKey,error){
	if len(seed)!=SeedSize{return nil,ErrInput}
	k,err:=mldsa.NewPrivateKey(mldsa.MLDSA65(),seed);if err!=nil{return nil,err};return &PrivateKey{k},nil
}
func(k *PrivateKey) Seed()([]byte,error){if k==nil||k.key==nil{return nil,ErrInput};return k.key.Bytes(),nil}
func(k *PrivateKey) Public()([]byte,error){if k==nil||k.key==nil{return nil,ErrInput};return k.key.PublicKey().Bytes(),nil}
func valid(domain string,msg []byte)bool{return len(domain)>0&&len(domain)<=255&&len(msg)>0&&len(msg)<=MaxMessage}
// Domain is a stable protocol/version/role purpose, never an untrusted choice.
func(k *PrivateKey) Sign(domain string,msg []byte)([]byte,error){
	if k==nil||k.key==nil||!valid(domain,msg){return nil,ErrInput}
	return k.key.Sign(nil,msg,&mldsa.Options{Context:domain})
}
func Verify(public []byte,domain string,msg,signature []byte)error{
	if len(public)!=PublicSize||len(signature)!=SignatureSize||!valid(domain,msg){return ErrInput}
	pk,err:=mldsa.NewPublicKey(mldsa.MLDSA65(),public);if err!=nil{return err}
	return mldsa.Verify(pk,msg,signature,&mldsa.Options{Context:domain})
}

// TLSKey returns the standard-library key for crypto/tls and crypto/x509.
// Do not use application domain-signing wrappers for TLS CertificateVerify.
func(k *PrivateKey) TLSKey()(*mldsa.PrivateKey,error){if k==nil||k.key==nil{return nil,ErrInput};return k.key,nil}
