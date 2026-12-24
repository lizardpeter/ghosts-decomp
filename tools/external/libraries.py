"""The open-source libraries linked into the Store exes: the pinned upstream revision of each, what is copied into
external/, and how it is compiled for the check build; and the
current releases the enhanced build uses instead (ENHANCED). docs/external-libraries.md has the evidence for each version."""

FLAC = ["-DFLAC__NO_DLL", '-DVERSION="1.2.0"', "-DFLAC__CPU_X86_64", "-DHAVE_STDINT_H", "-Dinline=__inline",
        "-DSIZE_T_MAX=18446744073709551615ULL"]

# files: git pathspecs of the upstream tree that are copied (":!x" excludes)
# units: globs of the sources the check build compiles; skip: the ones among them the exe can't contain
# configure: built with upstream's configure and make instead
# compiled = False: the source needs headers that are not public (the reason is in the note)
LIBRARIES = [
    dict(name="zlib", version="1.1.4", dir="zlib-1.1.4", license="Zlib",
         url="https://github.com/madler/zlib", commit="a383133c4e7b93113cee912f213cf9502d785fa7",
         files=["README", "ChangeLog", "FAQ", "algorithm.txt", "*.c", "*.h", "contrib/minizip/*.[ch]",
                "contrib/minizip/readme.txt", "contrib/minizip/ChangeLogUnzip", ":!example.c", ":!minigzip.c",
                ":!maketree.c", ":!contrib/minizip/miniunz.c", ":!contrib/minizip/minizip.c"],
         units=["*.c", "contrib/minizip/unzip.c"], skip=["gzio.c"], includes=[], flags=[],
         note="the game keeps two edited copies: zlib/ (whole, with minizip's unzip 0.15) and db_zlib/ (inflate only, "
              "for fastfiles)"),
    dict(name="ode", version="0.5.0 (2004-05-29)", dir="ode-0.5.0", license="BSD-3-Clause or LGPL-2.1+",
         url="https://github.com/thomasmarsh/ODE", commit="70e6a507167fdafd064c9550e3ca2792dd85f213",
         files=["LICENSE.TXT", "LICENSE-BSD.TXT", "README", "CHANGELOG", "include/ode", "ode/src/*.cpp", "ode/src/*.h",
                "ode/src/fast*.c", ":!ode/src/scrapbook.cpp", ":!ode/src/collision_trimesh.cpp",
                ":!ode/src/collision_trimesh_[cdrst]*.cpp"],
         units=[f"ode/src/{n}.cpp" for n in (
             "collision_kernel", "collision_space", "collision_std", "collision_transform", "collision_util", "error",
             "joint", "lcp", "mass", "mat", "matrix", "memory", "misc", "obstack", "ode", "odemath", "quickstep",
             "rotation", "step", "util")] + ["ode/src/fast*.c"],
         includes=["config/ode", "ode-0.5.0/include"], flags=[],
         note="the game's rigid-body physics, heavily changed by Infinity Ward (physics/ode/src in the PDBs). Version by "
              "its functions and their lines (tools/external/date_ode.py)"),
    dict(name="speex", version="1.1.9", dir="speex-1.1.9", license="BSD-3-Clause",
         url="https://github.com/xiph/speex", commit="8fdd7e5c15a1fae86753b967e93a7ebd239ed0b5",
         files=["AUTHORS", "COPYING", "ChangeLog", "README", "README.win32", "include", "libspeex", "win32/config.h",
                "win32/libspeex", ":!libspeex/test*.c"],
         units=["libspeex/*.c"], skip=["libspeex/modes_noglobals.c", "libspeex/mdf.c", "libspeex/jitter.c", "libspeex/medfilter.c"],
         includes=["speex-1.1.9/include", "speex-1.1.9/win32"], flags=["-DHAVE_CONFIG_H"], note="voice chat"),
    dict(name="flac", version="1.2.1", dir="flac-1.2.1", license="BSD-3-Clause; include/share/alloc.h LGPL-2.1+",
         url="https://github.com/xiph/flac", commit="ad6ede9d675aae9971fcde09ceb510f96138716b",
         files=["AUTHORS", "COPYING.LGPL", "COPYING.Xiph", "README", "include/FLAC", "include/share/alloc.h",
                "src/libFLAC", ":!src/libFLAC/ppc"],
         units=["src/libFLAC/*.c"], skip=["src/libFLAC/ogg_*.c", "src/libFLAC/metadata_iterators.c"],
         includes=["flac-1.2.1/include", "flac-1.2.1/src/libFLAC/include"], flags=FLAC,
         note="music decoding. Upstream's 1.2.1 Visual Studio project still defines VERSION as 1.2.0; the exe has that string"),
    dict(name="stb_image", version="1.33", dir="stb_image-1.33", license="public domain",
         url="https://github.com/nothings/stb", commit="e2caccb811d70af0dc359be5522e6b0d3b503e46", files=["stb_image.c", "README.md"],
         units=["stb_image.c"], includes=[], flags=[],
         note="nearest public revision: 1.33 is the first in upstream's repository, from after the game's release. The "
              "game's copy is changed (mjpeg/stb_image.c: a YUV output, its own allocator)"),
    dict(name="libtomcrypt", version="1.17", dir="libtomcrypt-1.17", license="public domain",
         url="https://github.com/libtom/libtomcrypt", commit="bbc52b9e1bf4b22ac4616e667b06d217c6ab004e",
         files=["LICENSE", "README", "changes", "src"],
         units=["src/**/*.c"], skip=["src/ciphers/aes/aes_tab.c", "src/ciphers/twofish/twofish_tab.c",
                                     "src/ciphers/safer/safer_tab.c", "src/hashes/sha2/sha224.c",
                                     "src/hashes/sha2/sha384.c", "src/hashes/whirl/whirltab.c", "src/prngs/sober128tab.c"],
         includes=["libtomcrypt-1.17/src/headers", "libtommath-0.41"],
         flags=["-DLTC_SOURCE", "-DLTM_DESC", "-DLTC_NO_ASM", "-DUSE_LTM"], note="used by DemonWare's bdCrypto"),
    dict(name="libtommath", version="0.41", dir="libtommath-0.41", license="public domain",
         url="https://github.com/libtom/libtommath", commit="333aebc89409194a49d8c47628ed70bdfabfb648",
         files=["LICENSE", "changes.txt", "bn*.c", "*.h"], units=["bn*.c"], includes=[], flags=[],
         note="big integers for LibTomCrypt"),
    dict(name="libnatpmp", version="20120821", dir="libnatpmp-20120821", license="BSD-3-Clause",
         url="https://github.com/miniupnp/libnatpmp", commit="d3f26bd22802dea58be755f6c070f96088ea0fde", files=["LICENSE", "README", "Changelog.txt", "getgateway.*", "declspec.h"],
         units=["getgateway.c"], includes=[], flags=["-DWIN32", "-DSTATICLIB"],
         note="nearest public revision: the first in upstream's repository. The game has one function of it, "
              "getdefaultgateway, 28 lines earlier in its file than here"),
    dict(name="libHttpClient", version="e169f59 (2024-03-05)", dir="libHttpClient", license="MIT",
         url="https://github.com/microsoft/libHttpClient", commit="e169f59ef655028167e6100f4be3a0b2f115cc85",
         files=["LICENSE.md", "NOTICE.txt", "README.md", "Include", "Source"], compiled=False,
         note="linked from Microsoft's GDK library. Needs the GDK's headers to compile"),
    dict(name="xbox-live-api", version="8744d20 (GDK 2406)", dir="xbox-live-api", license="MIT",
         url="https://github.com/microsoft/xbox-live-api", commit="8744d20a7545c57b4524e2aaee3a270ec49f9570",
         files=["LICENSE.md", "README.md", "Include", "Source"], compiled=False,
         note="nearest public revision: the exe has build 2024.03.20240404.1, which was never published. Needs the GDK's "
              "headers and XAL, which is not open source, to compile"),
    dict(name="rapidjson", version="bc90fbc (2023-08-02)", dir="rapidjson", license="MIT",
         url="https://github.com/jasonsandlin/rapidjson", commit="bc90fbc12e6ec4054571c9e5e2fd1c38588ffd49",
         files=["license.txt", "readme.md", "include"], compiled=False,
         note="header only; xbox-live-api's submodule at that revision"),
]

