// RSA, enhanced (P0066, B0139, B0140): libtomcrypt 1.18.2 and libtommath 1.3.0 instead of the exe's 1.17 and 0.41.
//
// Two places use it. DBX_AuthLoad_ValidateSignature_Try (140348C60) checks a signed fastfile: it reads the game's public
// key from its DER form, checks the 0x100-byte PSS signature of the header's SHA-256 and frees the key. DemonWare's
// bdRSAKey reads its server's key (1407DE9D0), encrypts with it (1407DE5D0) and frees it (1407DE5C0). They share the
// key's form, so all four functions are replaced. Neither looks inside a key; its layout is still the same (checked in
// external/config/libtom/libtom_iw6.c).
struct Rsa_key;

struct ltc_hash_descriptor  // the exe's, 0x80 bytes: the callers say which hash by its index in the exe's table
{
	const char *name;
	unsigned char rest[0x78];
};
static_assert(sizeof(ltc_hash_descriptor) == 0x80, "ltc_hash_descriptor");

extern "C" {

extern ltc_hash_descriptor hash_descriptor[32];  // 14BAFA9A0

// external/config/libtom/libtom_iw6.c, on the current libraries
int iw6_rsa_import(const unsigned char *in, unsigned long size, Rsa_key *key);
void iw6_rsa_free(Rsa_key *key);
int iw6_rsa_verify(const unsigned char *signature, unsigned long signatureSize, const unsigned char *hash,
                   unsigned long hashSize, int padding, const char *hashName, unsigned long saltSize, int *valid,
                   Rsa_key *key);
int iw6_rsa_encrypt(const unsigned char *in, unsigned long size, unsigned char *out, unsigned long *outSize,
                    const unsigned char *label, unsigned long labelSize, const char *hashName, int padding, Rsa_key *key);

static const char *HashName(int index)
{
	return index >= 0 && index < 32 ? hash_descriptor[index].name : nullptr;
}

int rsa_import(const unsigned char *in, unsigned long inlen, Rsa_key *key)
{
	return iw6_rsa_import(in, inlen, key);
}

void rsa_free(Rsa_key *key)
{
	iw6_rsa_free(key);
}

int rsa_verify_hash_ex(const unsigned char *sig, unsigned long siglen, const unsigned char *hash, unsigned long hashlen,
                       int padding, int hash_idx, unsigned long saltlen, int *stat, Rsa_key *key)
{
	return iw6_rsa_verify(sig, siglen, hash, hashlen, padding, HashName(hash_idx), saltlen, stat, key);
}

// The padding's random bytes came from a generator of the library's own (Yarrow), started with 128 bytes of the
// system's; here the system's is used directly.
int rsa_encrypt_key_ex(const unsigned char *in, unsigned long inlen, unsigned char *out, unsigned long *outlen,
                       const unsigned char *lparam, unsigned long lparamlen, void *, int, int hash_idx, int padding,
                       Rsa_key *key)
{
	return iw6_rsa_encrypt(in, inlen, out, outlen, lparam, lparamlen, HashName(hash_idx), padding, key);
}

}
