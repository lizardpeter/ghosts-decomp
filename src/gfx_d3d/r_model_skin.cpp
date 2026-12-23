// gfx_d3d/r_model_skin.cpp (Store build): the matrices of CPU skinning.
#include "xanim/xmodel.h"

// mat0 followed by mat1, three columns of it: out's fourth column is the caller's.
// Its callers (R_SkinXModelCmd 1406408A0 and 14063FB50) were compiled knowing which registers this function leaves
// alone: R_SkinXModelCmd goes on using r8 and r10 after the call. Installed code must keep every general register.
void R_MultiplySkelMat(const DObjSkelMat *mat0, const DObjSkelMat *mat1, DObjSkelMat *out)
{
	int row, column;

	for (row = 0; row < 3; ++row)
	{
		for (column = 0; column < 3; ++column)
		{
			out->axis[row][column] = mat0->axis[row][0] * mat1->axis[0][column] + mat0->axis[row][1] * mat1->axis[1][column] +
			                         mat0->axis[row][2] * mat1->axis[2][column];
		}
	}
	for (column = 0; column < 3; ++column)
	{
		out->origin[column] = mat0->origin[0] * mat1->axis[0][column] + mat0->origin[1] * mat1->axis[1][column] +
		                      mat0->origin[2] * mat1->axis[2][column] + mat1->origin[column];
	}
}
