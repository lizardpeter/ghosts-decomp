/* libtomcrypt 1.18.2 and libtommath 1.3.0 for the enhanced build (included ahead of every file of theirs): RSA (the
   fastfiles' signatures, DemonWare's encryption for its server) and keys on the P-224 curve (DemonWare's sessions).
   This repo's own. */
#pragma once
#include <stddef.h>
void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *block, size_t size);
void free(void *block);
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));

#define LTC_NOTHING    /* only what is named here */
#define LTC_MRSA
#define LTC_SHA256
#define LTC_SHA1
#define LTC_HASH_HELPERS
#define LTC_MECC
#define LTC_NO_CURVES
#define LTC_ECC224
#define LTC_DER
#define LTM_DESC
#define LTC_NO_FILE
#define LTC_NO_TEST
#define LTC_CLEAN_STACK
#define ARGTYPE 4      /* a null argument is an error returned, not an abort */
#define LTC_NO_ASM

/* the exe's names belong to enhanced/libtomcrypt/ and to the parts of the exe's own copy that stay */
#define rsa_import ltc1182_rsa_import
#define rsa_make_key ltc1182_rsa_make_key
#define rsa_free ltc1182_rsa_free
#define rsa_verify_hash_ex ltc1182_rsa_verify_hash_ex
#define rsa_encrypt_key_ex ltc1182_rsa_encrypt_key_ex
#define ecc_make_key ltc1182_ecc_make_key
#define ecc_export ltc1182_ecc_export
#define ecc_free ltc1182_ecc_free
#define ltc_mp ltc1182_mp
#define ltm_desc ltc1182_ltm_desc
#define hash_descriptor ltc1182_hash_descriptor
#define prng_descriptor ltc1182_prng_descriptor
#define hash_is_valid ltc1182_hash_is_valid
#define hash_memory ltc1182_hash_memory
#define prng_is_valid ltc1182_prng_is_valid
#define sha256_desc ltc1182_sha256_desc
#define sha256_init ltc1182_sha256_init
#define sha256_process ltc1182_sha256_process
#define sha256_done ltc1182_sha256_done
#define sha1_desc ltc1182_sha1_desc
#define sha1_init ltc1182_sha1_init
#define sha1_process ltc1182_sha1_process
#define sha1_done ltc1182_sha1_done
