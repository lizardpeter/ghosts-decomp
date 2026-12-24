// The keys of DemonWare's sessions between players, enhanced (P0066): libtomcrypt 1.18.2 and libtommath 1.3.0 instead of
// the exe's 1.17 and 0.41. From black-ops-2-decomp's P0140.
//
// bdECCKey makes a key on the P-224 curve (1407E02A0), writes its public half in 100 bytes (1407E0180) and frees it
// (1407E0150). It uses these three functions and never looks inside a key, whose layout is still the same (checked in
// external/config/libtom/libtom_iw6.c). The exe has no function that reads another player's key or works out a shared
// secret: the linker left them out.
struct ecc_key;

extern "C" {

// external/config/libtom/libtom_iw6.c, on the current libraries
int iw6_ecc_make_key(int size, ecc_key *key);
int iw6_ecc_export(unsigned char *out, unsigned long *size, int type, ecc_key *key);
void iw6_ecc_free(ecc_key *key);

// The original drew the key from a generator of its own (Yarrow), started with 128 bytes of the system's; here the
// system's is used directly.
int ecc_make_key(void *, int, int keysize, ecc_key *key)
{
	return iw6_ecc_make_key(keysize, key);
}

int ecc_export(unsigned char *out, unsigned long *outlen, int type, ecc_key *key)
{
	return iw6_ecc_export(out, outlen, type, key);
}

void ecc_free(ecc_key *key)
{
	iw6_ecc_free(key);
}

}
