/* libtommath's source of random bytes (in place of its bn_s_mp_rand_platform.c, which wants the old CryptoAPI): the
   system's generator, through bcrypt.dll, which the exe uses already. */
#include <tommath_private.h>

long __stdcall BCryptGenRandom(void *algorithm, unsigned char *out, unsigned long size,
                               unsigned long flags);

mp_err s_mp_rand_platform(void *out, size_t size)
{
	return BCryptGenRandom(0, (unsigned char *)out, (unsigned long)size, 2 /* the system's preferred */) >= 0 ? MP_OKAY
	                                                                                                       : MP_ERR;
}
