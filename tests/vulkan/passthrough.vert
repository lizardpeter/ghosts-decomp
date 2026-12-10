// tests/vulkan/passthrough.vert: the vertex shader tests/vulkan/shader_runner.cpp draws pixel shaders with. One triangle
// covering the target, its corners at pixels (0, 0), (8, 0) and (0, 8); every pixel shader input register gets the
// case's value plus its per-pixel steps times the corner's pixel coordinates, so an input changes linearly across the
// target and its derivatives are the steps. The first corner, the provoking vertex, holds the value itself (what a
// constant-interpolated input sees). The values are multiples of 1 / 1024 and the steps of 1 / 256, so every value
// interpolated at a pixel centre is exact. The position has w = 2, so a pixel shader that reads its position sees
// (x + .5, y + .5, .5, 2): w, not 1 / w.
#version 450
layout(set = 2, binding = 0) uniform Inputs { vec4 value[16]; vec4 dx[16]; vec4 dy[16]; } inputs;
layout(location = 0) out vec4 v[16];
void main()
{
	vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
	gl_Position = vec4((corner * 2.0 - 1.0) * 2.0, 1.0, 2.0);
	vec2 pixel = corner * 4.0;  // 0 or 8: the target is 4 pixels a side and the triangle twice that
	for (int i = 0; i < 16; ++i)
		v[i] = inputs.value[i] + inputs.dx[i] * pixel.x + inputs.dy[i] * pixel.y;
}
