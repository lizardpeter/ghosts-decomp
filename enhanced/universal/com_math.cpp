// universal/com_math.cpp, as the Store build has it. src/'s vectoyaw is the PS4 server's, which matches that build but
// not the Store's in the last bit: the Store computes the angle in double precision. No change in behaviour.
#include "universal/com_math.h"

extern "C" double atan2(double y, double x);

// Store 1405341E0
float vectoyaw(const float *const vec)
{
	if (vec[1] == 0.0f && vec[0] == 0.0f)
		return 0.0f;

	const float yaw = (float)(atan2((double)vec[1], (double)vec[0]) * 57.2957763671875);
	return yaw + (yaw >= 0.0f ? 0.0f : 360.0f);
}
