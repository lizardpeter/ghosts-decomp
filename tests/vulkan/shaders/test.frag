#version 450
// The pixel stage is set 1: b1 at binding 1 (the vertex stage's b1 holds something else: each stage has its own),
// s0 at binding 16, t100 at binding 32 + 100 (Ghosts' states have 128 texture slots per stage, to t127).
layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 uv;
layout(set = 1, binding = 1) uniform Constants { vec4 tint; } b1;
layout(set = 1, binding = 16) uniform sampler s0;
layout(set = 1, binding = 132) uniform texture2D t100;
layout(location = 0) out vec4 outColor;
void main()
{
	outColor = vertexColor * b1.tint * texture(sampler2D(t100, s0), uv);
}
