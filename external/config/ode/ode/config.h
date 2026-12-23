/* ODE 0.5.0's configuration for the check build: upstream's VC6/_configs/config-single-trimesh.h without its renames of
   functions mingw-w64 has, with an intP that holds a 64-bit pointer. The game uses single precision. */
#ifndef _ODE_CONFIG_H_
#define _ODE_CONFIG_H_

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <malloc.h>
#include <float.h>

typedef char int8;
typedef unsigned char uint8;
typedef short int16;
typedef unsigned short uint16;
typedef int int32;
typedef unsigned int uint32;
typedef unsigned long long intP;

#define dSINGLE 1
#define dInfinity FLT_MAX

#endif