# Current releases, linked into the enhanced Store DLL by tools/build_recon.py --enhanced (docs/external-libraries.md).
# units (or sources, the lists in upstream's makefiles) are compiled as C with flags. Their globals are
# private to the DLL (never matched to the exe's by name).
ENHANCED = [
    dict(name="zlib (enhanced)", version="1.4", dir="zlib-1.4", license="Zlib",
         url="https://github.com/madler/zlib", commit="99623ef7097352da7993ba614161fd6a311e046e",
         files=["LICENSE", "README", "ChangeLog", "*.c", "*.h"],
         units=["adler32.c", "crc32.c", "deflate.c", "inffast.c", "inflate.c", "inftrees.c", "trees.c", "zutil.c"],
         includes=["zlib-1.4"], flags=["-DZ_PREFIX", "-DNO_GZIP", "-DZ_SOLO"],
         note="replaces both of the game's copies of zlib 1.1.4 (enhanced/zlib/)"),
    dict(name="flac (enhanced)", version="1.5.0", dir="flac-1.5.0", license="BSD-3-Clause",
         url="https://github.com/xiph/flac", commit="1507800de4b70e21be71f38caa0d9079d0bc6e45",
         files=["AUTHORS", "CHANGELOG.md", "COPYING.Xiph", "README.md", "include/FLAC", "include/share/alloc.h",
                "include/share/endswap.h", "src/libFLAC/*.c", "src/libFLAC/include", "src/libFLAC/deduplication",
                ":!*_intrin_*", ":!src/libFLAC/metadata_*", ":!src/libFLAC/ogg_*", ":!src/libFLAC/stream_encoder*",
                ":!include/FLAC/Makefile.am"],
         units=["../config/flac-1.5.0/stream_decoder_iw6.c"] +
               [f"src/libFLAC/{n}.c" for n in ("bitmath", "bitreader", "cpu", "crc", "fixed", "format", "lpc", "md5", "memory")],
         includes=["config/flac-1.5.0", "flac-1.5.0/include", "flac-1.5.0/src/libFLAC/include"], flags=["-DHAVE_CONFIG_H"],
         note="streamed sounds, decoding only (enhanced/sound/flac_decoder.cpp)"),
    dict(name="libtomcrypt (enhanced)", version="1.18.2", dir="libtomcrypt-1.18.2", license="public domain",
         url="https://github.com/libtom/libtomcrypt", commit="7e7eb695d581782f04b24dc444cbfde86af59853",
         files=["LICENSE", "README.md", "changes", "src/headers", "src/pk/ecc", "src/pk/rsa", "src/pk/pkcs1",
                "src/pk/asn1/der", "src/math/ltm_desc.c", "src/math/multi.c", "src/math/rand_prime.c",
                "src/hashes/sha1.c", "src/hashes/sha2/sha256.c", "src/hashes/helper/hash_memory.c",
                "src/misc/burn_stack.c", "src/misc/zeromem.c", "src/misc/mem_neq.c", "src/misc/pk_get_oid.c",
                "src/misc/crypt/crypt_ltc_mp_descriptor.c", "src/misc/crypt/crypt_hash_descriptor.c",
                "src/misc/crypt/crypt_hash_is_valid.c", "src/misc/crypt/crypt_prng_descriptor.c",
                "src/misc/crypt/crypt_prng_is_valid.c"],
         units=["src/pk/ecc/ecc.c", "src/pk/ecc/ltc_*.c"] +
               [f"src/pk/ecc/ecc_{n}.c" for n in ("export", "free", "get_size", "make_key", "sizes")] +
               [f"src/pk/rsa/rsa_{n}.c" for n in ("encrypt_key", "exptmod", "free", "import", "make_key", "verify_hash")] +
               [f"src/pk/pkcs1/pkcs_1_{n}.c" for n in ("mgf1", "oaep_encode", "pss_decode", "v1_5_decode", "v1_5_encode")] +
               ["src/pk/asn1/der/**/*.c", "src/math/*.c", "src/hashes/**/*.c", "src/misc/**/*.c",
                "../config/libtom/libtom_iw6.c"],
         includes=["config/libtom", "libtomcrypt-1.18.2/src/headers", "libtommath-1.3.0"],
         flags=["-include", "options.h", "-DLTC_SOURCE"],
         note="fastfile signatures and DemonWare's keys (enhanced/libtomcrypt/)"),
    dict(name="libtommath (enhanced)", version="1.3.0", dir="libtommath-1.3.0", license="public domain",
         url="https://github.com/libtom/libtommath", commit="95d80fd8229d05dd6cb4ec88bc8d4f5377ff00ef",
         files=["LICENSE", "README.md", "changes.txt", "bn_*.c", "tommath*.h", ":!bn_s_mp_rand_platform.c",
                ":!bn_mp_fread.c", ":!bn_mp_fwrite.c"],
         units=["bn_*.c", "../config/libtom/random.c"], includes=["config/libtom", "libtommath-1.3.0"],
         flags=["-include", "options.h"], note="libtomcrypt's numbers"),
    dict(name="libjpeg-turbo (enhanced)", version="3.2.2", dir="libjpeg-turbo-3.2.2", license="IJG, BSD-3-Clause",
         url="https://github.com/libjpeg-turbo/libjpeg-turbo", commit="1c00544ba99ec151c3f4aa3c93c099f9079950cc",
         files=["ChangeLog.md", "LICENSE.md", "README.ijg", "README.md", "src/j*.c", "src/j*.h", "src/wrapper/j*.c",
                "src/wrapper/template.c", "simd/*.h", ":!src/*icc.c", ":!src/j?trans.c", ":!src/jdatadst-tj.c",
                ":!src/jdatasrc-tj.c", ":!src/jcstest.c", ":!src/jpegtran.c", ":!src/j?arith.c", ":!src/jaricom.c"],
         units=[*(f"src/{n}.c" for n in (
             "jcomapi", "jdapimin", "jdatasrc", "jdhuff", "jdinput", "jdlhuff", "jdmarker", "jdmaster", "jdphuff",
             "jerror", "jmemmgr", "jmemnobs", "jpeg_nbits")),
             *(f"src/wrapper/{n}-{bits}.c" for bits in (8, 12, 16) for n in (
                 "jdapistd", "jdcolor", "jddiffct", "jdlossls", "jdmainct", "jdpostct", "jdsample", "jutils")),
             *(f"src/wrapper/{n}-{bits}.c" for bits in (8, 12) for n in (
                 "jdcoefct", "jddctmgr", "jdmerge", "jidctflt", "jidctfst", "jidctint", "jidctred", "jquant1", "jquant2")),
             "../config/libjpeg-turbo-3.2.2/iw6_jpeg.c"],
         includes=["config/libjpeg-turbo-3.2.2", "libjpeg-turbo-3.2.2/src"], flags=["-include", "options.h"],
         note="downloaded pictures, in place of stb_image (enhanced/mjpeg/jpeg_picture.cpp). The encoder is for the tests"),
    dict(name="opus", version="1.6.1", dir="opus-1.6.1", license="BSD-3-Clause",
         url="https://github.com/xiph/opus", commit="22244de5a79bd1d6d623c32e72bf1954b56235be",
         files=["AUTHORS", "COPYING", "LICENSE_PLEASE_READ.txt", "README", "*_sources.mk", "*_headers.mk", "celt", "silk",
                "src", "include", ":!celt/arm/*", ":!celt/mips/*", ":!celt/tests/*", ":!silk/arm/*", ":!silk/mips/*",
                ":!silk/fixed/arm/*", ":!silk/fixed/mips/*", ":!silk/tests/*", ":!src/*_demo.c"],
         sources=["celt_sources.mk:CELT_SOURCES", "celt_sources.mk:CELT_SOURCES_SSE", "celt_sources.mk:CELT_SOURCES_SSE2",
                  "silk_sources.mk:SILK_SOURCES", "silk_sources.mk:SILK_SOURCES_FLOAT", "opus_sources.mk:OPUS_SOURCES",
                  "opus_sources.mk:OPUS_SOURCES_FLOAT"],
         includes=["config/opus", "opus-1.6.1/include", "opus-1.6.1/celt", "opus-1.6.1/silk", "opus-1.6.1/silk/float",
                   "opus-1.6.1/src", "opus-1.6.1"], flags=["-DHAVE_CONFIG_H"],
         note="voice chat, in place of Speex 1.1.9 (enhanced/groupvoice/voice_codec.cpp)"),
]
