// xanim/bone_matrices.h: the forms a bone's pose takes on its way to the skinned vertices.
#pragma once

// A bone's base pose (model space): rotation quaternion and translation; transWeight is 2 / |quat|^2.
struct DObjAnimMat
{
	float quat[4];
	float trans[3];
	float transWeight;
};
static_assert(sizeof(DObjAnimMat) == 0x20, "DObjAnimMat");

// A bone as a matrix: three axes and the origin as rows. The skinning command writes the fourth column itself.
struct DObjSkelMat
{
	float axis[3][4];
	float origin[4];
};
static_assert(sizeof(DObjSkelMat) == 0x40, "DObjSkelMat");

// A bone as a dual quaternion: the rotation, and half the translation times it
struct DObjSkelDQ
{
	float dq[2][4];
};
static_assert(sizeof(DObjSkelDQ) == 0x20, "DObjSkelDQ");
