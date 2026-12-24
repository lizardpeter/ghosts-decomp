/* What enhanced/libtomcrypt/ calls: libtomcrypt's key functions, set up to run on libtommath, its own SHA-1 and SHA-256
   and the system's random numbers. */
#include <tomcrypt.h>

int s_mp_rand_platform(void *out, size_t size);  /* random.c: 0 when it worked */

/* The structures the exe has room for: 0x50 bytes on the stack of 140348C60 and 0x48 in bdRSAKey, 0x30 in bdECCKey. */
_Static_assert(sizeof(rsa_key) == 0x48 && offsetof(rsa_key, N) == 0x18 && offsetof(rsa_key, dQ) == 0x40, "Rsa_key");
_Static_assert(sizeof(ecc_key) == 0x30 && offsetof(ecc_key, pubkey) == 0x10 && offsetof(ecc_key, k) == 0x28, "ecc_key");

static unsigned long SystemRandom(unsigned char *out, unsigned long size, prng_state *state)
{
	return s_mp_rand_platform(out, size) == 0 ? size : 0;
}

/* Each call sets up what it needs, always to the same values: fastfiles and DemonWare run on threads of their own. */
static void SetUp(void)
{
	ltc_mp = ltm_desc;
	prng_descriptor[0].name = "system";
	prng_descriptor[0].read = SystemRandom;
	hash_descriptor[0] = sha256_desc;
	hash_descriptor[1] = sha1_desc;
}

static int FindHash(const char *name)
{
	return !name ? -1 : !XSTRCMP(name, sha256_desc.name) ? 0 : !XSTRCMP(name, sha1_desc.name) ? 1 : -1;
}

/* A key that wasn't read is left empty, so that freeing it does nothing. bdRSAKey (1407DE9D0) takes it for a good one
   and frees it again. */
int iw6_rsa_import(const unsigned char *in, unsigned long size, rsa_key *key)
{
	int error;
	SetUp();
	if ((error = rsa_import(in, size, key)) != CRYPT_OK)
		XMEMSET(key, 0, sizeof(*key));
	return error;
}

void iw6_rsa_free(rsa_key *key)
{
	SetUp();
	rsa_free(key);
}

/* The hash must be as long as its kind says: the library compares its whole length without looking. */
int iw6_rsa_verify(const unsigned char *signature, unsigned long signatureSize, const unsigned char *hash,
                   unsigned long hashSize, int padding, const char *hashName, unsigned long saltSize, int *valid,
                   rsa_key *key)
{
	const int index = FindHash(hashName);
	SetUp();
	*valid = 0;
	if (padding != LTC_PKCS_1_PSS && padding != LTC_PKCS_1_V1_5)
		return CRYPT_PK_INVALID_PADDING;
	if (index < 0)
		return CRYPT_INVALID_HASH;
	if (hashSize != hash_descriptor[index].hashsize || !key->N)
		return CRYPT_INVALID_ARG;
	return rsa_verify_hash_ex(signature, signatureSize, hash, hashSize, padding, index, saltSize, valid, key);
}

int iw6_rsa_encrypt(const unsigned char *in, unsigned long size, unsigned char *out, unsigned long *outSize,
                    const unsigned char *label, unsigned long labelSize, const char *hashName, int padding, rsa_key *key)
{
	const int index = FindHash(hashName);
	SetUp();
	if (padding == LTC_PKCS_1_OAEP && index < 0)
		return CRYPT_INVALID_HASH;
	if (!key->N)
		return CRYPT_INVALID_ARG;
	return rsa_encrypt_key_ex(in, size, out, outSize, label, labelSize, 0, 0, index, padding, key);
}

int iw6_ecc_make_key(int size, ecc_key *key)
{
	SetUp();
	return ecc_make_key(0, 0, size, key);
}

int iw6_ecc_export(unsigned char *out, unsigned long *size, int type, ecc_key *key)
{
	SetUp();
	return ecc_export(out, size, type, key);
}

void iw6_ecc_free(ecc_key *key)
{
	SetUp();
	ecc_free(key);
}
