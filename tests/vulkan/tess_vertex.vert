// tests/vulkan/tess_vertex.vert: the vertex shader tests/vulkan/shader_runner.cpp draws hull and domain shaders with.
// Vertex i of a draw is control point i % controlPoints of patch i / controlPoints; it outputs the case's 16 control
// point registers at locations 0-15, where the converted hull shader reads its input control points.
#version 450
layout(push_constant) uniform Push { uint controlPoints; } push;
layout(set = 2, binding = 1, std430) readonly buffer Tess { vec4 controlPoints[2][32][16]; vec4 patchConstants[2][32]; } t;
layout(location = 0) out vec4 v0;
layout(location = 1) out vec4 v1;
layout(location = 2) out vec4 v2;
layout(location = 3) out vec4 v3;
layout(location = 4) out vec4 v4;
layout(location = 5) out vec4 v5;
layout(location = 6) out vec4 v6;
layout(location = 7) out vec4 v7;
layout(location = 8) out vec4 v8;
layout(location = 9) out vec4 v9;
layout(location = 10) out vec4 v10;
layout(location = 11) out vec4 v11;
layout(location = 12) out vec4 v12;
layout(location = 13) out vec4 v13;
layout(location = 14) out vec4 v14;
layout(location = 15) out vec4 v15;
void main()
{
	const uint p = uint(gl_VertexIndex) / push.controlPoints, point = uint(gl_VertexIndex) % push.controlPoints;
	v0 = t.controlPoints[p][point][0];
	v1 = t.controlPoints[p][point][1];
	v2 = t.controlPoints[p][point][2];
	v3 = t.controlPoints[p][point][3];
	v4 = t.controlPoints[p][point][4];
	v5 = t.controlPoints[p][point][5];
	v6 = t.controlPoints[p][point][6];
	v7 = t.controlPoints[p][point][7];
	v8 = t.controlPoints[p][point][8];
	v9 = t.controlPoints[p][point][9];
	v10 = t.controlPoints[p][point][10];
	v11 = t.controlPoints[p][point][11];
	v12 = t.controlPoints[p][point][12];
	v13 = t.controlPoints[p][point][13];
	v14 = t.controlPoints[p][point][14];
	v15 = t.controlPoints[p][point][15];
}
